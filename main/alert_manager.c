#include "alert_manager.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "app_config.h"
#include "batt_alarm.h"
#include "ble_nus_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "ntfy_client.h"
#include "sdkconfig.h"

static const char *TAG = "alert_mgr";

typedef enum {
    DISPATCH_LOW_TEMP,
    DISPATCH_SENSOR_FAULT,
    DISPATCH_CLEAR,
    DISPATCH_TEST,
    DISPATCH_HEARTBEAT,
    DISPATCH_BATT_LOW,
    DISPATCH_BATT_OK,
} dispatch_kind_t;

typedef struct {
    dispatch_kind_t kind;
    float temp_c;           /* NAN when there is no reading: sent as TEMP=NA */
    float threshold_c;
    bool is_realert;
    bool ble_only;          /* the link came back: resend over BLE, no new ntfy push */
    uint8_t batt_soc;       /* BATT: state of charge, %, pack voltage, limits, which one tripped */
    uint16_t batt_cv;
    batt_limits_t batt_lim;
    bool batt_by_volts;
} dispatch_job_t;

static SemaphoreHandle_t s_lock = NULL;
static QueueHandle_t s_dispatch_q = NULL;
static esp_timer_handle_t s_hb_timer = NULL;

/* "HB TEMP=18.20 U=F" every minute while the NUS link is up, so the Mini can tell the P4 is
 * still there (no line for 2 minutes and it raises BT LINK LOST on the K6). Not sent on air. */
#define HEARTBEAT_PERIOD_US (60LL * 1000000LL)

static alert_snapshot_t s_snap = {
    .state = ALERT_STATE_NORMAL,
    .silenced = false,
    .last_event_msg = "System monitoring",
    .batt_soc = -1,
};
static int64_t s_batt_alert_us = 0;
static uint16_t s_batt_cv = 0;
static bool s_batt_by_volts = false;    /* the voltage (not the charge) tripped the alarm */

static float s_trend_buf[PIGALARM_TREND_CAPACITY];
static size_t s_trend_head = 0;
static size_t s_trend_count = 0;

static void trend_push_locked(float temp_c)
{
    s_trend_buf[s_trend_head] = temp_c;
    s_trend_head = (s_trend_head + 1) % PIGALARM_TREND_CAPACITY;
    if (s_trend_count < PIGALARM_TREND_CAPACITY) {
        s_trend_count++;
    }
}

static void enqueue_job(const dispatch_job_t *job, TickType_t wait)
{
    if (!s_dispatch_q) {
        return;
    }
    if (xQueueSend(s_dispatch_q, job, wait) != pdTRUE) {
        ESP_LOGW(TAG, "Alert dispatch queue full; dropping event %d", (int)job->kind);
    }
}

static void enqueue_dispatch(dispatch_kind_t kind, float temp_c, float threshold_c, bool is_realert)
{
    if (!s_dispatch_q) {
        return;
    }
    dispatch_job_t job = {
        .kind = kind,
        .temp_c = temp_c,
        .threshold_c = threshold_c,
        .is_realert = is_realert,
    };
    if (xQueueSend(s_dispatch_q, &job, pdMS_TO_TICKS(100)) != pdTRUE) {
        ESP_LOGW(TAG, "Alert dispatch queue full; dropping event %d", (int)kind);
    }
}

static void fmt_temp(char *out, size_t size, float temp_c)
{
    if (isnan(temp_c)) {
        snprintf(out, size, "NA");
    } else {
        snprintf(out, size, "%.2f", temp_c);
    }
}

