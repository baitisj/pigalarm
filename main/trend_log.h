#pragma once

/*
 * trend_log: the graphs' history, in fixed time buckets so each point has a known time (the
 * charts label their time axis from it): the temperature as one-minute averages for 24 h, the
 * repeater battery's pack voltage as ten-minute averages for 24 h. Buckets follow the uptime
 * clock, so the history is right before the wall clock is set; the newest bucket is the one
 * filling now. RAM only: a restart starts it again.
 */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TREND_LOG_NONE INT16_MIN            /* a bucket with no reading */

typedef enum {
    TREND_TEMP = 0,                         /* 1/100 deg C, one-minute buckets */
    TREND_BATT_CV,                          /* 1/100 V, ten-minute buckets */
} trend_series_t;

void trend_log_add_temp(float temp_c);
void trend_log_add_batt_cv(uint16_t cv);

/* The last max buckets of a series, oldest first, newest (filling now) last: how many (at most
 * max; fewer only right after boot). Empty buckets are TREND_LOG_NONE. *bucket_s: their length;
 * *age_s: how far into the newest bucket "now" is. Any task. */
size_t trend_log_get(trend_series_t which, int16_t *out, size_t max, uint32_t *bucket_s, uint32_t *age_s);

#ifdef __cplusplus
}
#endif
