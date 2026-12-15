#include "bme280_sensor.h"

#include <math.h>
#include <string.h>
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

static const char *TAG = "bme280";

#define BME280_REG_CHIP_ID      0xD0
#define BME280_CHIP_ID_EXPECTED 0x60
/* BMP280: same temperature and pressure registers and compensation, no humidity.
 * 0x58 in production parts, 0x56/0x57 in early samples. HW-611 boards carry one. */
#define BMP280_CHIP_ID          0x58
#define BMP280_CHIP_ID_SAMPLE1  0x56
#define BMP280_CHIP_ID_SAMPLE2  0x57
#define BME280_REG_RESET        0xE0
#define BME280_REG_CALIB_00     0x88
#define BME280_REG_CALIB_H1     0xA1
#define BME280_REG_CALIB_H2     0xE1
#define BME280_REG_CTRL_HUM     0xF2
#define BME280_REG_STATUS       0xF3
#define BME280_REG_CTRL_MEAS    0xF4
#define BME280_REG_CONFIG       0xF5
#define BME280_REG_DATA_START   0xF7

#define BME280_I2C_TIMEOUT_MS   1000    /* generous: slow clock, long wires */
#define BME280_I2C_TRIES        3

typedef struct {
    uint16_t dig_T1;
    int16_t  dig_T2;
    int16_t  dig_T3;

    uint16_t dig_P1;
    int16_t  dig_P2;
    int16_t  dig_P3;
    int16_t  dig_P4;
    int16_t  dig_P5;
    int16_t  dig_P6;
    int16_t  dig_P7;
    int16_t  dig_P8;
    int16_t  dig_P9;

    uint8_t  dig_H1;
    int16_t  dig_H2;
    uint8_t  dig_H3;
    int16_t  dig_H4;
    int16_t  dig_H5;
    int8_t   dig_H6;
} bme280_calib_t;

static i2c_master_bus_handle_t s_bus_handle = NULL;
static i2c_master_dev_handle_t s_dev_handle = NULL;
static bme280_calib_t s_calib;
static bool s_calibrated = false;
static uint32_t s_consecutive_errors = 0;

static esp_err_t bme280_write_reg(uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = {reg, val};
    esp_err_t err = ESP_FAIL;
    for (int i = 0; i < BME280_I2C_TRIES && err != ESP_OK; i++) {
        if (i > 0) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        err = i2c_master_transmit(s_dev_handle, buf, sizeof(buf), BME280_I2C_TIMEOUT_MS);
    }
    return err;
}

static esp_err_t bme280_read_regs(uint8_t reg, uint8_t *out, size_t len)
{
    esp_err_t err = ESP_FAIL;
    for (int i = 0; i < BME280_I2C_TRIES && err != ESP_OK; i++) {
        if (i > 0) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        err = i2c_master_transmit_receive(s_dev_handle, &reg, 1, out, len, BME280_I2C_TIMEOUT_MS);
    }
    return err;
}

static uint8_t s_chip_id = 0;      /* the chip found: BME280_CHIP_ID_EXPECTED or a BMP280 id */

static bool is_bmp280(uint8_t id)
{
    return id == BMP280_CHIP_ID || id == BMP280_CHIP_ID_SAMPLE1 || id == BMP280_CHIP_ID_SAMPLE2;
}

