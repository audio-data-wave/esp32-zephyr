/*
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef BLE_PROV_H_
#define BLE_PROV_H_

#include <stdbool.h>

#include <zephyr/kernel.h>

#include "wifi_link.h"

enum ble_prov_status {
	BLE_PROV_WAITING,
	BLE_PROV_CONNECTING,
	BLE_PROV_CONNECTED,
	BLE_PROV_WRONG_PASSWORD,
	BLE_PROV_NETWORK_NOT_FOUND,
	BLE_PROV_FAILED,
};

/* Starts Bluetooth and advertises the provisioning service. */
int ble_prov_start(void);

/* Disconnects the phone, if any, and shuts Bluetooth down. */
void ble_prov_stop(void);

/* Waits for a phone to submit credentials. Returns 0, or -EAGAIN on timeout. */
int ble_prov_wait(struct wifi_link_creds *creds, k_timeout_t timeout);

bool ble_prov_phone_connected(void);

void ble_prov_set_status(enum ble_prov_status status);

#endif
