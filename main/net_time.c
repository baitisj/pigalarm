#include "net_time.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "sdkconfig.h"
#include "wifi_manager.h"

static const char *TAG = "net_time";

#define NVS_NS "net_time"
#define KEY_ZONE "zone"
#define KEY_24H "h24"
#define KEY_SERVER "server"

/* 2025-01-01: a clock earlier than this has never been set */
#define CLOCK_VALID_AFTER 1735689600

static const net_time_zone_t ZONES[] = {
    {"America/Los_Angeles", "Pacific (Los Angeles, Seattle)", "PST8PDT,M3.2.0,M11.1.0"},
    {"America/Denver", "Mountain (Denver)", "MST7MDT,M3.2.0,M11.1.0"},
    {"America/Phoenix", "Arizona (Phoenix)", "MST7"},
    {"America/Chicago", "Central (Chicago)", "CST6CDT,M3.2.0,M11.1.0"},
    {"America/New_York", "Eastern (New York)", "EST5EDT,M3.2.0,M11.1.0"},
    {"America/Halifax", "Atlantic (Halifax)", "AST4ADT,M3.2.0,M11.1.0"},
    {"America/St_Johns", "Newfoundland (St. John's)", "NST3:30NDT,M3.2.0,M11.1.0"},
    {"America/Anchorage", "Alaska (Anchorage)", "AKST9AKDT,M3.2.0,M11.1.0"},
    {"Pacific/Honolulu", "Hawaii (Honolulu)", "HST10"},
    {"UTC", "UTC", "UTC0"},
    {"Europe/London", "UK, Ireland (London)", "GMT0BST,M3.5.0/1,M10.5.0"},
    {"Europe/Berlin", "Central Europe (Berlin, Paris)", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Europe/Athens", "Eastern Europe (Athens, Kyiv)", "EET-2EEST,M3.5.0/3,M10.5.0/4"},
    {"Asia/Kolkata", "India (Kolkata)", "IST-5:30"},
    {"Asia/Shanghai", "China (Shanghai)", "CST-8"},
    {"Asia/Tokyo", "Japan (Tokyo)", "JST-9"},
    {"Australia/Sydney", "Australia East (Sydney)", "AEST-10AEDT,M10.1.0,M4.1.0/3"},
    {"Pacific/Auckland", "New Zealand (Auckland)", "NZST-12NZDT,M9.5.0,M4.1.0/3"},
};
#define N_ZONES (sizeof(ZONES) / sizeof(ZONES[0]))

static SemaphoreHandle_t s_lock;
static size_t s_zone;
static bool s_24h;
static char s_server[64];               /* lwIP keeps a pointer to this while SNTP runs */
static volatile bool s_synced;
static volatile time_t s_last_sync;
static bool s_sntp_up;

static void lock(void)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}

static void unlock(void)
{
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

static void apply_zone(void)
{
    setenv("TZ", ZONES[s_zone].posix, 1);
    tzset();
}

static void on_sync(struct timeval *tv)
{
    s_last_sync = tv->tv_sec;
    s_synced = true;
    char c[16], d[24];
    net_time_format_date(d, sizeof d);
    net_time_format_clock(c, sizeof c);
    ESP_LOGI(TAG, "Clock set from %s: %s %s (%s)", s_server, d, c, ZONES[s_zone].id);
}

static void sntp_up(void)
{
    if (s_sntp_up) {
        esp_netif_sntp_deinit();
        s_sntp_up = false;
    }
    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG(s_server);
    cfg.start = false;
    cfg.wait_for_sync = false;
    cfg.sync_cb = on_sync;
    esp_err_t err = esp_netif_sntp_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "SNTP: %s", esp_err_to_name(err));
        return;
    }
    s_sntp_up = true;
    if (wifi_manager_is_connected()) {
        esp_netif_sntp_start();
    }
}

static void on_got_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    (void)data;
    if (s_sntp_up) {
        esp_netif_sntp_start();             /* (starts it, or asks again at once) */
    }
}

static esp_err_t save_str(const char *key, const char *v)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_str(h, key, v);
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    return err;
}

esp_err_t net_time_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_zone = 0;
    for (size_t i = 0; i < N_ZONES; i++) {
        if (strcmp(ZONES[i].id, CONFIG_PIGALARM_TZ_DEFAULT) == 0) {
            s_zone = i;
        }
    }
#ifdef CONFIG_PIGALARM_CLOCK_24H
    s_24h = true;
#else
    s_24h = false;
