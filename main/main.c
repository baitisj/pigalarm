#include "alert_manager.h"
#include "app_config.h"
#include "bench_console.h"
#include "ble_bms.h"
#include "ble_nus_client.h"
#include "bme280_sensor.h"
#include "bsp/display.h"
#include "bsp/esp-bsp.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ntfy_client.h"
#include "net_time.h"
#include "screen_mirror.h"
#include "sdkconfig.h"
#include "trend_log.h"
#include "ui_main.h"
#include "lv_mem_psram.h"
#include "wifi_manager.h"

static const char *TAG = "pigalarm";

static void sensor_poll_task(void *arg)
{
    (void)arg;
    const TickType_t delay_ticks = pdMS_TO_TICKS(CONFIG_PIGALARM_BME280_POLL_SEC * 1000);

    while (1) {
        bme280_reading_t reading;
        bme280_sensor_read(&reading);
        alert_manager_process_reading(&reading);
        if (reading.valid) {
            trend_log_add_temp(reading.temperature_c);     /* the dashboard's graph */
        }
        vTaskDelay(delay_ticks);
    }
}

/* each battery poll: the alarm, and a new good read into the battery page's graph */
static void on_battery(const ble_bms_status_t *status)
{
    static uint32_t seen_reads;
    if (status->reads != seen_reads) {
        seen_reads = status->reads;
        trend_log_add_batt_cv(status->basic.voltage_cv);
    }
    alert_manager_process_battery(status);
}

void app_main(void)
{
    ESP_LOGI(TAG, "Starting PigAlarm on Waveshare ESP32-P4-WIFI6-Touch-LCD-5");

    /* 1. Load persisted MKS settings from NVS */
    ESP_ERROR_CHECK(app_config_init());

    /* 2. Start alert state machine & dispatch queue */
    alert_manager_init();

    /* the bench's settings over the serial console (pig show, pig thresh C) */
    bench_console_start();

    /* 3. Bring up MIPI-DSI 720x1280 display + GT911 touch via Waveshare BSP */
    bsp_display_cfg_t disp_cfg = {
        .lv_adapter_cfg = ESP_LV_ADAPTER_DEFAULT_CONFIG(),
        .rotation = ESP_LV_ADAPTER_ROTATE_0,
        .tear_avoid_mode = ESP_LV_ADAPTER_TEAR_AVOID_MODE_TRIPLE_PARTIAL,
        .touch_flags = {
            .swap_xy = 0,
            .mirror_x = 0,
            .mirror_y = 0,
        },
    };
    bsp_display_start_with_config(&disp_cfg);
    {
        pigalarm_settings_t cfg;
        app_config_get(&cfg);
        bsp_display_brightness_set(cfg.brightness_pct);    /* the saved brightness, not full */
    }

    bsp_display_lock(-1);
    ui_main_init();
    bsp_display_unlock();
    {
        lv_mem_psram_report_t m;
        lv_mem_psram_report(&m);
        ESP_LOGI(TAG, "heap after UI: internal free=%u largest=%u, psram free=%u, lvgl=%s",
                 (unsigned)m.internal_free, (unsigned)m.internal_largest, (unsigned)m.psram_free,
                 m.lvgl_in_psram ? "psram" : "malloc");
    }

    /* 4. Bring up Wi-Fi 6 (ESP-Hosted over ESP32-C6) and BLE NUS client */
    /* (a Wi-Fi that won't start is shown on its page, not a reboot: the radio alarm needs none) */
    esp_err_t wifi_err = wifi_manager_init();
    if (wifi_err != ESP_OK) {
        ESP_LOGW(TAG, "Wi-Fi init returned %s (continuing without it)", esp_err_to_name(wifi_err));
    } else {
        net_time_init();
    }
    /* phone alerts: queued, sent whenever Wi-Fi is up */
    esp_err_t ntfy_err = ntfy_client_init();
    if (ntfy_err != ESP_OK) {
        ESP_LOGW(TAG, "ntfy init: %s (no phone alerts)", esp_err_to_name(ntfy_err));
    }

    ble_nus_client_set_ready_cb(alert_manager_on_link_ready);
    ble_bms_set_cb(on_battery);
    esp_err_t ble_err = ble_nus_client_init();
    if (ble_err != ESP_OK) {
        ESP_LOGW(TAG, "BLE NUS init returned %s (continuing with Wi-Fi/ntfy)",
                 esp_err_to_name(ble_err));
    }

    /* 5. Initialize dedicated BME280 I2C bus and start polling task */
    esp_err_t bme_err = bme280_sensor_init();
    if (bme_err != ESP_OK) {
        ESP_LOGE(TAG, "BME280 I2C bus init failed: %s", esp_err_to_name(bme_err));
    }
    xTaskCreate(sensor_poll_task, "bme280_poll", 4096, NULL, 4, NULL);

    /* 6. The screen in a web browser on the Wi-Fi (Settings > MIRROR turns it off) */
    esp_err_t mirror_err = screen_mirror_start();
    if (mirror_err != ESP_OK) {
        ESP_LOGW(TAG, "screen mirror: %s", esp_err_to_name(mirror_err));
    }
}
