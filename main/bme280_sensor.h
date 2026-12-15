#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool valid;
    float temperature_c;    /* Degrees Celsius (MKS) */
    float pressure_pa;      /* Pascals (MKS) */
    float humidity_rh;      /* Relative humidity % (0..100); NAN on a BMP280 (no humidity sensor) */
    uint32_t consecutive_errors;
    int64_t timestamp_us;
} bme280_reading_t;

/**
 * Initialize dedicated I2C master bus and probe BME280 calibration registers.
 * Returns ESP_OK even if the sensor is initially disconnected so the system can
 * boot and raise a SENSOR_FAULT alarm while retrying automatically.
 */
esp_err_t bme280_sensor_init(void);

/**
 * Trigger a forced-mode measurement and read compensated MKS values.
 * Automatically verifies chip ID and attempts bus/sensor recovery on failure.
 */
esp_err_t bme280_sensor_read(bme280_reading_t *out);

#ifdef __cplusplus
}
#endif
