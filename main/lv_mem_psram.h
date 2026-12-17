/*
 * LVGL heap in PSRAM, plus a heap report for the boot log and "pig show".
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    size_t internal_free;    /* internal RAM free now (bytes) */
    size_t internal_min;     /* lowest internal RAM free since boot */
    size_t internal_largest; /* largest free internal block */
    size_t psram_free;       /* PSRAM free now */
    bool lvgl_in_psram;      /* LVGL allocates from PSRAM (custom malloc) */
} lv_mem_psram_report_t;

void lv_mem_psram_report(lv_mem_psram_report_t *r);
