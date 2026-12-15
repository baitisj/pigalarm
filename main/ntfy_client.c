#include "ntfy_client.h"

#include <stdio.h>
#include <string.h>
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "sdkconfig.h"
#include "wifi_manager.h"

static const char *TAG = "ntfy";

esp_err_t ntfy_client_send(const char *title, const char *body, int priority, const char *tags)
{
    if (!wifi_manager_is_connected()) {
        ESP_LOGW(TAG, "Skipping ntfy POST: Wi-Fi not connected");
        return ESP_ERR_WIFI_NOT_CONNECT;
    }

    char url[256];
    snprintf(url, sizeof(url), "%s/%s",
             CONFIG_PIGALARM_NTFY_SERVER_URL,
             CONFIG_PIGALARM_NTFY_TOPIC);

    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 10000,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        return ESP_ERR_NO_MEM;
    }

    if (title && title[0] != '\0') {
        esp_http_client_set_header(client, "Title", title);
    }

    char prio_str[8];
    if (priority < 1) {
        priority = 1;
    } else if (priority > 5) {
        priority = 5;
    }
    snprintf(prio_str, sizeof(prio_str), "%d", priority);
    esp_http_client_set_header(client, "Priority", prio_str);

    if (tags && tags[0] != '\0') {
        esp_http_client_set_header(client, "Tags", tags);
    }

    if (strlen(CONFIG_PIGALARM_NTFY_TOKEN) > 0) {
        char auth[160];
        snprintf(auth, sizeof(auth), "Bearer %s", CONFIG_PIGALARM_NTFY_TOKEN);
        esp_http_client_set_header(client, "Authorization", auth);
    }

    const char *payload = body ? body : "";
    esp_http_client_set_post_field(client, payload, (int)strlen(payload));

    esp_err_t err = esp_http_client_perform(client);
    if (err == ESP_OK) {
        int status = esp_http_client_get_status_code(client);
        ESP_LOGI(TAG, "ntfy POST %s -> HTTP %d", url, status);
        if (status < 200 || status >= 300) {
            err = ESP_FAIL;
        }
    } else {
        ESP_LOGE(TAG, "ntfy POST failed: %s", esp_err_to_name(err));
    }

    esp_http_client_cleanup(client);
    return err;
}
