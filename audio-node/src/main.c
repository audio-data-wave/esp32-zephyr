/*
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>

#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/reboot.h>

#include "ble_prov.h"
#include "wifi_link.h"

LOG_MODULE_REGISTER(main, LOG_LEVEL_INF);

#define BUTTON_WINDOW_MS  3000
#define BUTTON_HOLD_MS    300
#define BUTTON_POLL_MS    20

#define CONNECT_TIMEOUT   K_SECONDS(30)
#define BOOT_ATTEMPTS     3
#define RETRY_DELAY       K_SECONDS(5)
#define SAVED_RETRY_DELAY K_SECONDS(60)

/* The BOOT button. */
static const struct gpio_dt_spec button = GPIO_DT_SPEC_GET(DT_ALIAS(sw0), gpios);

/*
 * Returns true if the button is held during a short window after boot. It cannot be read any
 * earlier: holding BOOT while the ESP32 resets starts the ROM serial bootloader instead of this
 * application.
 */
static bool override_requested(void)
{
	int held_ms = 0;

	if (!gpio_is_ready_dt(&button) || gpio_pin_configure_dt(&button, GPIO_INPUT) < 0) {
		LOG_ERR("BOOT button unavailable");
		return false;
	}

	LOG_INF("Press BOOT within %d s to set new WiFi credentials", BUTTON_WINDOW_MS / 1000);

	for (int elapsed = 0; elapsed < BUTTON_WINDOW_MS; elapsed += BUTTON_POLL_MS) {
		held_ms = gpio_pin_get_dt(&button) > 0 ? held_ms + BUTTON_POLL_MS : 0;
		if (held_ms >= BUTTON_HOLD_MS) {
			return true;
		}
		k_msleep(BUTTON_POLL_MS);
	}

	return false;
}

static enum ble_prov_status failure_status(int err)
{
	switch (err) {
	case -EACCES:
		return BLE_PROV_WRONG_PASSWORD;
	case -ENOENT:
		return BLE_PROV_NETWORK_NOT_FOUND;
	default:
		return BLE_PROV_FAILED;
	}
}

/*
 * Loops until WiFi is connected. On return, `creds` holds the credentials that worked.
 *
 * With `retry_saved`, the credentials passed in are also retried periodically while no phone is
 * connected. This lets the node recover by itself when the router was only temporarily down.
 */
static int provision(struct wifi_link_creds *creds, bool retry_saved)
{
	struct wifi_link_creds received;
	int err;

	err = ble_prov_start();
	if (err) {
		LOG_ERR("BLE provisioning failed to start (%d)", err);
		return err;
	}

	while (true) {
		if (ble_prov_wait(&received, retry_saved ? SAVED_RETRY_DELAY : K_FOREVER) != 0) {
			if (!ble_prov_phone_connected() &&
			    wifi_link_connect(creds, CONNECT_TIMEOUT) == 0) {
				break;
			}
			continue;
		}

		LOG_INF("Credentials received, connecting");
		ble_prov_set_status(BLE_PROV_CONNECTING);

		err = wifi_link_connect(&received, CONNECT_TIMEOUT);
		if (err) {
			ble_prov_set_status(failure_status(err));
			continue;
		}

		/* Only credentials that work replace the saved ones. */
		*creds = received;
		err = wifi_link_save(creds);
		if (err) {
			LOG_ERR("Saving credentials failed (%d)", err);
		}
		ble_prov_set_status(BLE_PROV_CONNECTED);
		break;
	}

	ble_prov_stop();

	return 0;
}

static bool connect_saved(const struct wifi_link_creds *creds)
{
	for (int attempt = 1; attempt <= BOOT_ATTEMPTS; attempt++) {
		LOG_INF("Connecting with saved credentials, attempt %d of %d", attempt,
			BOOT_ATTEMPTS);
		if (wifi_link_connect(creds, CONNECT_TIMEOUT) == 0) {
			return true;
		}
	}

	return false;
}

int main(void)
{
	struct wifi_link_creds creds;
	bool saved;
	bool override;

	wifi_link_init();

	saved = wifi_link_load(&creds) == 0;
	override = saved && override_requested();

	if (!saved) {
		LOG_INF("No saved WiFi credentials");
	} else if (override) {
		LOG_INF("BOOT pressed, waiting for new WiFi credentials");
	}

	if (!saved || override || !connect_saved(&creds)) {
		if (provision(&creds, saved && !override) != 0) {
			k_sleep(RETRY_DELAY);
			sys_reboot(SYS_REBOOT_COLD);
		}
	}

	LOG_INF("WiFi ready");

	/* Start the audio streaming here, in its own thread. This thread keeps WiFi connected. */
	while (true) {
		wifi_link_wait_lost();
		LOG_WRN("WiFi lost, reconnecting");
		while (wifi_link_connect(&creds, CONNECT_TIMEOUT) != 0) {
			k_sleep(RETRY_DELAY);
		}
	}

	return 0;
}
