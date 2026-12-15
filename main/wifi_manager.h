#pragma once

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Initialize Wi-Fi station (routed over ESP32-C6 co-processor via ESP-Hosted).
 */
esp_err_t wifi_manager_init(void);

/**
 * Returns true if Wi-Fi is connected and has obtained an IPv4 address.
 */
bool wifi_manager_is_connected(void);

#ifdef __cplusplus
}
#endif
