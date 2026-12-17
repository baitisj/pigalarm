#pragma once

/*
 * ui_network: the Wi-Fi page (main/wifi_manager.h): the on/off switch and status, the networks
 * nearby (tap to join; a password is asked for on the on-screen keyboard), joining a hidden
 * network by name, the saved networks (tap to join, FORGET), and the connection's details.
 * LVGL task only (hold the display lock).
 */

#include <stdbool.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Build the page (hidden), full screen on scr. */
void ui_network_create(lv_obj_t *scr);

/* A button that opens the page, in the Settings screen's row of pages. */
lv_obj_t *ui_network_add_button(lv_obj_t *row);

void ui_network_open(void);
void ui_network_close(void);
bool ui_network_shown(void);

#ifdef __cplusplus
}
#endif
