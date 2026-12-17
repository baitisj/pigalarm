#include "ntfy_msg.h"

#include <stdio.h>
#include <string.h>

size_t ntfy_json_escape(char *out, size_t size, const char *in)
{
    size_t n = 0;           /* bytes the whole escaped string needs */
    size_t w = 0;           /* bytes written (whole escapes only) */
    bool full = (size == 0);
    for (const unsigned char *p = (const unsigned char *)(in ? in : ""); *p; p++) {
        char esc[8];
        size_t len;
        switch (*p) {
        case '"':
            len = (size_t)snprintf(esc, sizeof(esc), "\\\"");
            break;
        case '\\':
            len = (size_t)snprintf(esc, sizeof(esc), "\\\\");
            break;
        case '\n':
            len = (size_t)snprintf(esc, sizeof(esc), "\\n");
            break;
        case '\r':
            len = (size_t)snprintf(esc, sizeof(esc), "\\r");
            break;
        case '\t':
            len = (size_t)snprintf(esc, sizeof(esc), "\\t");
            break;
        default:
            if (*p < 0x20) {
                len = (size_t)snprintf(esc, sizeof(esc), "\\u%04x", *p);
            } else {
                esc[0] = (char)*p;      /* UTF-8 bytes pass through */
                len = 1;
            }
            break;
        }
        if (!full && w + len < size) {
            memcpy(out + w, esc, len);
            w += len;
        } else {
            full = true;
        }
        n += len;
    }
    if (size > 0) {
        out[w] = '\0';
    }
    return n;
}

/* append s; false once it doesn't fit */
static bool put(char *out, size_t size, size_t *n, const char *s)
{
    size_t len = strlen(s);
    if (*n + len >= size) {
        return false;
    }
    memcpy(out + *n, s, len + 1);
    *n += len;
    return true;
}

/* a JSON string: quotes around the escaped text */
static bool put_str(char *out, size_t size, size_t *n, const char *s)
{
    if (!put(out, size, n, "\"")) {
        return false;
    }
    size_t room = size - *n;
    size_t need = ntfy_json_escape(out + *n, room, s);
    if (need >= room) {
        return false;
    }
    *n += need;
    return put(out, size, n, "\"");
}

int ntfy_build_json(char *out, size_t size, const char *topic, const ntfy_msg_t *m, uint32_t late_s)
{
    size_t n = 0;
    if (!out || size == 0 || !topic || !m) {
        return -1;
    }
    out[0] = '\0';

    char body[NTFY_BODY_MAX + 64];
    if (late_s >= 60) {
        uint32_t min = late_s / 60;
        if (min < 120) {
            snprintf(body, sizeof(body), "%s\n(Held %lu min: no network.)", m->body, (unsigned long)min);
        } else {
            snprintf(body, sizeof(body), "%s\n(Held %lu h %lu min: no network.)", m->body,
                     (unsigned long)(min / 60), (unsigned long)(min % 60));
        }
    } else {
        snprintf(body, sizeof(body), "%s", m->body);
    }

    char prio[24];
    unsigned p = m->priority < 1 ? 1 : (m->priority > 5 ? 5 : m->priority);
    snprintf(prio, sizeof(prio), ",\"priority\":%u", p);

    bool ok = put(out, size, &n, "{\"topic\":") && put_str(out, size, &n, topic);
    if (ok && m->title[0]) {
        ok = put(out, size, &n, ",\"title\":") && put_str(out, size, &n, m->title);
    }
    ok = ok && put(out, size, &n, ",\"message\":") && put_str(out, size, &n, body);
    ok = ok && put(out, size, &n, prio);

    if (ok && m->tags[0]) {
        ok = put(out, size, &n, ",\"tags\":[");
        char tag[NTFY_TAGS_MAX];
        const char *s = m->tags;
        bool first = true;
        while (ok && *s) {
            size_t len = strcspn(s, ",");
            while (len > 0 && *s == ' ') {      /* "a, b" */
                s++;
                len--;
            }
            size_t keep = len < sizeof(tag) - 1 ? len : sizeof(tag) - 1;
            memcpy(tag, s, keep);
            tag[keep] = '\0';
            while (keep > 0 && tag[keep - 1] == ' ') {
                tag[--keep] = '\0';
            }
            if (keep > 0) {
                ok = (first || put(out, size, &n, ",")) && put_str(out, size, &n, tag);
                first = false;
            }
            s += len;
            if (*s == ',') {
                s++;
            }
        }
        ok = ok && put(out, size, &n, "]");
    }
    ok = ok && put(out, size, &n, "}");
    if (!ok) {
        out[0] = '\0';
        return -1;
    }
    return (int)n;
}

static bool topic_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}

