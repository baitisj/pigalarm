#pragma once

/*
 * ui_ntfy: the PHONE ALERTS screen, opened from Settings: phone alerts over ntfy on or off, how
 * they're doing (Wi-Fi, waiting, last delivered), the server, topic and access token (typed on an
 * on-screen keyboard), a QR code a phone scans to subscribe, a new random topic, and SEND TEST.
 * Every change is saved in NVS at once (app_config). LVGL task only (hold the display lock).
 */

#include <stdbool.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Build the screen (hidden) over scr. */
void ui_ntfy_create(lv_obj_t *scr);

/* The button that opens it, in the Settings screen's row of page buttons. */
lv_obj_t *ui_ntfy_add_button(lv_obj_t *row);

void ui_ntfy_show(bool show);
bool ui_ntfy_shown(void);

#ifdef __cplusplus
}
#endif