static esp_err_t bme280_probe_and_calibrate(void)
{
    uint8_t chip_id = 0;
    esp_err_t err = bme280_read_regs(BME280_REG_CHIP_ID, &chip_id, 1);
    if (err != ESP_OK) {
        return err;
    }
    if (chip_id != BME280_CHIP_ID_EXPECTED && !is_bmp280(chip_id)) {
        ESP_LOGW(TAG, "Unexpected chip ID: 0x%02X (BME280 0x60 or BMP280 0x58)", chip_id);
        return ESP_ERR_INVALID_RESPONSE;
    }
    const bool humid = (chip_id == BME280_CHIP_ID_EXPECTED);

    uint8_t calib1[26] = {0};
    uint8_t calib2[7] = {0};

    err = bme280_read_regs(BME280_REG_CALIB_00, calib1, humid ? sizeof(calib1) : 24);
    if (err != ESP_OK) {
        return err;
    }
    if (humid) {
        err = bme280_read_regs(BME280_REG_CALIB_H2, calib2, sizeof(calib2));
        if (err != ESP_OK) {
            return err;
        }
    }

    s_calib.dig_T1 = (uint16_t)(calib1[0] | (calib1[1] << 8));
    s_calib.dig_T2 = (int16_t)(calib1[2] | (calib1[3] << 8));
    s_calib.dig_T3 = (int16_t)(calib1[4] | (calib1[5] << 8));

    s_calib.dig_P1 = (uint16_t)(calib1[6] | (calib1[7] << 8));
    s_calib.dig_P2 = (int16_t)(calib1[8] | (calib1[9] << 8));
    s_calib.dig_P3 = (int16_t)(calib1[10] | (calib1[11] << 8));
    s_calib.dig_P4 = (int16_t)(calib1[12] | (calib1[13] << 8));
    s_calib.dig_P5 = (int16_t)(calib1[14] | (calib1[15] << 8));
    s_calib.dig_P6 = (int16_t)(calib1[16] | (calib1[17] << 8));
    s_calib.dig_P7 = (int16_t)(calib1[18] | (calib1[19] << 8));
    s_calib.dig_P8 = (int16_t)(calib1[20] | (calib1[21] << 8));
    s_calib.dig_P9 = (int16_t)(calib1[22] | (calib1[23] << 8));

    s_calib.dig_H1 = calib1[25];
    s_calib.dig_H2 = (int16_t)(calib2[0] | (calib2[1] << 8));
    s_calib.dig_H3 = calib2[2];
    s_calib.dig_H4 = (int16_t)((calib2[3] << 4) | (calib2[4] & 0x0F));
    s_calib.dig_H5 = (int16_t)((calib2[5] << 4) | (calib2[4] >> 4));
    s_calib.dig_H6 = (int8_t)calib2[6];

    /* Configure 1x humidity oversampling (BME280 only), IIR filter off, sleep mode until forced read */
    if (humid) {
        err = bme280_write_reg(BME280_REG_CTRL_HUM, 0x01);
        if (err != ESP_OK) {
            return err;
        }
    }
    err = bme280_write_reg(BME280_REG_CONFIG, 0x00);
    if (err != ESP_OK) {
        return err;
    }

    s_chip_id = chip_id;
    s_calibrated = true;
    ESP_LOGI(TAG, "%s (chip ID 0x%02X) calibrated (addr=0x%02X, port=%d, SDA=%d, SCL=%d, %d Hz)",
             humid ? "BME280" : "BMP280, no humidity",
             chip_id,
             CONFIG_PIGALARM_BME280_I2C_ADDR,
             CONFIG_PIGALARM_BME280_I2C_PORT,
             CONFIG_PIGALARM_BME280_SDA_GPIO,
             CONFIG_PIGALARM_BME280_SCL_GPIO,
             CONFIG_PIGALARM_BME280_I2C_HZ);
    return ESP_OK;
}

/* Power the sensor from GPIOs when its wires sit on four header pins in a row (Kconfig) */
static void bme280_power_pins(void)
{
    const int pins[2] = {
        CONFIG_PIGALARM_BME280_PWR_GPIO,
        CONFIG_PIGALARM_BME280_GND_GPIO,
    };
    bool any = false;
    for (int i = 0; i < 2; i++) {
        if (pins[i] < 0) {
            continue;
        }
        gpio_config_t io = {
            .pin_bit_mask = 1ULL << pins[i],
            .mode = GPIO_MODE_OUTPUT,
        };
        gpio_config(&io);
        gpio_set_drive_capability((gpio_num_t)pins[i], GPIO_DRIVE_CAP_3);
        gpio_set_level((gpio_num_t)pins[i], i == 0 ? 1 : 0);
        any = true;
    }
    if (any) {
        ESP_LOGI(TAG, "BME280 power from GPIOs: VCC=%d, GND=%d (-1 = header pin)",
                 CONFIG_PIGALARM_BME280_PWR_GPIO, CONFIG_PIGALARM_BME280_GND_GPIO);
        vTaskDelay(pdMS_TO_TICKS(10));      /* BME280 start-up is 2 ms */
    }
}

