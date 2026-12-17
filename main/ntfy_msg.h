#pragma once

/*
 * ntfy_msg: the parts of PigAlarm's phone alerts (ntfy, main/ntfy_client.c) that need no ESP-IDF,
 * so the PC can test them (test/host/ntfy_msg_test.c): the JSON a message is published as, topic
 * and server checks, a new random topic, the retry schedule, and the queue that holds alerts while
 * Wi-Fi is down.
 *
 * Published as JSON to the server's root URL (https://docs.ntfy.sh/publish/#publish-as-json):
 * {"topic":"...","title":"...","message":"...","priority":5,"tags":["pig","snowflake"]}
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NTFY_URL_MAX 96         /* "https://ntfy.sh", no trailing slash; buffers include the NUL */
#define NTFY_TOPIC_MAX 65       /* ntfy allows 1..64 of A-Z a-z 0-9 _ - */
#define NTFY_TOKEN_MAX 80       /* "tk_..." (32 chars on ntfy.sh) */
#define NTFY_TITLE_MAX 80
#define NTFY_BODY_MAX 240
#define NTFY_TAGS_MAX 64
#define NTFY_QUEUE_LEN 16       /* alerts held while offline; then the oldest non-urgent one goes */

/* What a message is about: a re-alert replaces a queued message of the same kind */
typedef enum {
    NTFY_KEY_NONE = 0,
    NTFY_KEY_TEMP,
    NTFY_KEY_FAULT,
    NTFY_KEY_BATT,
    NTFY_KEY_TEST,
    NTFY_KEY_COUNT,
} ntfy_key_t;

typedef struct {
    char title[NTFY_TITLE_MAX];
    char body[NTFY_BODY_MAX];
    char tags[NTFY_TAGS_MAX];       /* comma separated, e.g. "pig,rotating_light" */
    uint8_t priority;               /* 1 (min) .. 5 (urgent) */
    uint8_t key;                    /* ntfy_key_t */
    bool realert;
    int64_t queued_ms;              /* uptime when first queued (a replaced re-alert keeps it) */
} ntfy_msg_t;

/* JSON string body for in (no quotes), cut at a whole escape to fit size, with a NUL. Returns
 * the length the whole of it needs (like snprintf): >= size means it was cut. */
size_t ntfy_json_escape(char *out, size_t size, const char *in);

/* The JSON object for m on topic. late_s > 0 adds a line to the message saying how long it waited
 * (Wi-Fi down). Returns the length, or -1 when it doesn't fit. */
int ntfy_build_json(char *out, size_t size, const char *topic, const ntfy_msg_t *m, uint32_t late_s);

/* 1..64 characters of A-Z a-z 0-9 _ - */
bool ntfy_topic_valid(const char *topic);

/* http:// or https:// then a host, printable ASCII, no spaces, no query or fragment */
bool ntfy_url_valid(const char *url);

/* Drop trailing slashes: "https://ntfy.sh/" -> "https://ntfy.sh" */
void ntfy_url_normalize(char *url);

/* "pigalarm-" and n_chars lowercase base32 characters from rnd (one byte each), e.g.
 * "pigalarm-k3v9q2mxr7d4wz8h": hard to guess, so only the phones that know it get the alerts. */
void ntfy_topic_make(char *out, size_t size, const uint8_t *rnd, size_t n_chars);

/* The topic for logs and the bench console (which can end up in public bench logs):
 * "pigalarm-k3…(25)" */
void ntfy_topic_masked(char *out, size_t size, const char *topic);

/* Seconds to wait before retry number attempts (1, 2, ...): 5, 10, 20, ... up to 300.
 * A 429 (ntfy's rate limit) waits at least 60 s. */
uint32_t ntfy_backoff_s(unsigned attempts, int http_status);

typedef enum {
    NTFY_RESULT_SENT,       /* 2xx */
    NTFY_RESULT_RETRY,      /* no connection, 429, 5xx: keep it and try again later */
    NTFY_RESULT_DROP,       /* any other 4xx (bad topic, token refused): retrying won't help */
} ntfy_result_t;

/* http_status 0 = no HTTP answer (DNS, TLS, timeout) */
ntfy_result_t ntfy_classify(int http_status);

/* A ring of messages waiting to be sent */
typedef struct {
    ntfy_msg_t items[NTFY_QUEUE_LEN];
    uint8_t head;
    uint8_t count;
    uint32_t dropped;               /* thrown out to make room */
} ntfy_queue_t;

void ntfy_queue_init(ntfy_queue_t *q);

/* Add m. A re-alert takes the place of a queued message of the same key that hasn't gone out
 * (keeping its queued time and the higher priority), so a long outage sends one up-to-date
 * message per alarm, not a stack of them. When full, the oldest message below urgent (5) is
 * dropped, or the oldest of all when every one is urgent. Returns false when something was
 * dropped. The head (index 0) is never replaced or dropped while in_flight: it is being sent. */
bool ntfy_queue_push(ntfy_queue_t *q, const ntfy_msg_t *m, bool in_flight);

/* i-th message from the oldest, or NULL */
ntfy_msg_t *ntfy_queue_at(ntfy_queue_t *q, unsigned i);

void ntfy_queue_pop(ntfy_queue_t *q);

#ifdef __cplusplus
}
#endif
