#include "ntfy_client.h"

#include <stdio.h>
#include <string.h>
#include "app_config.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "wifi_manager.h"

static const char *TAG = "ntfy";

#define POLL_MS 1000            /* how often the task looks for work when nothing wakes it */
#define JSON_MAX 1024

static SemaphoreHandle_t s_lock;
static SemaphoreHandle_t s_wake;
static ntfy_queue_t s_q;
static bool s_in_flight;            /* the head is being sent: not to be replaced or dropped */
static unsigned s_attempts;         /* tries of the head so far */
static int64_t s_next_try_ms;
static int64_t s_last_ok_ms = -1;
static int64_t s_last_sent_ms[NTFY_KEY_COUNT];     /* per key, for the re-alert floor; 0 = never */
static uint32_t s_sent, s_failed, s_refused;
static int s_last_http;
static char s_last_error[48];

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

/* POST one message. Returns the HTTP status, 0 when there was no answer. */
static int post(const pigalarm_ntfy_settings_t *cfg, const ntfy_msg_t *m, uint32_t late_s, esp_err_t *err_out)
{
    static char json[JSON_MAX];     /* only this task uses it */
    if (ntfy_build_json(json, sizeof(json), cfg->topic, m, late_s) < 0) {
        *err_out = ESP_ERR_INVALID_SIZE;
        return 400;                 /* can't be sent as it is: dropped, not retried */
    }

    /* JSON goes to the server's root URL, with the topic inside */
    char url[NTFY_URL_MAX + 2];
    snprintf(url, sizeof(url), "%s/", cfg->url);

    esp_http_client_config_t hc = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 15000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size_tx = 1024,
    };
    esp_http_client_handle_t client = esp_http_client_init(&hc);
    if (!client) {
        *err_out = ESP_ERR_NO_MEM;
        return 0;
    }
    esp_http_client_set_header(client, "Content-Type", "application/json");
    if (cfg->token[0]) {
        char auth[NTFY_TOKEN_MAX + 8];
        snprintf(auth, sizeof(auth), "Bearer %s", cfg->token);
        esp_http_client_set_header(client, "Authorization", auth);
    }
    esp_http_client_set_post_field(client, json, (int)strlen(json));

    int status = 0;
    esp_err_t err = esp_http_client_perform(client);
    if (err == ESP_OK) {
        status = esp_http_client_get_status_code(client);
    }
    esp_http_client_cleanup(client);
    *err_out = err;
    return status;
}

static void ntfy_task(void *arg)
{
    (void)arg;
    while (1) {
        xSemaphoreTake(s_wake, pdMS_TO_TICKS(POLL_MS));
        if (!wifi_manager_is_connected()) {
            continue;
        }

        ntfy_msg_t m;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        bool ready = s_q.count > 0 && now_ms() >= s_next_try_ms;
        if (ready) {
            m = *ntfy_queue_at(&s_q, 0);
            s_in_flight = true;
        }
        xSemaphoreGive(s_lock);
        if (!ready) {
            continue;
        }

        pigalarm_ntfy_settings_t cfg;
        app_config_get_ntfy(&cfg);
        int64_t waited_ms = now_ms() - m.queued_ms;
        uint32_t late_s = waited_ms > 60000 ? (uint32_t)(waited_ms / 1000) : 0;
        esp_err_t err = ESP_OK;
        int status = post(&cfg, &m, late_s, &err);
        ntfy_result_t r = ntfy_classify(status);

        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_in_flight = false;
        s_last_http = status;
        if (r == NTFY_RESULT_RETRY) {
            s_failed++;
            s_attempts++;
            uint32_t wait_s = ntfy_backoff_s(s_attempts, status);
            s_next_try_ms = now_ms() + (int64_t)wait_s * 1000;
            if (status) {
                snprintf(s_last_error, sizeof(s_last_error), "HTTP %d, retrying", status);
            } else {
                snprintf(s_last_error, sizeof(s_last_error), "%s, retrying", esp_err_to_name(err));
            }
            ESP_LOGW(TAG, "\"%s\" not sent (%s), try %u again in %lu s", m.title, s_last_error, s_attempts + 1,
                     (unsigned long)wait_s);
        } else {
            ntfy_queue_pop(&s_q);
            s_attempts = 0;
            s_next_try_ms = 0;
            if (r == NTFY_RESULT_SENT) {
                s_sent++;
                s_last_ok_ms = now_ms();
                s_last_error[0] = '\0';
                if (m.key < NTFY_KEY_COUNT) {
                    s_last_sent_ms[m.key] = s_last_ok_ms;
                }
                ESP_LOGI(TAG, "\"%s\" -> %s: HTTP %d%s", m.title, cfg.url, status, late_s ? " (late)" : "");
            } else {
                s_refused++;
                snprintf(s_last_error, sizeof(s_last_error), "HTTP %d: %s", status,
                         status == 401 || status == 403 ? "token refused" : "refused");
                ESP_LOGE(TAG, "\"%s\" refused by %s: HTTP %d, dropped", m.title, cfg.url, status);
            }
        }
        bool more = s_q.count > 0;
        xSemaphoreGive(s_lock);
        if (more && r != NTFY_RESULT_RETRY) {
            xSemaphoreGive(s_wake);     /* the next one straight away */
        }
    }
}

