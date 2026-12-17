#pragma once

/*
 * ui_discover: the FIND BATTERIES screen. While it is open the P4 listens for Bluetooth
 * advertisements all the time (main/ble_bms.h, ble_bms_discover) and lists every repeater
 * battery it hears: its name, address, signal and, from a quick read of each once a minute, its
 * charge. USE (tapped twice, to be sure) makes a battery the one the P4 watches and alarms on.
 * Opened from the battery page and from Settings; a full-screen panel over both.
 * LVGL task only (hold the display lock).
 */

#include <stdbool.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Build the screen (hidden) on scr. */
void ui_discover_create(lv_obj_t *scr);

/* Open (starts the finder) or close (stops it). */
void ui_discover_show(bool show);
bool ui_discover_shown(void);

/* Bring the list up to date (call once a second while it is shown). */
void ui_discover_refresh(void);

/* A "FIND BATTERIES" button on parent that opens the screen (w x h pixels). */
lv_obj_t *ui_discover_add_button(lv_obj_t *parent, int32_t w, int32_t h);

#ifdef __cplusplus
}
#endif