bool ntfy_topic_valid(const char *topic)
{
    if (!topic || !topic[0]) {
        return false;
    }
    size_t n = 0;
    for (const char *p = topic; *p; p++, n++) {
        if (!topic_char(*p) || n >= NTFY_TOPIC_MAX - 1) {
            return false;
        }
    }
    return true;
}

bool ntfy_url_valid(const char *url)
{
    if (!url) {
        return false;
    }
    size_t len = strlen(url);
    if (len >= NTFY_URL_MAX) {
        return false;
    }
    const char *host;
    if (strncmp(url, "https://", 8) == 0) {
        host = url + 8;
    } else if (strncmp(url, "http://", 7) == 0) {
        host = url + 7;
    } else {
        return false;
    }
    if (!host[0] || host[0] == '/' || host[0] == ':') {
        return false;
    }
    for (const char *p = url; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c <= 0x20 || c >= 0x7F || c == '?' || c == '#' || c == '"' || c == '\\') {
            return false;
        }
    }
    return true;
}

void ntfy_url_normalize(char *url)
{
    if (!url) {
        return;
    }
    size_t len = strlen(url);
    while (len > 0 && url[len - 1] == '/') {
        url[--len] = '\0';
    }
}

void ntfy_topic_make(char *out, size_t size, const uint8_t *rnd, size_t n_chars)
{
    static const char B32[] = "abcdefghijkmnpqrstuvwxyz23456789";   /* no l, o, 0, 1: easy to read out */
    if (!out || size == 0) {
        return;
    }
    size_t n = (size_t)snprintf(out, size, "pigalarm-");
    for (size_t i = 0; i < n_chars && n + 1 < size; i++) {
        out[n++] = B32[rnd[i] & 31u];
    }
    out[n < size ? n : size - 1] = '\0';
}

void ntfy_topic_masked(char *out, size_t size, const char *topic)
{
    size_t len = topic ? strlen(topic) : 0;
    if (len == 0) {
        snprintf(out, size, "(none)");
    } else if (len <= 11) {
        snprintf(out, size, "%.*s…(%u)", 2, topic, (unsigned)len);
    } else {
        snprintf(out, size, "%.11s…(%u)", topic, (unsigned)len);
    }
}

uint32_t ntfy_backoff_s(unsigned attempts, int http_status)
{
    uint32_t s = 5;
    for (unsigned i = 1; i < attempts && s < 300; i++) {
        s *= 2;
    }
    if (s > 300) {
        s = 300;
    }
    if (http_status == 429 && s < 60) {
        s = 60;
    }
    return s;
}

ntfy_result_t ntfy_classify(int http_status)
{
    if (http_status >= 200 && http_status < 300) {
        return NTFY_RESULT_SENT;
    }
    if (http_status == 0 || http_status == 408 || http_status == 429 || http_status >= 500) {
        return NTFY_RESULT_RETRY;
    }
    return NTFY_RESULT_DROP;
}

void ntfy_queue_init(ntfy_queue_t *q)
{
    memset(q, 0, sizeof(*q));
}

ntfy_msg_t *ntfy_queue_at(ntfy_queue_t *q, unsigned i)
{
    if (i >= q->count) {
        return NULL;
    }
    return &q->items[(q->head + i) % NTFY_QUEUE_LEN];
}

void ntfy_queue_pop(ntfy_queue_t *q)
{
    if (q->count == 0) {
        return;
    }
    q->head = (uint8_t)((q->head + 1) % NTFY_QUEUE_LEN);
    q->count--;
}

/* take out the i-th message, closing the gap */
static void remove_at(ntfy_queue_t *q, unsigned i)
{
    for (unsigned j = i; j + 1 < q->count; j++) {
        *ntfy_queue_at(q, j) = *ntfy_queue_at(q, j + 1);
    }
    q->count--;
}

bool ntfy_queue_push(ntfy_queue_t *q, const ntfy_msg_t *m, bool in_flight)
{
    unsigned first = in_flight ? 1u : 0u;      /* the head is on its way out: leave it alone */

    if (m->realert && m->key != NTFY_KEY_NONE) {
        for (unsigned i = first; i < q->count; i++) {
            ntfy_msg_t *old = ntfy_queue_at(q, i);
            if (old->key == m->key) {
                int64_t t = old->queued_ms;
                uint8_t prio = old->priority > m->priority ? old->priority : m->priority;
                *old = *m;
                old->queued_ms = t;
                old->priority = prio;
                return true;
            }
        }
    }

    bool kept_all = true;
    if (q->count >= NTFY_QUEUE_LEN) {
        unsigned victim = first;
        for (unsigned i = first; i < q->count; i++) {
            if (ntfy_queue_at(q, i)->priority < 5) {
                victim = i;
                break;
            }
        }
        remove_at(q, victim);
        q->dropped++;
        kept_all = false;
    }
    q->items[(q->head + q->count) % NTFY_QUEUE_LEN] = *m;      /* just past the last (count < LEN now) */
    q->count++;
    return kept_all;
}
