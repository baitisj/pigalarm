#include "app_config.h"

#include "esp_log.h"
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

static SemaphoreHandle_t s_lock = NULL;
static pigalarm_settings_t s_settings = {
    .threshold_decic = CONFIG_PIGALARM_DEFAULT_THRESHOLD_DECIC,
    .hysteresis_decic = CONFIG_PIGALARM_HYSTERESIS_DECIC,
    .realert_min = CONFIG_PIGALARM_REALERT_INTERVAL_MIN,
    .unit_mode = UNIT_MODE_MKS,
    .screensaver_s = CONFIG_PIGALARM_SCREENSAVER_SEC,
};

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
        nvs_close(nvs);
    }

    ESP_LOGI(TAG, "Loaded settings: threshold=%.1f C, hysteresis=%.1f C, realert=%lu min, unit=%s, screen saver=%u s",
             decic_to_c(s_settings.threshold_decic),
             decic_to_c(s_settings.hysteresis_decic),
             (unsigned long)s_settings.realert_min,
             s_settings.unit_mode == UNIT_MODE_FREEDOM ? "F" : "C",
             (unsigned)s_settings.screensaver_s);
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

    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_u8(nvs, KEY_UNIT_MODE, (uint8_t)mode);
        if (err == ESP_OK) {
            err = nvs_commit(nvs);
        }
        nvs_close(nvs);
    }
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