static void alert_dispatch_task(void *arg)
{
    (void)arg;
    dispatch_job_t job;

    while (xQueueReceive(s_dispatch_q, &job, portMAX_DELAY) == pdTRUE) {
        pigalarm_settings_t cfg;
        app_config_get(&cfg);
        const char *unit = (cfg.unit_mode == UNIT_MODE_FREEDOM) ? "F" : "C";
        char t[16];
        fmt_temp(t, sizeof(t), job.temp_c);

        if (job.kind == DISPATCH_HEARTBEAT) {
            char hb[48], b[12] = "";
            ble_bms_status_t bs;
            ble_bms_get_status(&bs);
            if (bs.enabled && bs.valid) {
                snprintf(b, sizeof(b), " B=%u", (unsigned)bs.basic.soc_pct);
            } else if (bs.enabled) {
                snprintf(b, sizeof(b), " B=NA");
            }
            snprintf(hb, sizeof(hb), "HB TEMP=%s U=%s R=%lu%s\n", t, unit, (unsigned long)cfg.realert_s, b);
            if (ble_nus_client_send(hb) == ESP_OK) {
                ESP_LOGI(TAG, "Heartbeat -> BLE: %.*s", (int)strlen(hb) - 1, hb);
            }
            continue;       /* no link: nothing to do, the next one follows in a minute */
        }

        char ble_cmd[96] = {0};
        char ntfy_title[80] = {0};
        char ntfy_body[192] = {0};
        const char *ntfy_tags = "pig";
        int ntfy_priority = 4;
        ntfy_key_t ntfy_key = NTFY_KEY_NONE;

        switch (job.kind) {
        case DISPATCH_LOW_TEMP:
            snprintf(ble_cmd, sizeof(ble_cmd), "ALERT TEMP=%s THRESH=%.2f U=%s\n",
                     t, job.threshold_c, unit);
            snprintf(ntfy_title, sizeof(ntfy_title), "%sPigAlarm: LOW TEMPERATURE",
                     job.is_realert ? "[RE-ALERT] " : "");
            snprintf(ntfy_body, sizeof(ntfy_body),
                     "Temperature %.1f C (%.1f F) is below threshold %.1f C (%.1f F).",
                     job.temp_c, c_to_f(job.temp_c),
                     job.threshold_c, c_to_f(job.threshold_c));
            ntfy_tags = "pig,rotating_light,snowflake";
            ntfy_key = NTFY_KEY_TEMP;
            ntfy_priority = 5; /* urgent */
            break;

        case DISPATCH_SENSOR_FAULT:
            snprintf(ble_cmd, sizeof(ble_cmd), "FAULT BME280_LOST\n");
            snprintf(ntfy_title, sizeof(ntfy_title), "%sPigAlarm: BME280 SENSOR LOST",
                     job.is_realert ? "[RE-ALERT] " : "");
            snprintf(ntfy_body, sizeof(ntfy_body),
                     "BME280 temperature sensor is not responding on I2C bus. Check wiring immediately.");
            ntfy_tags = "pig,warning,electric_plug";
            ntfy_key = NTFY_KEY_FAULT;
            ntfy_priority = 5; /* urgent */
            break;

        case DISPATCH_CLEAR:
            snprintf(ble_cmd, sizeof(ble_cmd), "CLEAR TEMP=%s U=%s\n", t, unit);
            snprintf(ntfy_title, sizeof(ntfy_title), "PigAlarm: Condition Cleared");
            snprintf(ntfy_body, sizeof(ntfy_body),
                     "Sensor healthy and temperature recovered to %.1f C (%.1f F).",
                     job.temp_c, c_to_f(job.temp_c));
            ntfy_tags = "pig,white_check_mark";
            ntfy_key = NTFY_KEY_TEMP;
            ntfy_priority = 3; /* default */
            break;

        case DISPATCH_TEST:
            snprintf(ble_cmd, sizeof(ble_cmd), "TEST TEMP=%s U=%s\n", t, unit);
            snprintf(ntfy_title, sizeof(ntfy_title), "PigAlarm: Test Alert");
            snprintf(ntfy_body, sizeof(ntfy_body),
                     "Manual test triggered from touchscreen. Current temp: %.1f C (%.1f F), threshold: %.1f C (%.1f F).",
                     job.temp_c, c_to_f(job.temp_c),
                     job.threshold_c, c_to_f(job.threshold_c));
            ntfy_tags = "pig,radio,bell";
            ntfy_key = NTFY_KEY_TEST;
            ntfy_priority = 4; /* high */
            break;

        case DISPATCH_BATT_LOW:
            batt_alarm_line(ble_cmd, sizeof(ble_cmd), true, job.batt_soc, job.batt_cv, &job.batt_lim,
                            job.batt_by_volts);
            snprintf(ntfy_title, sizeof(ntfy_title), "%sPigAlarm: REPEATER BATTERY LOW",
                     job.is_realert ? "[RE-ALERT] " : "");
            snprintf(ntfy_body, sizeof(ntfy_body),
                     "Repeater battery at %u.%02u V, %u%% by its BMS; the alarm is set at %u.%02u V / %u%%.",
                     job.batt_cv / 100u, job.batt_cv % 100u, job.batt_soc, job.batt_lim.min_cv / 100u,
                     job.batt_lim.min_cv % 100u, job.batt_lim.min_pct);
            ntfy_tags = "pig,battery,warning";
            ntfy_key = NTFY_KEY_BATT;
            ntfy_priority = 4; /* high */
            break;

        case DISPATCH_BATT_OK:
            batt_alarm_line(ble_cmd, sizeof(ble_cmd), false, job.batt_soc, job.batt_cv, &job.batt_lim,
                            job.batt_by_volts);
            snprintf(ntfy_title, sizeof(ntfy_title), "PigAlarm: Repeater battery OK");
            snprintf(ntfy_body, sizeof(ntfy_body), "Repeater battery back to %u%% (%u.%02u V).",
                     job.batt_soc, job.batt_cv / 100u, job.batt_cv % 100u);
            ntfy_tags = "pig,battery,white_check_mark";
            ntfy_key = NTFY_KEY_BATT;
            ntfy_priority = 3;
            break;

        case DISPATCH_HEARTBEAT:
            break;          /* sent above */
        }

        ESP_LOGI(TAG, "Dispatching -> BLE: %s", ble_cmd);
        esp_err_t ble_err = ble_nus_client_send(ble_cmd);
        if (ble_err != ESP_OK) {
            ESP_LOGW(TAG, "BLE NUS send failed (%s)", esp_err_to_name(ble_err));
        }

        if (job.ble_only) {
            continue;
        }
        /* queued: goes out as soon as Wi-Fi is up (ntfy_client.c), held while it is down */
        esp_err_t ntfy_err = ntfy_client_publish(ntfy_key, job.is_realert, ntfy_priority, ntfy_tags, ntfy_title,
                                                 ntfy_body);
        if (ntfy_err != ESP_OK && ntfy_err != ESP_ERR_INVALID_STATE) {
            ESP_LOGW(TAG, "ntfy queue failed (%s)", esp_err_to_name(ntfy_err));
        }
    }
}

