#include "app_config.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

static const char *TAG = "app_config";
static const char *NVS_NAMESPACE = "pigalarm";
static const char *KEY_THRESH_DECIC = "thresh_dc";
static const char *KEY_UNIT_MODE = "unit_mode";
static const char *KEY_SAVER_S = "saver_s";
static const char *KEY_BRIGHT = "bright";
static const char *KEY_BOOTS = "boots";
static const char *KEY_REALERT = "realert_s";
static const char *KEY_BATT_LOW = "batt_low";
static const char *KEY_BATT_LOW_CV = "batt_low_cv";
static const char *KEY_NTFY_ON = "ntfy_on";
static const char *KEY_NTFY_URL = "ntfy_url";
static const char *KEY_NTFY_TOPIC = "ntfy_topic";
static const char *KEY_NTFY_TOKEN = "ntfy_tok";
static const char *KEY_BMS_ADDR = "bms_addr";       /* blob: type, then the 6 address bytes */
static const char *KEY_BMS_LABEL = "bms_label";

static SemaphoreHandle_t s_lock = NULL;
static pigalarm_settings_t s_settings = {
    .threshold_decic = CONFIG_PIGALARM_DEFAULT_THRESHOLD_DECIC,
    .hysteresis_decic = CONFIG_PIGALARM_HYSTERESIS_DECIC,
    .realert_s = CONFIG_PIGALARM_REALERT_INTERVAL_SEC,
#if CONFIG_PIGALARM_DEFAULT_UNIT_FREEDOM
    .unit_mode = UNIT_MODE_FREEDOM,
#else
    .unit_mode = UNIT_MODE_MKS,
#endif
    .screensaver_s = CONFIG_PIGALARM_SCREENSAVER_SEC,
    .brightness_pct = CONFIG_PIGALARM_BRIGHTNESS_PCT,
    .batt_low_pct = CONFIG_PIGALARM_BATT_LOW_PCT,
    .batt_low_cv = CONFIG_PIGALARM_BATT_LOW_CV,
    .boot_count = 0,
};

static pigalarm_ntfy_settings_t s_ntfy = {
    .enabled = CONFIG_PIGALARM_NTFY_ENABLE,
    .url = CONFIG_PIGALARM_NTFY_SERVER_URL,
    .topic = CONFIG_PIGALARM_NTFY_TOPIC,
    .token = CONFIG_PIGALARM_NTFY_TOKEN,
};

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

static esp_err_t save_str(const char *key, const char *v)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_str(nvs, key, v);
        if (err == ESP_OK) {
            err = nvs_commit(nvs);
        }
        nvs_close(nvs);
    }
    return err;
}

/* Write one value and commit, under the settings' own namespace */
static esp_err_t save_u8(const char *key, uint8_t v)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_u8(nvs, key, v);
        if (err == ESP_OK) {
            err = nvs_commit(nvs);
        }
        nvs_close(nvs);
    }
    return err;
}

