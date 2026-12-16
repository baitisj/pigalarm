/* The bench console: PigAlarm's settings set over the serial console, so the bench (blowfang's
   runner, esp32.console with "send") can change them with nobody at the touchscreen (Jeff,
   2026-12-15: the K6 showed TOO COLD at work, "Can you adjust it?").

   Lines, ended by CR or LF:
     pig show             the settings and the boot count (as the boot's "Loaded settings" line),
                          then the screen: on or saver, idle time, saver time, brightness, unit
     pig thresh C         the alarm threshold in degrees C, e.g. "pig thresh 12.5" (-40.0 to 60.0,
                          saved in NVS as the touchscreen's arrows save it)
     pig state            send the current state once over Bluetooth (ALERT, FAULT, or CLEAR with
                          the last reading), for a receiver that missed a CLEAR
   Anything else is answered with "bench_console: unknown". Only the console UART: never over the
   air or Bluetooth. */
#include "bench_console.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "alert_manager.h"
#include "app_config.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "ui_main.h"

static const char *TAG = "bench_console";

#if CONFIG_ESP_CONSOLE_UART
#define CON_UART CONFIG_ESP_CONSOLE_UART_NUM
#define LINE_MAX 48

static void show(void)
{
    pigalarm_settings_t cfg;
    app_config_get(&cfg);
    ESP_LOGI(TAG, "settings: threshold=%.1f C, hysteresis=%.1f C, realert=%lu s, boot=%lu",
             decic_to_c(cfg.threshold_decic), decic_to_c(cfg.hysteresis_decic),
             (unsigned long)cfg.realert_s, (unsigned long)cfg.boot_count);
    bool saving;
    uint32_t idle_ms;
    ui_main_screen_status(&saving, &idle_ms);
    ESP_LOGI(TAG, "screen: %s, idle=%lu s, saver=%u s, brightness=%u%%, unit=%s",
             saving ? "saver" : "on", (unsigned long)(idle_ms / 1000u),
             (unsigned)cfg.screensaver_s, (unsigned)cfg.brightness_pct,
             cfg.unit_mode == UNIT_MODE_FREEDOM ? "F" : "C");
}

static void handle(const char *ln)
{
    if (strcmp(ln, "pig show") == 0) {
        show();
    } else if (strcmp(ln, "pig state") == 0) {
        alert_manager_send_state();
    } else if (strncmp(ln, "pig thresh ", 11) == 0) {
        char *end;
        float c = strtof(ln + 11, &end);
        if (end == ln + 11 || *end != '\0' || !(c >= -40.0f && c <= 60.0f)) {
            ESP_LOGW(TAG, "pig thresh: degrees C from -40.0 to 60.0, e.g. pig thresh 12.5");
            return;
        }
        esp_err_t err = app_config_set_threshold_decic((int32_t)lroundf(c * 10.0f));
        ESP_LOGI(TAG, "pig thresh %.1f C: %s", c, esp_err_to_name(err));
        show();
    } else if (ln[0]) {
        ESP_LOGW(TAG, "unknown: %s", ln);
    }
}

static void console_task(void *arg)
{
    (void)arg;
    char ln[LINE_MAX + 1];
    size_t n = 0;
    bool over = false;
    while (1) {
        uint8_t ch;
        if (uart_read_bytes(CON_UART, &ch, 1, portMAX_DELAY) != 1) {
            continue;
        }
        if (ch == '\r' || ch == '\n') {
            ln[n] = '\0';
            if (!over) {
                handle(ln);
            }
            n = 0;
            over = false;
        } else if (ch < 0x20 || ch >= 0x7F) {
            continue;                     /* not text (the UART's noise at boot): skipped */
        } else if (n < LINE_MAX) {
            ln[n++] = (char)ch;
        } else {
            over = true;                  /* too long: the whole line is dropped */
        }
    }
}

void bench_console_start(void)
{
    /* RX only: the logs keep writing to the UART as before */
    esp_err_t err = uart_is_driver_installed(CON_UART) ? ESP_OK
                  : uart_driver_install(CON_UART, 256, 0, 0, NULL, 0);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "no bench console: %s", esp_err_to_name(err));
        return;
    }
    xTaskCreate(console_task, "bench_con", 3072, NULL, 2, NULL);
    ESP_LOGI(TAG, "bench console on UART%d: pig show, pig thresh C, pig state", CON_UART);
}
#else
void bench_console_start(void)
{
    ESP_LOGI(TAG, "no bench console: the console is not a UART");
}
#endif
