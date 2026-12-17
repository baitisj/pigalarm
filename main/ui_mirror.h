#pragma once

/*
 * ui_mirror: the SCREEN MIRROR page, opened from Settings: the web mirror (screen_mirror.h) on or
 * off, its address, and its password (set on the on-screen keyboard, or removed). Each change is
 * saved at once. LVGL task only (hold the display lock).
 */

#include <stdbool.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Build the page (hidden) over scr. */
void ui_mirror_create(lv_obj_t *scr);

/* The button that opens it, in the Settings screen's row of pages (ui_main_nav_button). */
lv_obj_t *ui_mirror_add_button(lv_obj_t *parent);

void ui_mirror_show(bool show);
bool ui_mirror_shown(void);

#ifdef __cplusplus
}
#endif
