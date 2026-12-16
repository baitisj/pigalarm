#pragma once

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Initialize NimBLE central role and start scanning for Blowfang's
 * Nordic UART Service (6E400001-B5A3-F393-E0A9-E50E24DCCA9E).
 */
esp_err_t ble_nus_client_init(void);

/**
 * Returns true when connected to Blowfang and NUS RX characteristic is discovered.
 */
bool ble_nus_client_is_ready(void);

/**
 * Called (from the NimBLE host task) each time the link to Blowfang comes up and its NUS RX
 * characteristic is found, so an alarm raised while the link was down can be sent again.
 * Keep it short: it must not block.
 */
typedef void (*ble_nus_ready_cb_t)(void);
void ble_nus_client_set_ready_cb(ble_nus_ready_cb_t cb);

/**
 * Write a command line (e.g. "ALERT TEMP=1.20 THRESH=2.00\n") to Blowfang's NUS RX characteristic.
 */
esp_err_t ble_nus_client_send(const char *text);

/**
 * Start whatever the central should be doing now: connect to the battery's BMS when its poll is
 * due (ble_bms.c), else scan while the Mini is not linked or the battery is being looked for.
 * NimBLE host task only.
 */
void ble_central_resume(void);

#ifdef __cplusplus
}
#endif
