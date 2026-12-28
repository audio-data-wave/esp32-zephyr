/*
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef WIFI_LINK_H_
#define WIFI_LINK_H_

#include <stddef.h>
#include <stdint.h>

#include <zephyr/kernel.h>
#include <zephyr/net/wifi.h>

/* WPA2 passphrase limits. An empty password means an open network. */
#define WIFI_LINK_PASSWORD_MIN_LEN 8
#define WIFI_LINK_PASSWORD_MAX_LEN 63

struct wifi_link_creds {
	uint8_t ssid[WIFI_SSID_MAX_LEN];
	size_t ssid_len;
	uint8_t password[WIFI_LINK_PASSWORD_MAX_LEN];
	size_t password_len;
};

void wifi_link_init(void);

/* Connects and waits for an IPv4 address. Returns 0 on success, -EACCES if the password is wrong,
 * -ENOENT if the network is not found, or another negative errno value.
 */
int wifi_link_connect(const struct wifi_link_creds *creds, k_timeout_t timeout);

/* Blocks until the link established by wifi_link_connect() goes down. */
void wifi_link_wait_lost(void);

/* Returns 0 on success, or -ENOENT if no credentials are saved. */
int wifi_link_load(struct wifi_link_creds *creds);

/* Replaces the saved credentials. */
int wifi_link_save(const struct wifi_link_creds *creds);

#endif
