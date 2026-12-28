/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include "ble_prov.h"

#include <errno.h>
#include <string.h>

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>

LOG_MODULE_REGISTER(ble_prov, LOG_LEVEL_INF);

/*
 * Service 5d56xxxx-f2a3-4b60-9645-c6794235f426, where xxxx is:
 *   0001  service
 *   0002  SSID      write         1 to 32 bytes
 *   0003  password  write         8 to 63 bytes, or not written for an open network
 *   0004  command   write         "1" or 0x01 = connect with the SSID and password written before
 *   0005  status    read, notify  text, see status_texts
 *
 * Each characteristic also has a user description, which generic BLE apps can display.
 */
#define PROV_UUID(id) BT_UUID_128_ENCODE(0x5d560000 | (id), 0xf2a3, 0x4b60, 0x9645, 0xc6794235f426)

/* Accepted as text or as a raw byte, because generic BLE apps offer both input formats. */
#define COMMAND_CONNECT_TEXT '1'
#define COMMAND_CONNECT_BYTE 0x01

/* A notification holds at most 20 bytes unless the phone negotiates a larger MTU. */
#define STATUS_MAX_LEN 20

static const char *const status_texts[] = {
	[BLE_PROV_WAITING] = "Waiting for WiFi",
	[BLE_PROV_CONNECTING] = "Connecting",
	[BLE_PROV_CONNECTED] = "Connected",
	[BLE_PROV_WRONG_PASSWORD] = "Wrong password",
	[BLE_PROV_NETWORK_NOT_FOUND] = "Network not found",
	[BLE_PROV_FAILED] = "Connection failed",
};

static const struct bt_uuid_128 service_uuid = BT_UUID_INIT_128(PROV_UUID(0x0001));
static const struct bt_uuid_128 ssid_uuid = BT_UUID_INIT_128(PROV_UUID(0x0002));
static const struct bt_uuid_128 password_uuid = BT_UUID_INIT_128(PROV_UUID(0x0003));
static const struct bt_uuid_128 command_uuid = BT_UUID_INIT_128(PROV_UUID(0x0004));
static const struct bt_uuid_128 status_uuid = BT_UUID_INIT_128(PROV_UUID(0x0005));

/* Written by the phone, and copied to `submitted` by the connect command. */
static struct wifi_link_creds staged;
static struct wifi_link_creds submitted;
static K_MUTEX_DEFINE(creds_lock);
static K_SEM_DEFINE(submitted_sem, 0, 1);

static atomic_t current_status = ATOMIC_INIT(BLE_PROV_WAITING);
static atomic_t active;
static atomic_t phone_connected;

static ssize_t write_ssid(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *buf,
			  uint16_t len, uint16_t offset, uint8_t flags)
{
	if (offset != 0) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
	}
	if (len == 0 || len > sizeof(staged.ssid)) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
	}

	k_mutex_lock(&creds_lock, K_FOREVER);
	memcpy(staged.ssid, buf, len);
	staged.ssid_len = len;
	k_mutex_unlock(&creds_lock);

	return len;
}

static ssize_t write_password(struct bt_conn *conn, const struct bt_gatt_attr *attr,
			      const void *buf, uint16_t len, uint16_t offset, uint8_t flags)
{
	if (offset != 0) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
	}
	if (len != 0 && (len < WIFI_LINK_PASSWORD_MIN_LEN || len > WIFI_LINK_PASSWORD_MAX_LEN)) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
	}

	k_mutex_lock(&creds_lock, K_FOREVER);
	memcpy(staged.password, buf, len);
	staged.password_len = len;
	k_mutex_unlock(&creds_lock);

	return len;
}

