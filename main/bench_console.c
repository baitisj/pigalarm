/* The bench console: PigAlarm's settings set over the serial console, so the bench (blowfang's
   runner, esp32.console with "send") can change them with nobody at the touchscreen (Jeff,
   2026-12-15: the K6 showed TOO COLD at work, "Can you adjust it?").

   Lines, ended by CR or LF:
     pig show             the settings and the boot count (as the boot's "Loaded settings" line),
                          then the screen: on or saver, idle time, saver time, brightness, unit
     pig thresh C         the alarm threshold in degrees C, e.g. "pig thresh 12.5" (-40.0 to 60.0,
                          saved in NVS as the touchscreen's arrows save it)
     pig show             (also the repeater battery's last read: charge, volts, amps, age)
     pig batt PCT         the low-battery alarm, 0 (off) to 90 %, e.g. "pig batt 10" (saved in NVS)
     pig battv V          the low-voltage alarm, 0 (off) or 9.00 to 14.00 V, e.g. "pig battv 12.0"
     pig ntfy             phone alerts: on/off, server, topic (masked: bench logs can be public),
                          token set or not, Wi-Fi, waiting, sent, last HTTP status
     pig ntfy on|off      switch phone alerts on or off (saved in NVS)
     pig ntfy test        queue a test message to the phones
     pig ntfy url URL     the ntfy server, e.g. "pig ntfy url https://ntfy.sh"
     pig ntfy topic T     the topic (A-Z a-z 0-9 _ -); "pig ntfy topic new" makes a random one.
                          Bench jobs sit on a public branch: set a real topic or token on the
                          touchscreen, not through a bench job
     pig ntfy token T     the access token, "pig ntfy token -" clears it (never printed)
     pig show             (also Wi-Fi: state, network, IP, signal; the clock: time, zone, synced; heap: free RAM)
     pig wifi on|off      the Wi-Fi switch (saved in NVS, as the touchscreen's)
     pig wifi scan        scan and list the networks nearby (names, signal, saved)
     pig mirror           the web screen mirror: on/off, password set or not, its address
     pig mirror on|off    turn the mirror on or off (saved)
     pig mirror pass WORD the password the browser asks for (saved); pig mirror nopass: none
     pig state            send the current state once over Bluetooth (ALERT, FAULT, or CLEAR with
                          the last reading, and BATT LOW while the battery is low), for a receiver
                          that missed a CLEAR
     pig find on|off      the battery finder (as the FIND BATTERIES screen runs it), on or off
     pig use BATT_xxxx    watch the battery with that label from now on, as USE on the screen
                          does (the finder must have heard it)
     pig find             what the finder has heard: each device's label (BATT_ and the address's
                          last two bytes, not the whole address: bench logs get published), name,
                          signal and charge
   Anything else is answered with "bench_console: unknown". Only the console UART: never over the
   air or Bluetooth. */
#include "bench_console.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "alert_manager.h"
#include "app_config.h"
#include "ble_bms.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "net_time.h"
#include "lv_mem_psram.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ntfy_client.h"
#include "screen_mirror.h"
#include "sdkconfig.h"
#include "ui_main.h"
#include "wifi_manager.h"

static const char *TAG = "bench_console";

#if CONFIG_ESP_CONSOLE_UART
#define CON_UART CONFIG_ESP_CONSOLE_UART_NUM
#define CON_LINE_MAX 128

static void ntfy_show(void);