esp_err_t ntfy_client_init(void)
{
    if (s_lock) {
        return ESP_OK;
    }
    s_lock = xSemaphoreCreateMutex();
    s_wake = xSemaphoreCreateBinary();
    if (!s_lock || !s_wake) {
        return ESP_ERR_NO_MEM;
    }
    ntfy_queue_init(&s_q);
    /* TLS handshakes need the room */
    if (xTaskCreate(ntfy_task, "ntfy", 8192, NULL, 3, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static esp_err_t queue(ntfy_key_t key, bool realert, int priority, const char *tags, const char *title,
                       const char *body)
{
    if (!s_lock) {
        return ESP_ERR_INVALID_STATE;
    }
    ntfy_msg_t m;
    memset(&m, 0, sizeof(m));
    snprintf(m.title, sizeof(m.title), "%s", title ? title : "");
    snprintf(m.body, sizeof(m.body), "%s", body ? body : "");
    snprintf(m.tags, sizeof(m.tags), "%s", tags ? tags : "");
    m.priority = (uint8_t)(priority < 1 ? 1 : (priority > 5 ? 5 : priority));
    m.key = (uint8_t)key;
    m.realert = realert;
    m.queued_ms = now_ms();

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (realert && key < NTFY_KEY_COUNT && s_last_sent_ms[key] > 0 &&
        m.queued_ms - s_last_sent_ms[key] < (int64_t)NTFY_REALERT_MIN_S * 1000) {
        xSemaphoreGive(s_lock);
        ESP_LOGI(TAG, "\"%s\": re-alert held back (phones got one under %d s ago)", m.title, NTFY_REALERT_MIN_S);
        return ESP_OK;
    }
    if (!ntfy_queue_push(&s_q, &m, s_in_flight)) {
        ESP_LOGW(TAG, "queue full: the oldest message below urgent was dropped");
    }
    unsigned n = s_q.count;
    xSemaphoreGive(s_lock);
    xSemaphoreGive(s_wake);
    ESP_LOGI(TAG, "queued \"%s\" (%u waiting%s)", m.title, n, wifi_manager_is_connected() ? "" : ", no Wi-Fi");
    return ESP_OK;
}

esp_err_t ntfy_client_publish(ntfy_key_t key, bool realert, int priority, const char *tags, const char *title,
                              const char *body)
{
    pigalarm_ntfy_settings_t cfg;
    app_config_get_ntfy(&cfg);
    if (!cfg.enabled) {
        return ESP_ERR_INVALID_STATE;
    }
    return queue(key, realert, priority, tags, title, body);
}

esp_err_t ntfy_client_send_test(void)
{
    return queue(NTFY_KEY_NONE, false, 3, "pig,white_check_mark", "PigAlarm: phone alerts work",
                 "Test from the PigAlarm screen. Alarms will arrive here like this one.");
}

void ntfy_client_flush(void)
{
    if (!s_lock) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    /* the one in flight (if any) finishes on its own */
    while (s_q.count > (s_in_flight ? 1u : 0u)) {
        s_q.count--;
    }
    s_attempts = 0;
    s_next_try_ms = 0;
    xSemaphoreGive(s_lock);
}

void ntfy_client_get_status(ntfy_status_t *out)
{
    pigalarm_ntfy_settings_t cfg;
    app_config_get_ntfy(&cfg);
    memset(out, 0, sizeof(*out));
    out->enabled = cfg.enabled;
    out->wifi = wifi_manager_is_connected();
    out->last_ok_age_s = UINT32_MAX;
    if (!s_lock) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int64_t now = now_ms();
    out->pending = s_q.count;
    out->sent = s_sent;
    out->failed = s_failed;
    out->dropped = s_refused + s_q.dropped;
    out->last_http = s_last_http;
    if (s_last_ok_ms >= 0) {
        out->last_ok_age_s = (uint32_t)((now - s_last_ok_ms) / 1000);
    }
    if (s_q.count && s_next_try_ms > now) {
        out->retry_in_s = (uint32_t)((s_next_try_ms - now + 999) / 1000);
    }
    snprintf(out->last_error, sizeof(out->last_error), "%s", s_last_error);
    xSemaphoreGive(s_lock);
}