static void heartbeat_send(void)
{
    if (!s_lock || !s_dispatch_q) {
        return;
    }
    dispatch_job_t job = {
        .kind = DISPATCH_HEARTBEAT,
        .temp_c = NAN,
        .ble_only = true,
    };
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_snap.last_reading.valid) {
        job.temp_c = s_snap.last_reading.temperature_c;
    }
    xSemaphoreGive(s_lock);
    enqueue_job(&job, 0);
}

static void heartbeat_cb(void *arg)
{
    (void)arg;
    if (ble_nus_client_is_ready()) {
        heartbeat_send();
    }
}

void alert_manager_init(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    if (!s_dispatch_q) {
        s_dispatch_q = xQueueCreate(8, sizeof(dispatch_job_t));
        xTaskCreate(alert_dispatch_task, "alert_dispatch", 6144, NULL, 5, NULL);
    }
    if (!s_hb_timer) {
        const esp_timer_create_args_t args = {
            .callback = heartbeat_cb,
            .name = "nus_hb",
        };
        if (esp_timer_create(&args, &s_hb_timer) == ESP_OK) {
            esp_timer_start_periodic(s_hb_timer, HEARTBEAT_PERIOD_US);
        }
    }
}

void alert_manager_process_reading(const bme280_reading_t *reading)
{
    if (!reading) {
        return;
    }

    pigalarm_settings_t cfg;
    app_config_get(&cfg);
    const float thresh_c = decic_to_c(cfg.threshold_decic);
    const float clear_c = decic_to_c(cfg.threshold_decic + cfg.hysteresis_decic);
    const int64_t realert_us = (int64_t)cfg.realert_s * 1000000LL;
    const int64_t now_us = esp_timer_get_time();

    xSemaphoreTake(s_lock, portMAX_DELAY);

    s_snap.last_reading = *reading;
    if (reading->valid) {
        trend_push_locked(reading->temperature_c);
    }

    alert_state_t prev = s_snap.state;
    alert_state_t next = prev;

    if (!reading->valid) {
        if (reading->consecutive_errors >= CONFIG_PIGALARM_BME280_FAULT_THRESHOLD) {
            next = ALERT_STATE_SENSOR_FAULT;
        }
    } else {
        if (reading->temperature_c <= thresh_c) {
            next = ALERT_STATE_LOW_TEMP;
        } else if (prev == ALERT_STATE_LOW_TEMP) {
            if (reading->temperature_c >= clear_c) {
                next = ALERT_STATE_NORMAL;
            }
        } else {
            next = ALERT_STATE_NORMAL;
        }
    }

    if (next != prev) {
        s_snap.state = next;
        s_snap.silenced = false;

        if (next == ALERT_STATE_LOW_TEMP) {
            s_snap.last_alert_us = now_us;
            s_snap.alert_count++;
            snprintf(s_snap.last_event_msg, sizeof(s_snap.last_event_msg),
                     "LOW TEMP ALARM (%.1f C)", reading->temperature_c);
            enqueue_dispatch(DISPATCH_LOW_TEMP, reading->temperature_c, thresh_c, false);
        } else if (next == ALERT_STATE_SENSOR_FAULT) {
            s_snap.last_alert_us = now_us;
            s_snap.alert_count++;
            snprintf(s_snap.last_event_msg, sizeof(s_snap.last_event_msg),
                     "BME280 SENSOR DISCONNECTED");
            enqueue_dispatch(DISPATCH_SENSOR_FAULT, 0.0f, thresh_c, false);
        } else {
            snprintf(s_snap.last_event_msg, sizeof(s_snap.last_event_msg),
                     "Cleared (%.1f C)", reading->temperature_c);
            enqueue_dispatch(DISPATCH_CLEAR, reading->temperature_c, thresh_c, false);
        }
    } else if (next != ALERT_STATE_NORMAL && !s_snap.silenced) {
        /* Periodic re-alert while condition persists */
        if ((now_us - s_snap.last_alert_us) >= realert_us) {
            s_snap.last_alert_us = now_us;
            s_snap.alert_count++;
            if (next == ALERT_STATE_LOW_TEMP) {
                snprintf(s_snap.last_event_msg, sizeof(s_snap.last_event_msg),
                         "Re-alert: LOW TEMP (%.1f C)", reading->temperature_c);
                enqueue_dispatch(DISPATCH_LOW_TEMP, reading->temperature_c, thresh_c, true);
            } else if (next == ALERT_STATE_SENSOR_FAULT) {
                snprintf(s_snap.last_event_msg, sizeof(s_snap.last_event_msg),
                         "Re-alert: BME280 LOST");
                enqueue_dispatch(DISPATCH_SENSOR_FAULT, 0.0f, thresh_c, true);
            }
        }
    }

    xSemaphoreGive(s_lock);
}