esp_err_t bme280_sensor_init(void)
{
    bme280_power_pins();

    i2c_master_bus_config_t bus_cfg = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = CONFIG_PIGALARM_BME280_I2C_PORT,
        .scl_io_num = CONFIG_PIGALARM_BME280_SCL_GPIO,
        .sda_io_num = CONFIG_PIGALARM_BME280_SDA_GPIO,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };

    esp_err_t err = i2c_new_master_bus(&bus_cfg, &s_bus_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create I2C bus %d: %s",
                 CONFIG_PIGALARM_BME280_I2C_PORT, esp_err_to_name(err));
        return err;
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = CONFIG_PIGALARM_BME280_I2C_ADDR,
        .scl_speed_hz = CONFIG_PIGALARM_BME280_I2C_HZ,
    };

    err = i2c_master_bus_add_device(s_bus_handle, &dev_cfg, &s_dev_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to add BME280 device: %s", esp_err_to_name(err));
        return err;
    }

    if (bme280_probe_and_calibrate() != ESP_OK) {
        ESP_LOGW(TAG, "BME280 not detected at boot; will retry on poll and raise fault if missing");
    }

    return ESP_OK;
}

/* Bosch datasheet integer compensation formulas -> MKS floats */
static void bme280_compensate(int32_t adc_T, int32_t adc_P, int32_t adc_H,
                              float *out_temp_c, float *out_press_pa, float *out_hum_rh)
{
    int32_t var1 = ((((adc_T >> 3) - ((int32_t)s_calib.dig_T1 << 1))) *
                    ((int32_t)s_calib.dig_T2)) >> 11;
    int32_t var2 = (((((adc_T >> 4) - ((int32_t)s_calib.dig_T1)) *
                      ((adc_T >> 4) - ((int32_t)s_calib.dig_T1))) >> 12) *
                    ((int32_t)s_calib.dig_T3)) >> 14;
    int32_t t_fine = var1 + var2;
    int32_t T = (t_fine * 5 + 128) >> 8;
    *out_temp_c = (float)T / 100.0f;

    /* Pressure (Pa) */
    int64_t p_var1 = ((int64_t)t_fine) - 128000;
    int64_t p_var2 = p_var1 * p_var1 * (int64_t)s_calib.dig_P6;
    p_var2 = p_var2 + ((p_var1 * (int64_t)s_calib.dig_P5) << 17);
    p_var2 = p_var2 + (((int64_t)s_calib.dig_P4) << 35);
    p_var1 = ((p_var1 * p_var1 * (int64_t)s_calib.dig_P3) >> 8) +
             ((p_var1 * (int64_t)s_calib.dig_P2) << 12);
    p_var1 = (((((int64_t)1) << 47) + p_var1)) * ((int64_t)s_calib.dig_P1) >> 33;

    if (p_var1 == 0) {
        *out_press_pa = 0.0f;
    } else {
        int64_t p = 1048576 - adc_P;
        p = (((p << 31) - p_var2) * 3125) / p_var1;
        p_var1 = (((int64_t)s_calib.dig_P9) * (p >> 13) * (p >> 13)) >> 25;
        p_var2 = (((int64_t)s_calib.dig_P8) * p) >> 19;
        p = ((p + p_var1 + p_var2) >> 8) + (((int64_t)s_calib.dig_P7) << 4);
        *out_press_pa = (float)p / 256.0f;
    }

    /* Humidity (%RH) */
    int32_t v_x1 = t_fine - ((int32_t)76800);
    v_x1 = (((((adc_H << 14) - (((int32_t)s_calib.dig_H4) << 20) -
               (((int32_t)s_calib.dig_H5) * v_x1)) + ((int32_t)16384)) >> 15) *
            (((((((v_x1 * ((int32_t)s_calib.dig_H6)) >> 10) *
                 (((v_x1 * ((int32_t)s_calib.dig_H3)) >> 11) + ((int32_t)32768))) >> 10) +
               ((int32_t)2097152)) * ((int32_t)s_calib.dig_H2) + 8192) >> 14));
    v_x1 = v_x1 - (((((v_x1 >> 15) * (v_x1 >> 15)) >> 7) * ((int32_t)s_calib.dig_H1)) >> 4);
    v_x1 = (v_x1 < 0) ? 0 : v_x1;
    v_x1 = (v_x1 > 419430400) ? 419430400 : v_x1;
    *out_hum_rh = (float)(v_x1 >> 12) / 1024.0f;
}

