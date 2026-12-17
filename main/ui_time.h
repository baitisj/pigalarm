#pragma once

/*
 * ui_time: the Date & Time page (main/net_time.h): the clock and when it was last set, the time
 * zone, 12 or 24 hour clock, and the time server. LVGL task only (hold the display lock).
 */

#include <stdbool.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

void ui_time_create(lv_obj_t *scr);
lv_obj_t *ui_time_add_button(lv_obj_t *row);
void ui_time_open(void);
void ui_time_close(void);
bool ui_time_shown(void);

#ifdef __cplusplus
}
#endif
