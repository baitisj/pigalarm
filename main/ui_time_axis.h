#pragma once

/*
 * ui_time_axis: clock-time labels under a chart whose right edge is "now" (main/trend_log.h):
 * "10PM  11PM  12AM" with the date above the first label and above each one where the day
 * changes ("12/03" over "12AM"), and faint vertical lines at those times. Before the clock is
 * set (net_time.h), relative labels instead: "-6h ... now". LVGL task only.
 */

#include <stdint.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ui_time_axis ui_time_axis_t;

/* Labels in parent (the chart's card), in a band of height h just under the chart. */
ui_time_axis_t *ui_time_axis_create(lv_obj_t *parent, lv_obj_t *chart, int32_t h);

/* Place the labels for a chart spanning span_s seconds up to now. */
void ui_time_axis_update(ui_time_axis_t *ax, uint32_t span_s);

#ifdef __cplusplus
}
#endif
