#pragma once

/*
 * ntfy_client: PigAlarm's alerts pushed to phones subscribed to its ntfy topic (https://ntfy.sh by
 * default), the same alerts that go to the K6 over the radio. Messages go into a queue and a task
 * sends them over HTTPS whenever Wi-Fi is up (wifi_manager_is_connected()), retrying with backoff
 * (5 s doubling to 5 min; at least 60 s after ntfy's 429), so an alert raised while Wi-Fi is down
 * arrives when it comes back, saying how long it waited. Settings (on/off, server, topic, token)
 * live in app_config (pigalarm_ntfy_settings_t).
 */

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "ntfy_msg.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Re-alerts of one alarm go to phones at most this often, whatever the radio's repeat interval
 * (ntfy.sh allows 250 messages a day; a 30 s repeat would use that up in two hours). */
#define NTFY_REALERT_MIN_S 300

typedef struct {
    bool enabled;
    bool wifi;                  /* Wi-Fi has an address */
    uint8_t pending;            /* messages waiting */
    uint32_t sent;
    uint32_t failed;            /* tries that didn't get through (each retry counts) */
    uint32_t dropped;           /* refused by the server, or pushed out of a full queue */
    int last_http;              /* last HTTP status, 0 = none or no answer */
    uint32_t last_ok_age_s;     /* seconds since the last message went through; UINT32_MAX = never */
    uint32_t retry_in_s;        /* seconds to the next try, while one is waiting */
    char last_error[48];        /* "" once a message goes through */
} ntfy_status_t;

/* Start the sending task (after app_config_init). */
esp_err_t ntfy_client_init(void);

/*
 * Queue a message for the phones. Returns at once. ESP_ERR_INVALID_STATE while phone alerts are
 * switched off (nothing queued). key and realert: a re-alert replaces a queued message of the same
 * key, and is skipped when one of that key went out less than NTFY_REALERT_MIN_S ago.
 *
 * @param priority  1 (min) .. 5 (urgent)
 * @param tags      comma separated ntfy tags; emoji names show as emoji ("pig,snowflake")
 */
esp_err_t ntfy_client_publish(ntfy_key_t key, bool realert, int priority, const char *tags, const char *title,
                              const char *body);

/* Queue a test message (the PHONE ALERTS screen's SEND TEST), even while switched off. */
esp_err_t ntfy_client_send_test(void);

void ntfy_client_get_status(ntfy_status_t *out);

/* Drop everything waiting (after the topic or server changes, or phone alerts go off). */
void ntfy_client_flush(void);

#ifdef __cplusplus
}
#endif
