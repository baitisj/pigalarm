#include "trend_log.h"

#include <math.h>
#include <string.h>
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define TEMP_BUCKETS 1440                   /* 24 h of minutes */
#define BATT_BUCKETS 144                    /* 24 h of ten minutes */

typedef struct {
    int16_t *ring;
    size_t cap;
    uint32_t bucket_s;
    uint32_t head_bucket;                   /* uptime / bucket_s of the bucket filling now */
    size_t head;                            /* its slot */
    size_t used;                            /* slots holding history (head included) */
    int64_t sum;
    uint32_t n;
} series_t;

static int16_t s_temp_ring[TEMP_BUCKETS];
static int16_t s_batt_ring[BATT_BUCKETS];
static series_t s_series[] = {
    [TREND_TEMP] = {
        .ring = s_temp_ring,
        .cap = TEMP_BUCKETS,
        .bucket_s = 60,
    },
    [TREND_BATT_CV] = {
        .ring = s_batt_ring,
        .cap = BATT_BUCKETS,
        .bucket_s = 600,
    },
};
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

static uint32_t uptime_s(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000000LL);
}

/* move the head to the bucket holding now, closing the ones passed (empty ones as NONE) */
static void advance(series_t *s, uint32_t now_s)
{
    uint32_t b = now_s / s->bucket_s;
    if (s->used == 0) {
        s->head_bucket = b;
        s->head = 0;
        s->used = 1;
        s->ring[0] = TREND_LOG_NONE;
        return;
    }
    uint32_t steps = b - s->head_bucket;
    if (steps > s->cap) {
        steps = (uint32_t)s->cap;
    }
    for (uint32_t i = 0; i < steps; i++) {
        s->head = (s->head + 1) % s->cap;
        s->ring[s->head] = TREND_LOG_NONE;
        if (s->used < s->cap) {
            s->used++;
        }
        s->sum = 0;
        s->n = 0;
    }
    s->head_bucket = b;
}

static void add(trend_series_t which, int32_t v)
{
    series_t *s = &s_series[which];
    uint32_t now = uptime_s();
    taskENTER_CRITICAL(&s_mux);
    advance(s, now);
    s->sum += v;
    s->n++;
    int64_t avg = s->sum / (int64_t)s->n;
    s->ring[s->head] = (int16_t)(avg < -32767 ? -32767 : (avg > 32767 ? 32767 : avg));
    taskEXIT_CRITICAL(&s_mux);
}

void trend_log_add_temp(float temp_c)
{
    if (isfinite(temp_c)) {
        add(TREND_TEMP, (int32_t)lroundf(temp_c * 100.0f));
    }
}

void trend_log_add_batt_cv(uint16_t cv)
{
    if (cv > 0) {
        add(TREND_BATT_CV, cv);
    }
}

size_t trend_log_get(trend_series_t which, int16_t *out, size_t max, uint32_t *bucket_s, uint32_t *age_s)
{
    series_t *s = &s_series[which];
    uint32_t now = uptime_s();
    taskENTER_CRITICAL(&s_mux);
    advance(s, now);
    size_t n = s->used < max ? s->used : max;
    for (size_t i = 0; i < n; i++) {
        out[i] = s->ring[(s->head + s->cap - (n - 1 - i)) % s->cap];
    }
    taskEXIT_CRITICAL(&s_mux);
    if (bucket_s) {
        *bucket_s = s->bucket_s;
    }
    if (age_s) {
        *age_s = now % s->bucket_s;
    }
    return n;
}
