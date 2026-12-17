#pragma once

/*
 * wifi_manager: the P4's Wi-Fi station (the ESP32-C6 co-processor's radio, over ESP-Hosted).
 *
 *  - a master switch, saved in NVS (namespace "wifi_mgr"): off stops the radio's Wi-Fi side
 *  - scans for networks on request (the Wi-Fi page asks while it is open)
 *  - remembers up to WIFI_MGR_SAVED_MAX networks, most recently used first, with their passwords
 *    (on the device only: NVS, never logged or shown), and joins the most recent one in range
 *    by itself at boot and after a drop, retrying with a growing pause (15 s .. 5 min)
 *  - joins a new network (from the list or a hidden one by name): saved only once it connects
 *
 * Everything that touches the Wi-Fi driver runs in the manager's own task; the calls below only
 * queue a request and return, so they are safe from the LVGL task and any other.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WIFI_MGR_SAVED_MAX 8
#define WIFI_MGR_SCAN_MAX 20

typedef enum {
    WIFI_MGR_OFF = 0,           /* switched off */
    WIFI_MGR_IDLE,              /* on, but no saved network in range (or none saved): retrying */
    WIFI_MGR_CONNECTING,        /* joining (ssid) */
    WIFI_MGR_CONNECTED,         /* joined (ssid), with an IPv4 address */
} wifi_mgr_state_t;

typedef struct {
    char ssid[33];
    int8_t rssi;                /* dBm */
    uint8_t channel;
    bool secure;                /* needs a password */
    bool saved;                 /* in the saved list */
} wifi_mgr_ap_t;

typedef struct {
    char ssid[33];
    bool hidden;                /* joined by name: tried even when a scan doesn't list it */
    bool has_password;
} wifi_mgr_saved_t;

typedef struct {
    bool enabled;
    wifi_mgr_state_t state;
    char ssid[33];              /* the network joined or being joined ("" if none) */
    int8_t rssi;                /* while connected */
    uint8_t channel;
    char security[16];          /* "WPA2", "WPA2/WPA3", "Open", ... while connected */
    char ip[16];                /* dotted quads while connected, "" otherwise */
    char netmask[16];
    char gateway[16];
    char dns[16];
    char mac[18];               /* the station's MAC, "" until the radio has started */
    char hostname[33];
    char message[64];           /* why the last join failed, or what is going on, for people */
    bool scanning;
    uint32_t scan_gen;          /* bumps when new scan results are in */
    uint32_t saved_gen;         /* bumps when the saved list changes */
    uint32_t connected_s;       /* seconds connected (while connected) */
} wifi_mgr_status_t;

/**
 * Start the manager: Wi-Fi driver, the saved list and switch from NVS, and (if on) joining.
 * Needs NVS (app_config_init) first. A missing co-processor is logged, not fatal.
 */
esp_err_t wifi_manager_init(void);

/**
 * True once Wi-Fi is connected and has an IPv4 address.
 */
bool wifi_manager_is_connected(void);

/**
 * Wait up to timeout_ms (UINT32_MAX: forever) for Wi-Fi to be connected with an IPv4 address.
 * ESP_OK when it is, ESP_ERR_TIMEOUT when not.
 */
esp_err_t wifi_manager_wait_connected(uint32_t timeout_ms);

/* The master switch (saved in NVS). */
esp_err_t wifi_manager_set_enabled(bool on);
bool wifi_manager_is_enabled(void);

/* Start a scan; its results come in a few seconds later (status.scan_gen bumps). */
esp_err_t wifi_manager_scan(void);

/* The last scan's networks, strongest first (one entry per name, hidden ones left out): how many. */
size_t wifi_manager_get_scan(wifi_mgr_ap_t *out, size_t max);

/* The saved networks, most recently used first (names only): how many. */
size_t wifi_manager_get_saved(wifi_mgr_saved_t *out, size_t max);

/**
 * Join a network. password: NULL to use the saved one; "" for an open network. hidden: the
 * network doesn't broadcast its name. Saved (to the front of the list) once it connects.
 */
esp_err_t wifi_manager_connect(const char *ssid, const char *password, bool hidden);

/* Forget a saved network (and leave it if it is the one joined). */
esp_err_t wifi_manager_forget(const char *ssid);

void wifi_manager_get_status(wifi_mgr_status_t *out);

/* "Connected", "Connecting", "Off", "Not connected": for status lines */
const char *wifi_manager_state_name(wifi_mgr_state_t state);

#ifdef __cplusplus
}
#endif
