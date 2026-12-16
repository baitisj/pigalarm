#pragma once

#include <stdbool.h>
#include <stdint.h>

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

#ifdef __cplusplus
}
#endif