esp_err_t app_config_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "Erasing NVS partition (%s)", esp_err_to_name(err));
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        return err;
    }

    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
    }

    nvs_handle_t nvs;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs) == ESP_OK) {
        int32_t val_i32 = 0;
        uint8_t val_u8 = 0;
        uint16_t val_u16 = 0;

        if (nvs_get_i32(nvs, KEY_THRESH_DECIC, &val_i32) == ESP_OK) {
            if (val_i32 >= -400 && val_i32 <= 600) {
                s_settings.threshold_decic = val_i32;
            }
        }
        if (nvs_get_u8(nvs, KEY_UNIT_MODE, &val_u8) == ESP_OK) {
            s_settings.unit_mode = (val_u8 == UNIT_MODE_FREEDOM) ? UNIT_MODE_FREEDOM : UNIT_MODE_MKS;
        }
        if (nvs_get_u16(nvs, KEY_SAVER_S, &val_u16) == ESP_OK && val_u16 <= 3600) {
            s_settings.screensaver_s = val_u16;
        }
        if (nvs_get_u8(nvs, KEY_BRIGHT, &val_u8) == ESP_OK &&
            val_u8 >= PIGALARM_BRIGHTNESS_MIN_PCT && val_u8 <= PIGALARM_BRIGHTNESS_MAX_PCT) {
            s_settings.brightness_pct = val_u8;
        }
        if (nvs_get_u16(nvs, KEY_REALERT, &val_u16) == ESP_OK &&
            val_u16 >= PIGALARM_REALERT_MIN_S && val_u16 <= PIGALARM_REALERT_MAX_S) {
            s_settings.realert_s = val_u16;
        }
        if (nvs_get_u8(nvs, KEY_BATT_LOW, &val_u8) == ESP_OK && val_u8 <= PIGALARM_BATT_LOW_MAX_PCT) {
            s_settings.batt_low_pct = val_u8;
        }
        if (nvs_get_u16(nvs, KEY_BATT_LOW_CV, &val_u16) == ESP_OK &&
            (val_u16 == 0 || (val_u16 >= PIGALARM_BATT_LOW_MIN_CV && val_u16 <= PIGALARM_BATT_LOW_MAX_CV))) {
            s_settings.batt_low_cv = val_u16;
        }
        if (nvs_get_u8(nvs, KEY_NTFY_ON, &val_u8) == ESP_OK) {
            s_ntfy.enabled = val_u8 != 0;
        }
        {
            /* each read into a buffer of the field's own size: a longer stored value is refused */
            char url[NTFY_URL_MAX];
            char topic[NTFY_TOPIC_MAX];
            char token[NTFY_TOKEN_MAX];
            size_t len = sizeof(url);
            if (nvs_get_str(nvs, KEY_NTFY_URL, url, &len) == ESP_OK && ntfy_url_valid(url)) {
                memcpy(s_ntfy.url, url, sizeof(url));
            }
            len = sizeof(topic);
            if (nvs_get_str(nvs, KEY_NTFY_TOPIC, topic, &len) == ESP_OK && ntfy_topic_valid(topic)) {
                memcpy(s_ntfy.topic, topic, sizeof(topic));
            }
            len = sizeof(token);
            if (nvs_get_str(nvs, KEY_NTFY_TOKEN, token, &len) == ESP_OK) {
                memcpy(s_ntfy.token, token, sizeof(token));
            }
        }
        uint8_t blob[7];
        size_t blob_len = sizeof blob;
        if (nvs_get_blob(nvs, KEY_BMS_ADDR, blob, &blob_len) == ESP_OK && blob_len == sizeof blob && blob[0] <= 1) {
            s_settings.bms_picked = true;
            s_settings.bms_addr_type = blob[0];
            memcpy(s_settings.bms_addr, blob + 1, 6);
            size_t label_len = sizeof s_settings.bms_label;
            if (nvs_get_str(nvs, KEY_BMS_LABEL, s_settings.bms_label, &label_len) != ESP_OK) {
                s_settings.bms_label[0] = '\0';
            }
        }
        uint32_t val_u32 = 0;
        if (nvs_get_u32(nvs, KEY_BOOTS, &val_u32) == ESP_OK) {
            s_settings.boot_count = val_u32;
        }
        nvs_close(nvs);
    }

    /* Count this boot, so a reboot shows in the log whether NVS kept what was written */
    s_settings.boot_count++;
    esp_err_t boot_err = ESP_FAIL;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs) == ESP_OK) {
        boot_err = nvs_set_u32(nvs, KEY_BOOTS, s_settings.boot_count);
        if (boot_err == ESP_OK) {
            boot_err = nvs_commit(nvs);
        }
        nvs_close(nvs);
    }

    /* No topic yet (first boot, and none set at build time): make one up, hard to guess, so only
     * the phones that scan it from the ntfy screen get the alerts. The repository is public, so
     * the real topic is never in it. */
    ntfy_url_normalize(s_ntfy.url);
    if (!ntfy_url_valid(s_ntfy.url)) {
        snprintf(s_ntfy.url, sizeof(s_ntfy.url), "https://ntfy.sh");
    }
    if (!ntfy_topic_valid(s_ntfy.topic)) {
        app_config_new_ntfy_topic(NULL, 0);
    }
    char masked[40];
    ntfy_topic_masked(masked, sizeof(masked), s_ntfy.topic);
    ESP_LOGI(TAG, "Phone alerts (ntfy): %s, %s topic %s, token %s", s_ntfy.enabled ? "on" : "off", s_ntfy.url,
             masked, s_ntfy.token[0] ? "set" : "none");

    ESP_LOGI(TAG, "Loaded settings: boot=%lu (%s), threshold=%.1f C, hysteresis=%.1f C, realert=%lu s, "
             "unit=%s, screen saver=%u s, brightness=%u%%, battery alarm=%u%% / %u.%02u V",
             (unsigned long)s_settings.boot_count,
             esp_err_to_name(boot_err),
             decic_to_c(s_settings.threshold_decic),
             decic_to_c(s_settings.hysteresis_decic),
             (unsigned long)s_settings.realert_s,
             s_settings.unit_mode == UNIT_MODE_FREEDOM ? "F" : "C",
             (unsigned)s_settings.screensaver_s,
             (unsigned)s_settings.brightness_pct,
             (unsigned)s_settings.batt_low_pct,
             (unsigned)s_settings.batt_low_cv / 100u, (unsigned)s_settings.batt_low_cv % 100u);
    if (s_settings.bms_picked) {
        /* (the label, not the address: bench logs end up in public places) */
        ESP_LOGI(TAG, "Repeater battery picked on the screen: %s", s_settings.bms_label);
    }
    return ESP_OK;
}

