#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Send a push notification via ntfy (HTTPS POST to configured server/topic).
 *
 * @param title     Notification title header
 * @param body      Plain-text message body
 * @param priority  1 (min) .. 5 (urgent/max)
 * @param tags      Comma-separated ntfy emoji tags (may be NULL)
 */
esp_err_t ntfy_client_send(const char *title, const char *body, int priority, const char *tags);

#ifdef __cplusplus
}
#endif
