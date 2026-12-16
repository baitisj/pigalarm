#pragma once

/*
 * ui_battery: the repeater battery's page (its BMS over Bluetooth, main/ble_bms.h): the charge,
 * pack voltage and current, temperature, cell voltages, a 24 h voltage trend and the MOSFET and
 * protection state. It covers the dashboard above the bottom row of buttons, whose middle one
 * (a battery icon, a thermometer icon while the page is open) switches between the two.
 * LVGL task only (hold the display lock).
 */

#include <stdbool.h>
#include "alert_manager.h"
#include "app_config.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Build the page (hidden) on scr, h pixels tall from the top. */
void ui_battery_create(lv_obj_t *scr, int32_t h);

void ui_battery_show(bool show);
bool ui_battery_shown(void);

/* Bring the page up to date (call once a second while it is shown). */
void ui_battery_refresh(const pigalarm_settings_t *cfg, const alert_snapshot_t *snap);

/* An icon drawn from shapes on parent: a battery whose fill shows pct (0..100, -1: unknown),
 * or a thermometer. Returns the icon's container; ui_battery_icon_set changes a battery's fill. */
lv_obj_t *ui_battery_icon_create(lv_obj_t *parent);
void ui_battery_icon_set(lv_obj_t *icon, int pct, bool low);
lv_obj_t *ui_thermo_icon_create(lv_obj_t *parent);

#ifdef __cplusplus
}
#endif