void app_config_get(pigalarm_settings_t *out)
{
    if (!out) {
        return;
    }
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    *out = s_settings;
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

esp_err_t app_config_set_threshold_decic(int32_t threshold_decic)
{
    if (threshold_decic < -400) {
        threshold_decic = -400;
    } else if (threshold_decic > 600) {
        threshold_decic = 600;
    }

    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    s_settings.threshold_decic = threshold_decic;
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }

    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_i32(nvs, KEY_THRESH_DECIC, threshold_decic);
        if (err == ESP_OK) {
            err = nvs_commit(nvs);
        }
        nvs_close(nvs);
    }
    ESP_LOGI(TAG, "Saved threshold: %.1f C (err=%s)", decic_to_c(threshold_decic), esp_err_to_name(err));
    return err;
}

esp_err_t app_config_set_unit_mode(pigalarm_unit_mode_t mode)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    s_settings.unit_mode = mode;
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }

    esp_err_t err = save_u8(KEY_UNIT_MODE, (uint8_t)mode);
    ESP_LOGI(TAG, "Saved unit mode: %s (err=%s)",
             mode == UNIT_MODE_FREEDOM ? "FREEDOM (F)" : "MKS (C)",
             esp_err_to_name(err));
    return err;
}

esp_err_t app_config_set_screensaver_s(uint16_t seconds)
{
    if (seconds > 3600) {
        seconds = 3600;
    }
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    s_settings.screensaver_s = seconds;
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }

    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_u16(nvs, KEY_SAVER_S, seconds);
        if (err == ESP_OK) {
            err = nvs_commit(nvs);
        }
        nvs_close(nvs);
    }
    ESP_LOGI(TAG, "Saved screen saver: %u s (err=%s)", (unsigned)seconds, esp_err_to_name(err));
    return err;
}

esp_err_t app_config_set_brightness_pct(uint8_t percent)
{
    if (percent < PIGALARM_BRIGHTNESS_MIN_PCT) {
        percent = PIGALARM_BRIGHTNESS_MIN_PCT;
    } else if (percent > PIGALARM_BRIGHTNESS_MAX_PCT) {
        percent = PIGALARM_BRIGHTNESS_MAX_PCT;
    }
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    s_settings.brightness_pct = percent;
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }

    esp_err_t err = save_u8(KEY_BRIGHT, percent);
    ESP_LOGI(TAG, "Saved brightness: %u%% (err=%s)", (unsigned)percent, esp_err_to_name(err));
    return err;
}

esp_err_t app_config_set_realert_s(uint32_t seconds)
{
    if (seconds < PIGALARM_REALERT_MIN_S) {
        seconds = PIGALARM_REALERT_MIN_S;
    } else if (seconds > PIGALARM_REALERT_MAX_S) {
        seconds = PIGALARM_REALERT_MAX_S;
    }
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    s_settings.realert_s = seconds;
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }

    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_u16(nvs, KEY_REALERT, (uint16_t)seconds);
        if (err == ESP_OK) {
            err = nvs_commit(nvs);
        }
        nvs_close(nvs);
    }
    ESP_LOGI(TAG, "Saved repeat interval: %lu s (err=%s)", (unsigned long)seconds, esp_err_to_name(err));
    return err;
}

esp_err_t app_config_set_batt_low_pct(uint8_t percent)
{
    if (percent > PIGALARM_BATT_LOW_MAX_PCT) {
        percent = PIGALARM_BATT_LOW_MAX_PCT;
    }
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    s_settings.batt_low_pct = percent;
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }

    esp_err_t err = save_u8(KEY_BATT_LOW, percent);
    ESP_LOGI(TAG, "Saved battery alarm: %u%% (err=%s)", (unsigned)percent, esp_err_to_name(err));
    return err;
}

esp_err_t app_config_set_batt_low_cv(uint16_t cv)
{
    if (cv != 0 && cv < PIGALARM_BATT_LOW_MIN_CV) {
        cv = PIGALARM_BATT_LOW_MIN_CV;
    } else if (cv > PIGALARM_BATT_LOW_MAX_CV) {
        cv = PIGALARM_BATT_LOW_MAX_CV;
    }
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    s_settings.batt_low_cv = cv;
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }

    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_u16(nvs, KEY_BATT_LOW_CV, cv);
        if (err == ESP_OK) {
            err = nvs_commit(nvs);
        }
        nvs_close(nvs);
    }
    ESP_LOGI(TAG, "Saved battery voltage alarm: %u.%02u V (err=%s)", cv / 100u, cv % 100u, esp_err_to_name(err));
    return err;
}