static ssize_t write_command(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *buf,
			     uint16_t len, uint16_t offset, uint8_t flags)
{
	uint8_t command;
	bool ready;

	if (offset != 0) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
	}
	if (len != 1) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
	}
	command = *(const uint8_t *)buf;
	if (command != COMMAND_CONNECT_TEXT && command != COMMAND_CONNECT_BYTE) {
		return BT_GATT_ERR(BT_ATT_ERR_VALUE_NOT_ALLOWED);
	}

	k_mutex_lock(&creds_lock, K_FOREVER);
	ready = staged.ssid_len != 0;
	if (ready) {
		submitted = staged;
	}
	k_mutex_unlock(&creds_lock);

	if (!ready) {
		LOG_WRN("Connect command received before an SSID");
		return BT_GATT_ERR(BT_ATT_ERR_WRITE_REQ_REJECTED);
	}

	k_sem_give(&submitted_sem);

	return len;
}

static ssize_t read_status(struct bt_conn *conn, const struct bt_gatt_attr *attr, void *buf,
			   uint16_t len, uint16_t offset)
{
	const char *text = status_texts[atomic_get(&current_status)];

	return bt_gatt_attr_read(conn, attr, buf, len, offset, text, strlen(text));
}

/* The AUTHEN permissions, together with CONFIG_BT_SMP_SC_ONLY, reject every access until the
 * phone has paired using the passkey.
 */
BT_GATT_SERVICE_DEFINE(prov_service,
	BT_GATT_PRIMARY_SERVICE(&service_uuid),
	BT_GATT_CHARACTERISTIC(&ssid_uuid.uuid, BT_GATT_CHRC_WRITE,
			       BT_GATT_PERM_WRITE_AUTHEN, NULL, write_ssid, NULL),
	BT_GATT_CUD("1. WiFi name (SSID)", BT_GATT_PERM_READ),
	BT_GATT_CHARACTERISTIC(&password_uuid.uuid, BT_GATT_CHRC_WRITE,
			       BT_GATT_PERM_WRITE_AUTHEN, NULL, write_password, NULL),
	BT_GATT_CUD("2. WiFi password", BT_GATT_PERM_READ),
	BT_GATT_CHARACTERISTIC(&command_uuid.uuid, BT_GATT_CHRC_WRITE,
			       BT_GATT_PERM_WRITE_AUTHEN, NULL, write_command, NULL),
	BT_GATT_CUD("3. Write 1 to connect", BT_GATT_PERM_READ),
	BT_GATT_CHARACTERISTIC(&status_uuid.uuid, BT_GATT_CHRC_READ | BT_GATT_CHRC_NOTIFY,
			       BT_GATT_PERM_READ_AUTHEN, read_status, NULL, NULL),
	BT_GATT_CUD("4. Connection status", BT_GATT_PERM_READ),
	BT_GATT_CCC(NULL, BT_GATT_PERM_READ_AUTHEN | BT_GATT_PERM_WRITE_AUTHEN),
);

static const struct bt_data adv_data[] = {
	BT_DATA_BYTES(BT_DATA_FLAGS, BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR),
	BT_DATA_BYTES(BT_DATA_UUID128_ALL, PROV_UUID(0x0001)),
};

static const struct bt_data scan_data[] = {
	BT_DATA(BT_DATA_NAME_COMPLETE, CONFIG_BT_DEVICE_NAME, sizeof(CONFIG_BT_DEVICE_NAME) - 1),
};

static int advertise(void)
{
	int err = bt_le_adv_start(BT_LE_ADV_CONN_FAST_1, adv_data, ARRAY_SIZE(adv_data), scan_data,
				  ARRAY_SIZE(scan_data));

	if (err) {
		LOG_ERR("Advertising failed (%d)", err);
	} else {
		LOG_INF("Advertising as \"%s\"", CONFIG_BT_DEVICE_NAME);
	}

	return err;
}

static void advertise_work_handler(struct k_work *work)
{
	ARG_UNUSED(work);

	if (atomic_get(&active)) {
		(void)advertise();
	}
}

static K_WORK_DEFINE(advertise_work, advertise_work_handler);

static void on_connected(struct bt_conn *conn, uint8_t err)
{
	int sec_err;

	if (err) {
		LOG_WRN("BLE connection failed (0x%02x)", err);
		return;
	}

	atomic_set(&phone_connected, 1);
	LOG_INF("Phone connected");

	/* Makes the phone ask for the passkey immediately. */
	sec_err = bt_conn_set_security(conn, BT_SECURITY_L4);
	if (sec_err) {
		LOG_ERR("Pairing request failed (%d)", sec_err);
		(void)bt_conn_disconnect(conn, BT_HCI_ERR_AUTH_FAIL);
	}
}

