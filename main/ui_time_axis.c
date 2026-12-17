#include "ui_time_axis.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "net_time.h"

#define MAX_TICKS 9
#define COL_AXIS lv_color_hex(0x94A3B8)
#define COL_DATE lv_color_hex(0x38BDF8)
#define COL_GRID lv_color_hex(0x334155)

struct ui_time_axis {
    lv_obj_t *parent;
    lv_obj_t *chart;
    int32_t h;
    lv_obj_t *lbl[MAX_TICKS];
    lv_obj_t *line[MAX_TICKS];
    uint32_t last_span;
    time_t last_first;
    int last_mode;
};

/* tick spacings, shortest first: the first that gives at most MAX_TICKS - 1 ticks is used */
static const uint32_t STEPS_S[] = {
    60,
    300,
    600,
    900,
    1800,
    3600,
    7200,
    10800,
    14400,
    21600,
    43200,
    86400,
};

ui_time_axis_t *ui_time_axis_create(lv_obj_t *parent, lv_obj_t *chart, int32_t h)
{
    ui_time_axis_t *ax = calloc(1, sizeof *ax);
    if (ax == NULL) {
        return NULL;
    }
    ax->parent = parent;
    ax->chart = chart;
    ax->h = h;
    ax->last_mode = -1;
    lv_chart_set_div_line_count(chart, 4, 0);      /* the time lines replace the even ones */
    for (int i = 0; i < MAX_TICKS; i++) {
        lv_obj_t *ln = lv_obj_create(chart);
        lv_obj_remove_style_all(ln);
        lv_obj_set_size(ln, 1, LV_PCT(100));
        lv_obj_set_style_bg_color(ln, COL_GRID, 0);
        lv_obj_set_style_bg_opa(ln, LV_OPA_70, 0);
        lv_obj_add_flag(ln, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(ln, LV_OBJ_FLAG_CLICKABLE);
        ax->line[i] = ln;

        lv_obj_t *l = lv_label_create(parent);
        lv_label_set_text(l, "");
        lv_label_set_recolor(l, true);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_16, 0);
        lv_obj_set_style_text_color(l, COL_AXIS, 0);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_line_space(l, -2, 0);
        lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
        ax->lbl[i] = l;
    }
    return ax;
}

/* put tick i at x (0..w across the chart's plot area) with text */
static void place(ui_time_axis_t *ax, int i, int32_t x, int32_t w, const char *text)
{
    lv_obj_t *l = ax->lbl[i];
    lv_label_set_text(l, text);
    lv_obj_remove_flag(l, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(l);
    int32_t lw = lv_obj_get_width(l);

    int32_t cx = lv_obj_get_x(ax->chart) + lv_obj_get_style_border_width(ax->chart, 0) +
                 lv_obj_get_style_pad_left(ax->chart, 0);
    int32_t pw = lv_obj_get_content_width(ax->parent);
    int32_t lx = cx + x - lw / 2;
    if (lx < 0) {
        lx = 0;
    } else if (lx + lw > pw) {
        lx = pw - lw;
    }
    lv_obj_set_pos(l, lx, lv_obj_get_y(ax->chart) + lv_obj_get_height(ax->chart) + 2);

    lv_obj_t *ln = ax->line[i];
    if (x > 1 && x < w - 1) {
        lv_obj_set_pos(ln, x, 0);
        lv_obj_remove_flag(ln, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(ln, LV_OBJ_FLAG_HIDDEN);
    }
    (void)w;
}

static uint32_t pick_step(uint32_t span_s)
{
    size_t n = sizeof(STEPS_S) / sizeof(STEPS_S[0]);
    for (size_t i = 0; i < n; i++) {
        if (span_s / STEPS_S[i] <= MAX_TICKS - 1) {
            return STEPS_S[i];
        }
    }
    return STEPS_S[n - 1];
}

void ui_time_axis_update(ui_time_axis_t *ax, uint32_t span_s)
{
    if (ax == NULL || span_s == 0) {
        return;
    }
    lv_obj_update_layout(ax->chart);
    int32_t w = lv_obj_get_content_width(ax->chart);
    uint32_t step = pick_step(span_s);
    int used = 0;
    bool clock = net_time_clock_valid();

    if (clock) {
        time_t now = time(NULL);
        time_t start = now - (time_t)span_s;
        struct tm tm;
        localtime_r(&start, &tm);
        uint32_t sod = (uint32_t)(tm.tm_hour * 3600 + tm.tm_min * 60 + tm.tm_sec);
        time_t t = start + (time_t)((step - sod % step) % step);
        if (ax->last_mode == 1 && ax->last_span == span_s && ax->last_first == t) {
            return;                         /* same ticks as last time */
        }
        ax->last_mode = 1;
        ax->last_span = span_s;
        ax->last_first = t;
        char prev_date[8] = "";
        for (; t <= now && used < MAX_TICKS; t += (time_t)step) {
            char hhmm[8], date[8], text[48];
            net_time_format_axis(t, hhmm, sizeof hhmm, date, sizeof date);
            if (strcmp(date, prev_date) != 0) {
                snprintf(text, sizeof text, "#38BDF8 %s#\n%s", date, hhmm);
                memcpy(prev_date, date, sizeof prev_date);
            } else {
                snprintf(text, sizeof text, "\n%s", hhmm);
            }
            int32_t x = (int32_t)((int64_t)w * (int64_t)(t - start) / (int64_t)span_s);
            place(ax, used++, x, w, text);
        }
    } else {
        if (ax->last_mode == 0 && ax->last_span == span_s) {
            return;
        }
        ax->last_mode = 0;
        ax->last_span = span_s;
        for (uint32_t back = 0; back <= span_s && used < MAX_TICKS; back += step) {
            char text[24];
            if (back == 0) {
                snprintf(text, sizeof text, "\nnow");
            } else if (back % 3600 == 0) {
                snprintf(text, sizeof text, "\n-%luh", (unsigned long)(back / 3600));
            } else {
                snprintf(text, sizeof text, "\n-%lum", (unsigned long)(back / 60));
            }
            int32_t x = (int32_t)((int64_t)w * (int64_t)(span_s - back) / (int64_t)span_s);
            place(ax, used++, x, w, text);
        }
    }
    for (int i = used; i < MAX_TICKS; i++) {
        lv_obj_add_flag(ax->lbl[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(ax->line[i], LV_OBJ_FLAG_HIDDEN);
    }
}