void app_config_get_ntfy(pigalarm_ntfy_settings_t *out)
{
    if (!out) {
        return;
    }
    lock();
    *out = s_ntfy;
    unlock();
}

esp_err_t app_config_set_ntfy_enabled(bool enabled)
{
    lock();
    s_ntfy.enabled = enabled;
    unlock();
    esp_err_t err = save_u8(KEY_NTFY_ON, enabled ? 1 : 0);
    ESP_LOGI(TAG, "Saved phone alerts: %s (err=%s)", enabled ? "on" : "off", esp_err_to_name(err));
    return err;
}

esp_err_t app_config_set_ntfy_url(const char *url)
{
    char u[NTFY_URL_MAX];
    if (!url || strlen(url) >= sizeof(u)) {
        return ESP_ERR_INVALID_ARG;
    }
    snprintf(u, sizeof(u), "%s", url);
    ntfy_url_normalize(u);
    if (!ntfy_url_valid(u)) {
        return ESP_ERR_INVALID_ARG;
    }
    lock();
    snprintf(s_ntfy.url, sizeof(s_ntfy.url), "%s", u);
    unlock();
    esp_err_t err = save_str(KEY_NTFY_URL, u);
    ESP_LOGI(TAG, "Saved ntfy server: %s (err=%s)", u, esp_err_to_name(err));
    return err;
}

esp_err_t app_config_set_ntfy_topic(const char *topic)
{
    if (!ntfy_topic_valid(topic)) {
        return ESP_ERR_INVALID_ARG;
    }
    lock();
    snprintf(s_ntfy.topic, sizeof(s_ntfy.topic), "%s", topic);
    unlock();
    esp_err_t err = save_str(KEY_NTFY_TOPIC, topic);
    char masked[40];
    ntfy_topic_masked(masked, sizeof(masked), topic);
    ESP_LOGI(TAG, "Saved ntfy topic: %s (err=%s)", masked, esp_err_to_name(err));
    return err;
}

esp_err_t app_config_set_ntfy_token(const char *token)
{
    if (!token || strlen(token) >= NTFY_TOKEN_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    for (const char *p = token; *p; p++) {
        if (*p <= ' ' || *p >= 0x7F || *p == '"' || *p == '\\') {
            return ESP_ERR_INVALID_ARG;
        }
    }
    lock();
    snprintf(s_ntfy.token, sizeof(s_ntfy.token), "%s", token);
    unlock();
    esp_err_t err = save_str(KEY_NTFY_TOKEN, token);
    ESP_LOGI(TAG, "Saved ntfy token: %s (err=%s)", token[0] ? "set" : "cleared", esp_err_to_name(err));
    return err;
}

esp_err_t app_config_new_ntfy_topic(char *out, size_t size)
{
    uint8_t rnd[16];
    char topic[NTFY_TOPIC_MAX];
    esp_fill_random(rnd, sizeof(rnd));
    ntfy_topic_make(topic, sizeof(topic), rnd, sizeof(rnd));
    esp_err_t err = app_config_set_ntfy_topic(topic);
    if (out && size) {
        snprintf(out, size, "%s", topic);
    }
    return err;
}

esp_err_t app_config_set_bms(const uint8_t addr[6], uint8_t addr_type, const char *label)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    s_settings.bms_picked = addr != NULL;
    if (addr) {
        memcpy(s_settings.bms_addr, addr, 6);
        s_settings.bms_addr_type = addr_type ? 1 : 0;
        snprintf(s_settings.bms_label, sizeof s_settings.bms_label, "%s", label ? label : "");
    } else {
        memset(s_settings.bms_addr, 0, sizeof s_settings.bms_addr);
        s_settings.bms_addr_type = 0;
        s_settings.bms_label[0] = '\0';
    }
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }

    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        if (addr) {
            uint8_t blob[7] = {addr_type ? 1 : 0};
            memcpy(blob + 1, addr, 6);
            err = nvs_set_blob(nvs, KEY_BMS_ADDR, blob, sizeof blob);
            if (err == ESP_OK) {
                err = nvs_set_str(nvs, KEY_BMS_LABEL, label ? label : "");
            }
        } else {
            err = nvs_erase_key(nvs, KEY_BMS_ADDR);
            if (err == ESP_ERR_NVS_NOT_FOUND) {
                err = ESP_OK;
            }
            nvs_erase_key(nvs, KEY_BMS_LABEL);
        }
        if (err == ESP_OK) {
            err = nvs_commit(nvs);
        }
        nvs_close(nvs);
    }
    ESP_LOGI(TAG, "Saved repeater battery: %s (err=%s)", addr ? (label ? label : "?") : "the build's own",
             esp_err_to_name(err));
    return err;
}
