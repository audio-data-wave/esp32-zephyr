/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include "wifi_link.h"

#include <errno.h>
#include <string.h>

#include <zephyr/logging/log.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/wifi_credentials.h>
#include <zephyr/net/wifi_mgmt.h>

LOG_MODULE_REGISTER(wifi_link, LOG_LEVEL_INF);

#define ABORT_TIMEOUT K_SECONDS(3)

static struct net_mgmt_event_callback event_cb;
static K_SEM_DEFINE(result_sem, 0, 1);
static K_SEM_DEFINE(lost_sem, 0, 1);
static int connect_result;

static int conn_status_to_errno(enum wifi_conn_status status)
{
	switch (status) {
	case WIFI_STATUS_CONN_SUCCESS:
		return 0;
	case WIFI_STATUS_CONN_WRONG_PASSWORD:
		return -EACCES;
	case WIFI_STATUS_CONN_AP_NOT_FOUND:
		return -ENOENT;
	default:
		return -ECONNREFUSED;
	}
}

static void on_wifi_event(struct net_mgmt_event_callback *cb, uint64_t event, struct net_if *iface)
{
	const struct wifi_status *status = cb->info;

	ARG_UNUSED(iface);

	if (event == NET_EVENT_WIFI_CONNECT_RESULT) {
		/* With automatic DHCP, the driver reports success once an address is bound. */
		connect_result = conn_status_to_errno(status->conn_status);
		if (connect_result) {
			LOG_WRN("Connection failed: %s", wifi_conn_status_txt(status->conn_status));
		}
	} else {
		connect_result = -ENOTCONN;
		k_sem_give(&lost_sem);
	}

	k_sem_give(&result_sem);
}

void wifi_link_init(void)
{
	net_mgmt_init_event_callback(&event_cb, on_wifi_event,
				     NET_EVENT_WIFI_CONNECT_RESULT |
				     NET_EVENT_WIFI_DISCONNECT_RESULT);
	net_mgmt_add_event_callback(&event_cb);
}

static void log_address(struct net_if *iface)
{
	const struct net_in_addr *addr = net_if_ipv4_get_global_addr(iface, NET_ADDR_PREFERRED);
	char text[NET_IPV4_ADDR_LEN];

	if (addr && net_addr_ntop(NET_AF_INET, addr, text, sizeof(text))) {
		LOG_INF("Connected, address %s", text);
	} else {
		LOG_INF("Connected");
	}
}

int wifi_link_connect(const struct wifi_link_creds *creds, k_timeout_t timeout)
{
	struct net_if *iface = net_if_get_wifi_sta();
	struct wifi_connect_req_params params = {
		.ssid = creds->ssid,
		.ssid_length = creds->ssid_len,
		.psk = creds->password,
		.psk_length = creds->password_len,
		.security = creds->password_len ? WIFI_SECURITY_TYPE_PSK : WIFI_SECURITY_TYPE_NONE,
		.band = WIFI_FREQ_BAND_2_4_GHZ,
		.channel = WIFI_CHANNEL_ANY,
		.mfp = WIFI_MFP_OPTIONAL,
		.timeout = SYS_FOREVER_MS,
	};
	int err;

	if (!iface) {
		return -ENODEV;
	}

	k_sem_reset(&result_sem);
	k_sem_reset(&lost_sem);

	err = net_mgmt(NET_REQUEST_WIFI_CONNECT, iface, &params, sizeof(params));
	if (err) {
		LOG_ERR("Connect request failed (%d)", err);
		return err;
	}

	if (k_sem_take(&result_sem, timeout) == 0) {
		if (connect_result == 0) {
			log_address(iface);
		}
		return connect_result;
	}

	/* The driver refuses a new attempt until this one has ended. */
	LOG_WRN("Connection timed out");
	(void)net_mgmt(NET_REQUEST_WIFI_DISCONNECT, iface, NULL, 0);
	(void)k_sem_take(&result_sem, ABORT_TIMEOUT);

	return -ETIMEDOUT;
}

void wifi_link_wait_lost(void)
{
	(void)k_sem_take(&lost_sem, K_FOREVER);
}

static void copy_first_ssid(void *arg, const char *ssid, size_t ssid_len)
{
	struct wifi_link_creds *creds = arg;

	if (creds->ssid_len == 0 && ssid_len <= sizeof(creds->ssid)) {
		memcpy(creds->ssid, ssid, ssid_len);
		creds->ssid_len = ssid_len;
	}
}

int wifi_link_load(struct wifi_link_creds *creds)
{
	enum wifi_security_type type;
	uint8_t bssid[WIFI_MAC_ADDR_LEN];
	uint32_t flags;
	uint32_t timeout;
	uint8_t channel;

	memset(creds, 0, sizeof(*creds));
	wifi_credentials_for_each_ssid(copy_first_ssid, creds);
	if (creds->ssid_len == 0) {
		return -ENOENT;
	}

	return wifi_credentials_get_by_ssid_personal(creds->ssid, creds->ssid_len, &type, bssid,
						     sizeof(bssid), creds->password,
						     sizeof(creds->password), &creds->password_len,
						     &flags, &channel, &timeout);
}

int wifi_link_save(const struct wifi_link_creds *creds)
{
	struct wifi_link_creds old;
	bool had_old = wifi_link_load(&old) == 0;
	int err;

	/* Save first and delete second, so that a power cut never leaves the node without
	 * credentials.
	 */
	err = wifi_credentials_set_personal(creds->ssid, creds->ssid_len,
					    creds->password_len ? WIFI_SECURITY_TYPE_PSK
								: WIFI_SECURITY_TYPE_NONE,
					    NULL, 0, creds->password, creds->password_len, 0,
					    WIFI_CHANNEL_ANY, 0);
	if (err) {
		return err;
	}

	if (had_old && (old.ssid_len != creds->ssid_len ||
			memcmp(old.ssid, creds->ssid, old.ssid_len) != 0)) {
		err = wifi_credentials_delete_by_ssid(old.ssid, old.ssid_len);
	}

	return err;
}