static void on_disconnected(struct bt_conn *conn, uint8_t reason)
{
	ARG_UNUSED(conn);

	atomic_set(&phone_connected, 0);
	LOG_INF("Phone disconnected (0x%02x)", reason);

	/* Credentials from one phone must not mix with those from the next. */
	k_mutex_lock(&creds_lock, K_FOREVER);
	memset(&staged, 0, sizeof(staged));
	k_mutex_unlock(&creds_lock);
}

static void on_security_changed(struct bt_conn *conn, bt_security_t level, enum bt_security_err err)
{
	if (err) {
		LOG_WRN("Pairing failed (%d)", err);
		(void)bt_conn_disconnect(conn, BT_HCI_ERR_AUTH_FAIL);
	} else {
		LOG_INF("Phone paired, security level %d", level);
	}
}

/* Advertising stops when a phone connects. It can only restart once the connection object is
 * free again, which is later than the disconnected callback.
 */
static void on_recycled(void)
{
	(void)k_work_submit(&advertise_work);
}

BT_CONN_CB_DEFINE(conn_callbacks) = {
	.connected = on_connected,
	.disconnected = on_disconnected,
	.security_changed = on_security_changed,
	.recycled = on_recycled,
};

static void show_passkey(struct bt_conn *conn, unsigned int passkey)
{
	ARG_UNUSED(conn);

	LOG_INF("Pairing passkey: %06u", passkey);
}

static void on_pairing_cancelled(struct bt_conn *conn)
{
	ARG_UNUSED(conn);

	LOG_WRN("Pairing cancelled");
}

static const struct bt_conn_auth_cb auth_callbacks = {
	.passkey_display = show_passkey,
	.cancel = on_pairing_cancelled,
};

int ble_prov_start(void)
{
	int err;

	err = bt_conn_auth_cb_register(&auth_callbacks);
	if (err) {
		return err;
	}

	err = bt_enable(NULL);
	if (err) {
		return err;
	}

	atomic_set(&active, 1);

	return advertise();
}

static void disconnect_phone(struct bt_conn *conn, void *data)
{
	ARG_UNUSED(data);

	(void)bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
}

void ble_prov_stop(void)
{
	struct k_work_sync sync;
	int err;

	atomic_set(&active, 0);
	(void)k_work_cancel_sync(&advertise_work, &sync);
	(void)bt_le_adv_stop();

	/* Give the phone time to receive the last status, then to see the disconnection. */
	k_sleep(K_SECONDS(1));
	bt_conn_foreach(BT_CONN_TYPE_LE, disconnect_phone, NULL);
	k_sleep(K_MSEC(500));

	err = bt_disable();
	if (err) {
		LOG_ERR("Bluetooth shutdown failed (%d)", err);
	}

	k_mutex_lock(&creds_lock, K_FOREVER);
	memset(&staged, 0, sizeof(staged));
	memset(&submitted, 0, sizeof(submitted));
	k_mutex_unlock(&creds_lock);
}

int ble_prov_wait(struct wifi_link_creds *creds, k_timeout_t timeout)
{
	if (k_sem_take(&submitted_sem, timeout) != 0) {
		return -EAGAIN;
	}

	k_mutex_lock(&creds_lock, K_FOREVER);
	*creds = submitted;
	k_mutex_unlock(&creds_lock);

	return 0;
}

bool ble_prov_phone_connected(void)
{
	return atomic_get(&phone_connected) != 0;
}

void ble_prov_set_status(enum ble_prov_status status)
{
	const char *text = status_texts[status];

	__ASSERT_NO_MSG(strlen(text) <= STATUS_MAX_LEN);

	atomic_set(&current_status, status);

	if (ble_prov_phone_connected()) {
		(void)bt_gatt_notify_uuid(NULL, &status_uuid.uuid, prov_service.attrs, text,
					  strlen(text));
	}
}
