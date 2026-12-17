#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "ntfy_msg.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    UNIT_MODE_MKS = 0,          /* Celsius, hPa/Pa */
    UNIT_MODE_FREEDOM = 1,      /* Fahrenheit ("Freedom Units") */
} pigalarm_unit_mode_t;

typedef struct {
    int32_t threshold_decic;    /* Alert threshold in tenths of deg C (e.g. 20 = 2.0 C) */
    int32_t hysteresis_decic;   /* Clear hysteresis in tenths of deg C (e.g. 10 = 1.0 C) */
    uint32_t realert_s;         /* Periodic re-alert interval in seconds, 30..1200 */
    pigalarm_unit_mode_t unit_mode;
    uint16_t screensaver_s;     /* Seconds idle before the screen turns off; 0 = never */
    uint8_t brightness_pct;     /* Backlight brightness, 10..100 % */
    uint8_t batt_low_pct;       /* Repeater battery alarm at or below this charge, 0..90 % (0: off) */
    uint16_t batt_low_cv;       /* ... or at or below this pack voltage, 1/100 V, 0 or 900..1400 (0: off) */
    uint32_t boot_count;        /* Boots since NVS was last erased (shows settings persist) */
    bool bms_picked;            /* a repeater battery was picked on the FIND BATTERIES screen: */
    uint8_t bms_addr[6];        /* ... its address (NimBLE order: [0] is the last byte) */
    uint8_t bms_addr_type;      /* ... public (0) or random (1) */
    char bms_label[20];         /* ... and its name for people ("BATT_46B0") */
} pigalarm_settings_t;

#define PIGALARM_BRIGHTNESS_MIN_PCT 10
#define PIGALARM_BRIGHTNESS_MAX_PCT 100

/**
 * Initialize NVS and load persisted settings (falling back to Kconfig defaults).
 */
esp_err_t app_config_init(void);

/**
 * Thread-safe copy of current settings.
 */
void app_config_get(pigalarm_settings_t *out);

/**
 * Update low-temperature threshold (in tenths of deg C) and persist to NVS.
 */
esp_err_t app_config_set_threshold_decic(int32_t threshold_decic);

/**
 * Update display unit preference (MKS vs Freedom Units) and persist to NVS.
 */
esp_err_t app_config_set_unit_mode(pigalarm_unit_mode_t mode);

/**
 * Update the screen-saver timeout (seconds idle, 0 = never, at most 3600) and persist to NVS.
 */
esp_err_t app_config_set_screensaver_s(uint16_t seconds);

/**
 * Update the backlight brightness (clamped to 10..100 %) and persist to NVS.
 */
esp_err_t app_config_set_brightness_pct(uint8_t percent);

/**
 * Update the alarm repeat interval (clamped to 30..1200 seconds) and persist to NVS.
 */
esp_err_t app_config_set_realert_s(uint32_t seconds);

/**
 * Update the low-battery alarm threshold (clamped to 0..90 %, 0 = no alarm) and persist to NVS.
 */
esp_err_t app_config_set_batt_low_pct(uint8_t percent);

#define PIGALARM_BATT_LOW_MAX_PCT 90

/**
 * Update the low-battery voltage alarm (hundredths of a volt; 0 = off, else clamped to 9.00..14.00 V)
 * and persist to NVS.
 */
esp_err_t app_config_set_batt_low_cv(uint16_t cv);

/**
 * Watch this repeater battery from now on (picked on the FIND BATTERIES screen) instead of the one
 * the build names (CONFIG_PIGALARM_BMS_NAME / _ADDR / _ADDR_SHA256), and persist it to NVS.
 * addr NULL forgets the pick (back to the build's battery).
 */
esp_err_t app_config_set_bms(const uint8_t addr[6], uint8_t addr_type, const char *label);

#define PIGALARM_BATT_LOW_MIN_CV 900
#define PIGALARM_BATT_LOW_MAX_CV 1400

#define PIGALARM_REALERT_MIN_S 30
#define PIGALARM_REALERT_MAX_S 1200

/* Phone alerts over ntfy (main/ntfy_client.c), kept apart from pigalarm_settings_t so the
 * strings aren't copied on every app_config_get */
typedef struct {
    bool enabled;
    char url[NTFY_URL_MAX];         /* server, e.g. "https://ntfy.sh" (no trailing slash) */
    char topic[NTFY_TOPIC_MAX];     /* made at random on first boot: "pigalarm-..." */
    char token[NTFY_TOKEN_MAX];     /* "" = none, else an access token sent as Bearer */
} pigalarm_ntfy_settings_t;

void app_config_get_ntfy(pigalarm_ntfy_settings_t *out);

esp_err_t app_config_set_ntfy_enabled(bool enabled);

/* ESP_ERR_INVALID_ARG (and nothing saved) unless ntfy_url_valid(); a trailing slash is dropped */
esp_err_t app_config_set_ntfy_url(const char *url);

/* ESP_ERR_INVALID_ARG unless ntfy_topic_valid() */
esp_err_t app_config_set_ntfy_topic(const char *topic);

/* "" clears it. ESP_ERR_INVALID_ARG for spaces, quotes or anything but printable ASCII. */
esp_err_t app_config_set_ntfy_token(const char *token);

/* A new random topic ("pigalarm-" + 16 characters), saved and copied to out (may be NULL).
 * Phones subscribed to the old one stop getting alerts until they subscribe to this one. */
esp_err_t app_config_new_ntfy_topic(char *out, size_t size);

/**
 * Helper conversions between internal MKS (deg C) and display Freedom Units (deg F).
 */
static inline float c_to_f(float temp_c) {
    return (temp_c * 9.0f / 5.0f) + 32.0f;
}

static inline float decic_to_c(int32_t decic) {
    return (float)decic / 10.0f;
}

static inline float f_to_c(float temp_f) {
    return (temp_f - 32.0f) * 5.0f / 9.0f;
}

#ifdef __cplusplus
}
#endif