static batt_limits_t batt_limits(const pigalarm_settings_t *cfg)
{
    batt_limits_t lim = {
        .min_pct = cfg->batt_low_pct,
        .min_cv = cfg->batt_low_cv,
        .hyst_pct = CONFIG_PIGALARM_BATT_HYST_PCT,
        .hyst_cv = CONFIG_PIGALARM_BATT_HYST_CV,
    };
    return lim;
}

static void batt_job_locked(dispatch_job_t *job, dispatch_kind_t kind, const pigalarm_settings_t *cfg, bool realert)
{
    memset(job, 0, sizeof *job);
    job->kind = kind;
    job->temp_c = NAN;
    job->batt_soc = s_snap.batt_soc < 0 ? 0 : (uint8_t)s_snap.batt_soc;
    job->batt_cv = s_batt_cv;
    job->batt_lim = batt_limits(cfg);
    job->batt_by_volts = s_batt_by_volts;
    job->is_realert = realert;
}

void alert_manager_process_battery(const ble_bms_status_t *status)
{
    if (!status || !s_lock) {
        return;
    }
    pigalarm_settings_t cfg;
    app_config_get(&cfg);
    const int64_t now_us = esp_timer_get_time();
    const batt_limits_t lim = batt_limits(&cfg);
    dispatch_job_t job;
    bool send = false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (!status->valid) {
        s_snap.batt_soc = -1;               /* the alarm stays as it was until a fresh read */
        xSemaphoreGive(s_lock);
        return;
    }
    const int soc = status->basic.soc_pct;
    s_snap.batt_soc = (int16_t)soc;
    s_batt_cv = status->basic.voltage_cv;
    s_snap.batt_cv = s_batt_cv;
    const unsigned cv = s_batt_cv;
    bool by_volts = false;
    batt_change_t ch = batt_alarm_eval(s_snap.batt_low, (uint8_t)soc, (uint16_t)cv, &lim, &by_volts);
    if (ch == BATT_GO_LOW) {
        s_snap.batt_low = true;
        s_batt_by_volts = by_volts;
        s_snap.silenced = false;
        s_snap.alert_count++;
        s_batt_alert_us = now_us;
        snprintf(s_snap.last_event_msg, sizeof(s_snap.last_event_msg), "REPEATER BATTERY LOW (%u.%02u V, %d%%)",
                 cv / 100u, cv % 100u, soc);
        batt_job_locked(&job, DISPATCH_BATT_LOW, &cfg, false);
        send = true;
    } else if (ch == BATT_GO_OK) {
        s_snap.batt_low = false;
        snprintf(s_snap.last_event_msg, sizeof(s_snap.last_event_msg), "Repeater battery OK (%u.%02u V, %d%%)",
                 cv / 100u, cv % 100u, soc);
        batt_job_locked(&job, DISPATCH_BATT_OK, &cfg, false);
        s_batt_by_volts = false;
        send = true;
    } else if (s_snap.batt_low && !s_snap.silenced &&
               now_us - s_batt_alert_us >= (int64_t)cfg.realert_s * 1000000LL) {
        s_batt_by_volts = by_volts || (s_batt_by_volts && lim.min_cv > 0);
        s_batt_alert_us = now_us;
        s_snap.alert_count++;
        snprintf(s_snap.last_event_msg, sizeof(s_snap.last_event_msg), "Re-alert: BATTERY LOW (%u.%02u V, %d%%)",
                 cv / 100u, cv % 100u, soc);
        batt_job_locked(&job, DISPATCH_BATT_LOW, &cfg, true);
        send = true;
    }
    xSemaphoreGive(s_lock);
    if (send) {
        enqueue_job(&job, 0);               /* (the NimBLE host task: never wait on the queue) */
    }
}