static void show(void)
{
    pigalarm_settings_t cfg;
    app_config_get(&cfg);
    ESP_LOGI(TAG, "settings: threshold=%.1f C, hysteresis=%.1f C, realert=%lu s, batt alarm=%u%% / %u.%02u V, boot=%lu",
             decic_to_c(cfg.threshold_decic), decic_to_c(cfg.hysteresis_decic),
             (unsigned long)cfg.realert_s, (unsigned)cfg.batt_low_pct,
             (unsigned)cfg.batt_low_cv / 100u, (unsigned)cfg.batt_low_cv % 100u, (unsigned long)cfg.boot_count);
    ble_bms_status_t b;
    ble_bms_get_status(&b);
    if (!b.enabled) {
        ESP_LOGI(TAG, "battery: none configured");
    } else if (b.reads == 0) {
        ESP_LOGI(TAG, "battery: no read yet (fails=%lu%s%s)", (unsigned long)b.fails,
                 b.last_error[0] ? ", last: " : "", b.last_error);
    } else {
        ESP_LOGI(TAG, "battery: %u%% %u.%02u V %ld mA, %s, %lu s ago, reads=%lu fails=%lu%s%s",
                 b.basic.soc_pct, b.basic.voltage_cv / 100u, b.basic.voltage_cv % 100u,
                 (long)b.basic.current_ca * 10, b.valid ? "fresh" : "STALE", (unsigned long)b.age_s,
                 (unsigned long)b.reads, (unsigned long)b.fails, b.last_error[0] ? ", last: " : "",
                 b.last_error);
    }
    bool saving;
    uint32_t idle_ms;
    ui_main_screen_status(&saving, &idle_ms);
    ESP_LOGI(TAG, "screen: %s, idle=%lu s, saver=%u s, brightness=%u%%, unit=%s",
             saving ? "saver" : "on", (unsigned long)(idle_ms / 1000u),
             (unsigned)cfg.screensaver_s, (unsigned)cfg.brightness_pct,
             cfg.unit_mode == UNIT_MODE_FREEDOM ? "F" : "C");
    ntfy_show();
    screen_mirror_log_status();
    wifi_mgr_status_t w;
    wifi_manager_get_status(&w);
    wifi_mgr_saved_t saved[WIFI_MGR_SAVED_MAX];
    size_t n_saved = wifi_manager_get_saved(saved, WIFI_MGR_SAVED_MAX);
    ESP_LOGI(TAG, "wifi: %s%s%s, ip=%s, rssi=%d, saved=%u%s%s", wifi_manager_state_name(w.state),
             w.ssid[0] ? " " : "", w.ssid, w.ip[0] ? w.ip : "-", (int)w.rssi, (unsigned)n_saved,
             w.message[0] ? ", " : "", w.message);
    char clock[16], date[32];
    net_time_format_clock(clock, sizeof clock);
    net_time_format_date(date, sizeof date);
    ESP_LOGI(TAG, "clock: %s %s, zone=%s, synced=%s", date[0] ? date : "-", clock,
             net_time_zone(net_time_get_zone())->id, net_time_is_synced() ? "yes" : "no");
    lv_mem_psram_report_t m;
    lv_mem_psram_report(&m);
    ESP_LOGI(TAG, "heap: internal free=%u min=%u largest=%u, psram free=%u, lvgl=%s",
             (unsigned)m.internal_free, (unsigned)m.internal_min, (unsigned)m.internal_largest,
             (unsigned)m.psram_free, m.lvgl_in_psram ? "psram" : "malloc");
}

static void wifi_scan_list(void)
{
    wifi_manager_scan();
    vTaskDelay(pdMS_TO_TICKS(8000));
    wifi_mgr_ap_t ap[WIFI_MGR_SCAN_MAX];
    size_t n = wifi_manager_get_scan(ap, WIFI_MGR_SCAN_MAX);
    ESP_LOGI(TAG, "wifi scan: %u networks", (unsigned)n);
    for (size_t i = 0; i < n; i++) {
        ESP_LOGI(TAG, "  %4d dBm ch%-2u %s%s%s", (int)ap[i].rssi, (unsigned)ap[i].channel, ap[i].ssid,
                 ap[i].secure ? "" : " (open)", ap[i].saved ? " [saved]" : "");
    }
}

static void ntfy_show(void)
{
    pigalarm_ntfy_settings_t n;
    app_config_get_ntfy(&n);
    ntfy_status_t st;
    ntfy_client_get_status(&st);
    char masked[40];
    ntfy_topic_masked(masked, sizeof(masked), n.topic);
    char age[24] = "never";
    if (st.last_ok_age_s != UINT32_MAX) {
        snprintf(age, sizeof(age), "%lu s ago", (unsigned long)st.last_ok_age_s);
    }
    ESP_LOGI(TAG, "ntfy: %s, %s topic %s, token %s, wifi=%s, waiting=%u (retry in %lu s), sent=%lu, failed=%lu, "
             "dropped=%lu, last HTTP %d, last ok %s%s%s",
             n.enabled ? "on" : "off", n.url, masked, n.token[0] ? "set" : "none", st.wifi ? "up" : "down",
             (unsigned)st.pending, (unsigned long)st.retry_in_s, (unsigned long)st.sent, (unsigned long)st.failed,
             (unsigned long)st.dropped, st.last_http, age, st.last_error[0] ? ", last: " : "", st.last_error);
}

static void ntfy_cmd(const char *arg)
{
    esp_err_t err = ESP_OK;
    if (!arg[0]) {
        /* just show it */
    } else if (strcmp(arg, "on") == 0 || strcmp(arg, "off") == 0) {
        bool on = arg[1] == 'n';
        err = app_config_set_ntfy_enabled(on);
        if (!on) {
            ntfy_client_flush();
        }
    } else if (strcmp(arg, "test") == 0) {
        err = ntfy_client_send_test();
    } else if (strncmp(arg, "url ", 4) == 0) {
        err = app_config_set_ntfy_url(arg + 4);
        if (err == ESP_OK) {
            ntfy_client_flush();
        }
    } else if (strcmp(arg, "topic new") == 0) {
        err = app_config_new_ntfy_topic(NULL, 0);
        ntfy_client_flush();
    } else if (strncmp(arg, "topic ", 6) == 0) {
        err = app_config_set_ntfy_topic(arg + 6);
        if (err == ESP_OK) {
            ntfy_client_flush();
        }
    } else if (strncmp(arg, "token ", 6) == 0) {
        err = app_config_set_ntfy_token(strcmp(arg + 6, "-") == 0 ? "" : arg + 6);
    } else {
        ESP_LOGW(TAG, "pig ntfy: on, off, test, url URL, topic T, topic new, token T (- clears)");
        return;
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "pig ntfy: %s", esp_err_to_name(err));
    }
    ntfy_show();
}

