#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Build the 720x1280 portrait LVGL v9 dashboard.
 * Caller must hold bsp_display_lock() before calling this function.
 */
void ui_main_init(void);

#ifdef __cplusplus
}
#endif