#endif
    snprintf(s_server, sizeof s_server, "%s", CONFIG_PIGALARM_NTP_SERVER);

    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        char buf[64];
        size_t len = sizeof buf;
        if (nvs_get_str(h, KEY_ZONE, buf, &len) == ESP_OK) {
            for (size_t i = 0; i < N_ZONES; i++) {
                if (strcmp(ZONES[i].id, buf) == 0) {
                    s_zone = i;
                }
            }
        }
        uint8_t v;
        if (nvs_get_u8(h, KEY_24H, &v) == ESP_OK) {
            s_24h = v != 0;
        }
        len = sizeof buf;
        if (nvs_get_str(h, KEY_SERVER, buf, &len) == ESP_OK && buf[0]) {
            snprintf(s_server, sizeof s_server, "%s", buf);
        }
        nvs_close(h);
    }
    apply_zone();
    ESP_LOGI(TAG, "Time zone %s, %s clock, server %s%s", ZONES[s_zone].id, s_24h ? "24 h" : "12 h", s_server,
             net_time_clock_valid() ? " (clock kept through the restart)" : "");

    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &on_got_ip, NULL, NULL);
    sntp_up();
    return ESP_OK;
}

bool net_time_is_synced(void)
{
    return s_synced;
}

bool net_time_clock_valid(void)
{
    return s_synced || time(NULL) > CLOCK_VALID_AFTER;
}

time_t net_time_last_sync(void)
{
    return s_last_sync;
}

size_t net_time_zone_count(void)
{
    return N_ZONES;
}

const net_time_zone_t *net_time_zone(size_t i)
{
    return i < N_ZONES ? &ZONES[i] : NULL;
}

size_t net_time_get_zone(void)
{
    return s_zone;
}

esp_err_t net_time_set_zone(size_t i)
{
    if (i >= N_ZONES) {
        return ESP_ERR_INVALID_ARG;
    }
    lock();
    s_zone = i;
    apply_zone();
    unlock();
    esp_err_t err = save_str(KEY_ZONE, ZONES[i].id);
    ESP_LOGI(TAG, "Saved time zone %s (%s)", ZONES[i].id, esp_err_to_name(err));
    return err;
}

bool net_time_get_24h(void)
{
    return s_24h;
}

esp_err_t net_time_set_24h(bool on)
{
    s_24h = on;
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, KEY_24H, on ? 1 : 0);
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    return err;
}

void net_time_get_server(char *buf, size_t len)
{
    lock();
    snprintf(buf, len, "%s", s_server);
    unlock();
}

esp_err_t net_time_set_server(const char *host)
{
    if (host == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    while (*host == ' ') {
        host++;
    }
    size_t n = strlen(host);
    while (n > 0 && host[n - 1] == ' ') {
        n--;
    }
    if (n == 0 || n >= sizeof s_server) {
        return ESP_ERR_INVALID_ARG;
    }
    lock();
    if (s_sntp_up) {
        esp_netif_sntp_deinit();            /* (lwIP holds the old name: stop before changing it) */
        s_sntp_up = false;
    }
    memcpy(s_server, host, n);
    s_server[n] = '\0';
    unlock();
    esp_err_t err = save_str(KEY_SERVER, s_server);
    ESP_LOGI(TAG, "Saved time server %s (%s)", s_server, esp_err_to_name(err));
    sntp_up();
    return err;
}

void net_time_sync_now(void)
{
    if (s_sntp_up && wifi_manager_is_connected()) {
        esp_netif_sntp_start();
    }
}

static bool local_now(struct tm *tm)
{
    if (!net_time_clock_valid()) {
        return false;
    }
    time_t now = time(NULL);
    lock();
    localtime_r(&now, tm);
    unlock();
    return true;
}

void net_time_format_clock(char *buf, size_t len)
{
    struct tm tm;
    if (!local_now(&tm)) {
        snprintf(buf, len, "--:--");
        return;
    }
    if (s_24h) {
        strftime(buf, len, "%H:%M", &tm);
    } else {
        int h = tm.tm_hour % 12;
        snprintf(buf, len, "%d:%02d %s", h ? h : 12, tm.tm_min, tm.tm_hour < 12 ? "AM" : "PM");
    }
}

void net_time_format_date(char *buf, size_t len)
{
    struct tm tm;
    if (!local_now(&tm)) {
        snprintf(buf, len, "%s", "");
        return;
    }
    strftime(buf, len, "%a, %b %e", &tm);
    /* "%e" pads a single-digit day with a space: "Dec  6" -> "Dec 6" */
    char *dbl = strstr(buf, "  ");
    if (dbl) {
        memmove(dbl, dbl + 1, strlen(dbl));
    }
}

void net_time_format_axis(time_t t, char *hhmm, size_t hlen, char *date, size_t dlen)
{
    struct tm tm;
    lock();
    localtime_r(&t, &tm);
    unlock();
    if (s_24h) {
        snprintf(hhmm, hlen, "%02d:%02d", tm.tm_hour, tm.tm_min);
    } else if (tm.tm_min == 0) {
        int h = tm.tm_hour % 12;
        snprintf(hhmm, hlen, "%d%s", h ? h : 12, tm.tm_hour < 12 ? "AM" : "PM");
    } else {
        int h = tm.tm_hour % 12;
        snprintf(hhmm, hlen, "%d:%02d", h ? h : 12, tm.tm_min);
    }
    snprintf(date, dlen, "%d/%02d", tm.tm_mon + 1, tm.tm_mday);
}