void alert_manager_on_link_ready(void)
{
    if (!s_lock) {
        return;
    }
    heartbeat_send();       /* the Mini's watchdog starts from this one */
    pigalarm_settings_t cfg;
    app_config_get(&cfg);
    dispatch_job_t job = {
        .threshold_c = decic_to_c(cfg.threshold_decic),
        .is_realert = true,
        .ble_only = true,
    };
    bool send = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (!s_snap.silenced) {
        if (s_snap.state == ALERT_STATE_LOW_TEMP) {
            job.kind = DISPATCH_LOW_TEMP;
            job.temp_c = s_snap.last_reading.temperature_c;
            send = true;
        } else if (s_snap.state == ALERT_STATE_SENSOR_FAULT) {
            job.kind = DISPATCH_SENSOR_FAULT;
            send = true;
        }
    }
    dispatch_job_t bjob;
    bool bsend = false;
    if (s_snap.batt_low && !s_snap.silenced) {
        batt_job_locked(&bjob, DISPATCH_BATT_LOW, &cfg, true);
        bjob.ble_only = true;
        bsend = true;
    }
    xSemaphoreGive(s_lock);
    if (send) {
        ESP_LOGI(TAG, "NUS link up with an alarm active: sending it again over BLE");
        enqueue_job(&job, 0);
    }
    if (bsend) {
        ESP_LOGI(TAG, "NUS link up with the battery low: sending BATT LOW again over BLE");
        enqueue_job(&bjob, 0);
    }
}

