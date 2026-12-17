#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Build the 720x1280 portrait LVGL v9 dashboard.
 * Caller must hold bsp_display_lock() before calling this function.
 */
void ui_main_init(void);

/**
 * The screen saver's state as of the last refresh (once a second), for the bench console:
 * saving = backlight off behind the black layer; idle_ms = time since the last touch or wake.
 * Safe to call from any task.
 */
void ui_main_screen_status(bool *saving, uint32_t *idle_ms);

/**
 * A big button for the Settings screen's row of pages (Wi-Fi, Date & Time, ...), styled like
 * the rest: symbol (an LV_SYMBOL_..., or NULL) and text; cb runs on a tap. Each page adds its
 * own button from its own file (ui_network_add_button(row) and so on).
 */
lv_obj_t *ui_main_nav_button(lv_obj_t *row, const char *symbol, const char *text, lv_event_cb_t cb);

#ifdef __cplusplus
}
#endif