static void find_list(void)
{
    static bms_disc_entry_t e[BMS_DISC_MAX];
    uint32_t now;
    int watched;
    size_t n = ble_bms_discover_get(e, BMS_DISC_MAX, &now, &watched);
    char d[128];
    ble_bms_describe(d, sizeof d);
    ESP_LOGI(TAG, "finder: %s, %u heard; %s", ble_bms_discovering() ? "on" : "off", (unsigned)n, d);
    for (size_t i = 0; i < n; i++) {
        char label[20];
        bms_disc_label(e[i].addr, label, sizeof label);
        ESP_LOGI(TAG, "finder: %s%s '%s' %s %d dBm %lu s ago, read %s %u%% %u.%02u V%s%s", label,
                 (int)i == watched ? " (watched)" : "", e[i].name,
                 e[i].guess == BMS_DISC_JBD ? "JBD" : e[i].guess == BMS_DISC_ECO ? "ECO" : "other", e[i].rssi,
                 (unsigned long)((now - e[i].seen_ms) / 1000u),
                 e[i].read == BMS_DISC_READ_OK ? "ok" : e[i].read == BMS_DISC_READ_BUSY ? "busy" :
                 e[i].read == BMS_DISC_READ_FAILED ? "failed" : "none",
                 e[i].soc_pct, e[i].voltage_cv / 100u, e[i].voltage_cv % 100u, e[i].err[0] ? ": " : "", e[i].err);
    }
}

static void handle(const char *ln)
{
    if (strcmp(ln, "pig ntfy") == 0) {
        ntfy_cmd("");
    } else if (strncmp(ln, "pig ntfy ", 9) == 0) {
        ntfy_cmd(ln + 9);
    } else if (strcmp(ln, "pig show") == 0) {
        show();
    } else if (strcmp(ln, "pig wifi on") == 0 || strcmp(ln, "pig wifi off") == 0) {
        bool on = ln[10] == 'n';
        esp_err_t err = wifi_manager_set_enabled(on);
        ESP_LOGI(TAG, "pig wifi %s: %s", on ? "on" : "off", esp_err_to_name(err));
    } else if (strcmp(ln, "pig wifi scan") == 0) {
        wifi_scan_list();
    } else if (strcmp(ln, "pig find") == 0) {
        find_list();
    } else if (strncmp(ln, "pig use ", 8) == 0) {
        bool ok = ble_bms_use_label(ln + 8);
        ESP_LOGI(TAG, "pig use %s: %s", ln + 8, ok ? "watching it from now on" : "not heard by the finder (pig find on first)");
    } else if (strcmp(ln, "pig find on") == 0 || strcmp(ln, "pig find off") == 0) {
        ble_bms_discover(ln[10] == 'n', false);
        ESP_LOGI(TAG, "%s", ln);
    } else if (strcmp(ln, "pig mirror") == 0 || strncmp(ln, "pig mirror ", 11) == 0) {
        screen_mirror_console(ln + 10);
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
    } else if (strncmp(ln, "pig battv ", 10) == 0) {
        char *end;
        float v = strtof(ln + 10, &end);
        if (end == ln + 10 || *end != '\0' || !(v == 0.0f || (v >= 9.0f && v <= 14.0f))) {
            ESP_LOGW(TAG, "pig battv: the low-voltage alarm in volts, 0 (off) or 9.00 to 14.00, e.g. pig battv 12.0");
            return;
        }
        esp_err_t err = app_config_set_batt_low_cv((uint16_t)lroundf(v * 100.0f));
        ESP_LOGI(TAG, "pig battv %.2f V: %s", v, esp_err_to_name(err));
        show();
    } else if (strncmp(ln, "pig batt ", 9) == 0) {
        char *end;
        long pct = strtol(ln + 9, &end, 10);
        if (end == ln + 9 || *end != '\0' || pct < 0 || pct > PIGALARM_BATT_LOW_MAX_PCT) {
            ESP_LOGW(TAG, "pig batt: the low-battery alarm in %%, 0 (off) to %d, e.g. pig batt 10",
                     PIGALARM_BATT_LOW_MAX_PCT);
            return;
        }
        esp_err_t err = app_config_set_batt_low_pct((uint8_t)pct);
        ESP_LOGI(TAG, "pig batt %ld%%: %s", pct, esp_err_to_name(err));
        show();
    } else if (ln[0]) {
        ESP_LOGW(TAG, "unknown: %s", ln);
    }
}

static void console_task(void *arg)
{
    (void)arg;
    char ln[CON_LINE_MAX + 1];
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
        } else if (n < CON_LINE_MAX) {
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
    xTaskCreate(console_task, "bench_con", 6144, NULL, 2, NULL);
    ESP_LOGI(TAG, "bench console on UART%d: pig show, pig thresh C, pig batt PCT, pig battv V, pig wifi on|off|scan, "
             "pig ntfy, pig state, pig find, pig mirror", CON_UART);
}
#else
void bench_console_start(void)
{
    ESP_LOGI(TAG, "no bench console: the console is not a UART");
}
#endif