void alert_manager_send_state(void)
{
    if (!s_lock) {
        return;
    }
    pigalarm_settings_t cfg;
    app_config_get(&cfg);
    dispatch_job_t job = {
        .threshold_c = decic_to_c(cfg.threshold_decic),
        .is_realert = true,
        .ble_only = true,
    };
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_snap.state == ALERT_STATE_LOW_TEMP) {
        job.kind = DISPATCH_LOW_TEMP;
        job.temp_c = s_snap.last_reading.temperature_c;
    } else if (s_snap.state == ALERT_STATE_SENSOR_FAULT) {
        job.kind = DISPATCH_SENSOR_FAULT;
    } else {
        job.kind = DISPATCH_CLEAR;
        job.temp_c = s_snap.last_reading.valid ? s_snap.last_reading.temperature_c : NAN;
    }
    dispatch_job_t bjob;
    bool bsend = s_snap.batt_low;
    if (bsend) {
        batt_job_locked(&bjob, DISPATCH_BATT_LOW, &cfg, true);
        bjob.ble_only = true;
    }
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "Bench: sending the current state over BLE");
    enqueue_job(&job, 0);
    if (bsend) {
        enqueue_job(&bjob, 0);
    }
}

void alert_manager_trigger_test(void)
{
    pigalarm_settings_t cfg;
    app_config_get(&cfg);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    float temp_c = s_snap.last_reading.valid ? s_snap.last_reading.temperature_c : NAN;
    snprintf(s_snap.last_event_msg, sizeof(s_snap.last_event_msg), "Test alert sent");
    xSemaphoreGive(s_lock);

    enqueue_dispatch(DISPATCH_TEST, temp_c, decic_to_c(cfg.threshold_decic), false);
}

void alert_manager_toggle_silence(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_snap.state != ALERT_STATE_NORMAL || s_snap.batt_low) {
        s_snap.silenced = !s_snap.silenced;
        snprintf(s_snap.last_event_msg, sizeof(s_snap.last_event_msg),
                 s_snap.silenced ? "Alarm silenced (re-alerts paused)" : "Alarm un-silenced");
    }
    xSemaphoreGive(s_lock);
}

void alert_manager_get_snapshot(alert_snapshot_t *out)
{
    if (!out) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_snap;
    xSemaphoreGive(s_lock);
}

size_t alert_manager_get_trend(float *out_buf, size_t max_len)
{
    if (!out_buf || max_len == 0) {
        return 0;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t count = s_trend_count < max_len ? s_trend_count : max_len;
    size_t start = (s_trend_head + PIGALARM_TREND_CAPACITY - count) % PIGALARM_TREND_CAPACITY;
    for (size_t i = 0; i < count; i++) {
        out_buf[i] = s_trend_buf[(start + i) % PIGALARM_TREND_CAPACITY];
    }
    xSemaphoreGive(s_lock);
    return count;
}