esp_err_t bme280_sensor_read(bme280_reading_t *out)
{
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    out->timestamp_us = esp_timer_get_time();

    if (!s_dev_handle) {
        s_consecutive_errors++;
        out->consecutive_errors = s_consecutive_errors;
        return ESP_ERR_INVALID_STATE;
    }

    if (!s_calibrated) {
        if (bme280_probe_and_calibrate() != ESP_OK) {
            s_consecutive_errors++;
            out->consecutive_errors = s_consecutive_errors;
            if ((s_consecutive_errors % 5) == 0 && s_bus_handle) {
                i2c_master_bus_reset(s_bus_handle);
            }
            return ESP_FAIL;
        }
    }

    /* Verify chip ID is still responding to catch hot-disconnects */
    uint8_t chip_id = 0;
    esp_err_t err = bme280_read_regs(BME280_REG_CHIP_ID, &chip_id, 1);
    if (err != ESP_OK || chip_id != s_chip_id) {
        s_calibrated = false;
        s_consecutive_errors++;
        out->consecutive_errors = s_consecutive_errors;
        ESP_LOGW(TAG, "BME280 chip-ID check failed (err=%s, id=0x%02X, misses=%lu)",
                 esp_err_to_name(err), chip_id, (unsigned long)s_consecutive_errors);
        if (s_bus_handle) {
            i2c_master_bus_reset(s_bus_handle);
        }
        return ESP_FAIL;
    }

    /* Trigger forced measurement: 1x temp, 1x pressure, forced mode (0x25) */
    const bool humid = (s_chip_id == BME280_CHIP_ID_EXPECTED);
    if (humid) {
        err = bme280_write_reg(BME280_REG_CTRL_HUM, 0x01);
    }
    if (err == ESP_OK) {
        err = bme280_write_reg(BME280_REG_CTRL_MEAS, 0x25);
    }
    if (err != ESP_OK) {
        s_calibrated = false;
        s_consecutive_errors++;
        out->consecutive_errors = s_consecutive_errors;
        return err;
    }

    /* Measurement takes ~9.3 ms at 1x oversampling; wait 20 ms for margin */
    vTaskDelay(pdMS_TO_TICKS(20));

    uint8_t raw[8] = {0};
    err = bme280_read_regs(BME280_REG_DATA_START, raw, humid ? sizeof(raw) : 6);
    if (err != ESP_OK) {
        s_calibrated = false;
        s_consecutive_errors++;
        out->consecutive_errors = s_consecutive_errors;
        return err;
    }

    int32_t adc_P = ((int32_t)raw[0] << 12) | ((int32_t)raw[1] << 4) | (raw[2] >> 4);
    int32_t adc_T = ((int32_t)raw[3] << 12) | ((int32_t)raw[4] << 4) | (raw[5] >> 4);
    int32_t adc_H = ((int32_t)raw[6] << 8)  | raw[7];

    /* Uninitialized / stuck bus check */
    if (adc_T == 0x80000 || adc_T == 0x00000 || adc_T == 0xFFFFF) {
        s_calibrated = false;
        s_consecutive_errors++;
        out->consecutive_errors = s_consecutive_errors;
        ESP_LOGW(TAG, "BME280 raw temp invalid: 0x%05lX", (unsigned long)adc_T);
        return ESP_ERR_INVALID_RESPONSE;
    }

    float temp_c = 0.0f, press_pa = 0.0f, hum_rh = 0.0f;
    bme280_compensate(adc_T, adc_P, adc_H, &temp_c, &press_pa, &hum_rh);

    /* Sanity bounds check (-55 C .. +105 C) */
    if (temp_c < -55.0f || temp_c > 105.0f) {
        s_calibrated = false;
        s_consecutive_errors++;
        out->consecutive_errors = s_consecutive_errors;
        ESP_LOGW(TAG, "BME280 out-of-range temp: %.2f C", temp_c);
        return ESP_ERR_INVALID_RESPONSE;
    }

    s_consecutive_errors = 0;
    out->valid = true;
    out->temperature_c = temp_c;
    out->pressure_pa = press_pa;
    out->humidity_rh = humid ? hum_rh : NAN;
    out->consecutive_errors = 0;
    return ESP_OK;
}
