#include "ui_main.h"

#include <math.h>
#include <stdio.h>
#include "alert_manager.h"
#include "app_config.h"
#include "ble_bms.h"
#include "ble_nus_client.h"
#include "bsp/display.h"
#include "esp_log.h"
#include "lvgl.h"
#include "net_time.h"
#include "trend_log.h"
#include "ui_battery.h"
#include "ui_discover.h"
#include "ui_icons.h"
#include "ui_kbd.h"
#include "ui_mirror.h"
#include "ui_network.h"
#include "ui_ntfy.h"
#include "ui_time.h"
#include "ui_time_axis.h"
#include "wifi_manager.h"

/* Palette */
#define COL_BG          lv_color_hex(0x0F172A)
#define COL_CARD        lv_color_hex(0x1E293B)
#define COL_CARD_BORDER lv_color_hex(0x334155)
#define COL_TEXT        lv_color_hex(0xF8FAFC)
#define COL_MUTED       lv_color_hex(0x94A3B8)
#define COL_OK          lv_color_hex(0x10B981)
#define COL_WARN        lv_color_hex(0xF59E0B)
#define COL_ALARM       lv_color_hex(0xEF4444)
#define COL_ACCENT      lv_color_hex(0x38BDF8)
#define COL_BTN         lv_color_hex(0x2563EB)
#define COL_BTN_DARK    lv_color_hex(0x334155)

static lv_obj_t *s_badge_wifi = NULL;
static lv_obj_t *s_badge_ble = NULL;
static lv_obj_t *s_badge_bme = NULL;
static lv_obj_t *s_badge_batt = NULL;      /* the repeater battery's charge, from its BMS */

static lv_obj_t *s_card_temp = NULL;
static lv_obj_t *s_lbl_state = NULL;
static lv_obj_t *s_lbl_temp = NULL;
static lv_obj_t *s_lbl_env = NULL;
static lv_obj_t *s_lbl_event = NULL;

static lv_obj_t *s_chart = NULL;
static lv_chart_series_t *s_ser_temp = NULL;
static lv_chart_series_t *s_ser_thresh = NULL;
static lv_obj_t *s_lbl_chart_range = NULL;
static lv_obj_t *s_lbl_chart_hdr = NULL;
static ui_time_axis_t *s_temp_axis = NULL;
static lv_obj_t *s_lbl_clock = NULL;        /* the date and time, between the buttons */

/* the temperature chart's spans (tap the chart for the next): minutes a point, points */
static const uint16_t TEMP_SPAN_PER_MIN[] = {
    10,
    5,
    1,
};
static const uint16_t TEMP_SPAN_PTS[] = {
    144,
    72,
    60,
};
static const char *TEMP_SPAN_NAME[] = {
    "24 H",
    "6 H",
    "1 H",
};
static size_t s_temp_span = 0;

static lv_obj_t *s_lbl_thresh = NULL;
static lv_obj_t *s_lbl_thresh_sub = NULL;

static lv_obj_t *s_btn_silence = NULL;
static lv_obj_t *s_lbl_silence = NULL;

static lv_obj_t *s_btn_page = NULL;        /* bottom middle: the battery page and back */
static lv_obj_t *s_icon_batt = NULL;
static lv_obj_t *s_icon_thermo = NULL;

static lv_obj_t *s_btn_unit = NULL;
static lv_obj_t *s_img_unit = NULL;
static lv_obj_t *s_lbl_unit = NULL;

/* Screen saver: after the saved idle time the backlight goes off and a black layer covers the
 * screen; a tap on it wakes the screen without reaching the button underneath. An alarm that is
 * active and not silenced, or any new alert, wakes it and keeps it on. */
static const char *TAG = "ui";
static lv_obj_t *s_saver_layer = NULL;
static bool s_saving = false;
static uint32_t s_seen_alert_count = 0;
/* Copies for the bench console's "pig show", written each refresh (LVGL task), read from the
   console task without the display lock */
static volatile bool s_status_saving = false;
static volatile uint32_t s_status_idle_ms = 0;

/* Settings screen: brightness, screen saver and units, each saved in NVS as it changes */
static const uint16_t SAVER_CHOICES_S[] = {
    60,
    120,
    300,
    600,
    0,
};
static const char *SAVER_MAP[] = {
    "1 min",
    "2 min",
    "5 min",
    "10 min",
    "Never",
    "",
};
static const uint32_t REALERT_CHOICES_S[] = {
    30,
    60,
    120,
    300,
    600,
    900,
    1200,
};
static const char *REALERT_MAP[] = {
    "30 s",
    "1 min",
    "2 min",
    "5 min",
    "\n",
    "10 min",
    "15 min",
    "20 min",
    "",
};
static const uint8_t BATT_CHOICES_PCT[] = {
    0,
    5,
    10,
    15,
    20,
    25,
    30,
    40,
};
static const char *BATT_MAP[] = {
    "Off",
    "5 %",
    "10 %",
    "15 %",
    "\n",
    "20 %",
    "25 %",
    "30 %",
    "40 %",
    "",
};
static const uint16_t BATTV_CHOICES_CV[] = {
    0,
    1150,
    1180,
    1200,
    1220,
    1240,
};
static const char *BATTV_MAP[] = {
    "Off",
    "11.5 V",
    "11.8 V",
    "\n",
    "12.0 V",
    "12.2 V",
    "12.4 V",
    "",
};
static const char *UNIT_MAP[] = {
    "°C",
    "°F",
    "",
};
static lv_obj_t *s_settings = NULL;
static lv_obj_t *s_slider_bright = NULL;
static lv_obj_t *s_lbl_bright = NULL;
static lv_obj_t *s_btnm_saver = NULL;
static lv_obj_t *s_btnm_unit = NULL;
static lv_obj_t *s_btnm_realert = NULL;
static lv_obj_t *s_btnm_batt = NULL;
static lv_obj_t *s_btnm_battv = NULL;
static lv_obj_t *s_lbl_batt_now = NULL;
static lv_obj_t *s_lbl_settings_note = NULL;

static void ui_refresh(lv_timer_t *timer);

static void settings_close(void)
{
    if (s_settings) {
        lv_obj_add_flag(s_settings, LV_OBJ_FLAG_HIDDEN);
    }
    ui_ntfy_show(false);
    ui_network_close();
    ui_time_close();
    ui_mirror_show(false);
    ui_kbd_close();
    ui_discover_show(false);
}

lv_obj_t *ui_main_nav_button(lv_obj_t *row, const char *symbol, const char *text, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(row);
    lv_obj_set_size(b, 213, 88);
    lv_obj_set_style_bg_color(b, COL_CARD, 0);
    lv_obj_set_style_border_color(b, COL_CARD_BORDER, 0);
    lv_obj_set_style_border_width(b, 2, 0);
    lv_obj_set_style_radius(b, 18, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    char buf[48];
    snprintf(buf, sizeof buf, "%s%s%s", symbol ? symbol : "", symbol ? "  " : "", text);
    lv_label_set_text(l, buf);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_22, 0);
    lv_obj_set_style_text_color(l, COL_TEXT, 0);
    lv_obj_center(l);
    return b;
}

static void saver_wake(const char *why)
{
    lv_display_trigger_activity(NULL);
    if (!s_saving) {
        return;
    }
    s_saving = false;
    lv_obj_add_flag(s_saver_layer, LV_OBJ_FLAG_HIDDEN);
    pigalarm_settings_t cfg;
    app_config_get(&cfg);
    esp_err_t err = bsp_display_brightness_set(cfg.brightness_pct);
    ESP_LOGI(TAG, "Screen on (%s); backlight %u%%: %s", why, (unsigned)cfg.brightness_pct, esp_err_to_name(err));
}

static void saver_sleep(uint16_t idle_s)
{
    s_saving = true;
    settings_close();
    lv_obj_remove_flag(s_saver_layer, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_saver_layer);
    esp_err_t err = bsp_display_backlight_off();
    ESP_LOGI(TAG, "Screen saver after %u s idle; backlight off: %s", (unsigned)idle_s, esp_err_to_name(err));
}

static void on_saver_tap(lv_event_t *e)
{
    (void)e;
    saver_wake("tap");
}

static void saver_tick(const pigalarm_settings_t *cfg, const alert_snapshot_t *snap)
{
    if (snap->alert_count != s_seen_alert_count) {
        s_seen_alert_count = snap->alert_count;
        settings_close();
        saver_wake("new alert");
    }
    if ((snap->state != ALERT_STATE_NORMAL || snap->batt_low) && !snap->silenced) {
        saver_wake("alarm active");
        return;
    }
    if (!s_saving && cfg->screensaver_s > 0 &&
        lv_display_get_inactive_time(NULL) >= (uint32_t)cfg->screensaver_s * 1000u) {
        saver_sleep(cfg->screensaver_s);
    }
}

void ui_main_screen_status(bool *saving, uint32_t *idle_ms)
{
    *saving = s_status_saving;
    *idle_ms = s_status_idle_ms;
}

static void bright_label(int32_t pct)
{
    char buf[16];
    snprintf(buf, sizeof(buf), "%d %%", (int)pct);
    lv_label_set_text(s_lbl_bright, buf);
}

static void on_bright_changed(lv_event_t *e)
{
    (void)e;
    int32_t v = lv_slider_get_value(s_slider_bright);
    bright_label(v);
    bsp_display_brightness_set((int)v);     /* live while dragging; saved on release */
}

static void on_bright_released(lv_event_t *e)
{
    (void)e;
    app_config_set_brightness_pct((uint8_t)lv_slider_get_value(s_slider_bright));
}

static void on_saver_choice(lv_event_t *e)
{
    (void)e;
    uint32_t i = lv_buttonmatrix_get_selected_button(s_btnm_saver);
    if (i < sizeof(SAVER_CHOICES_S) / sizeof(SAVER_CHOICES_S[0])) {
        app_config_set_screensaver_s(SAVER_CHOICES_S[i]);
    }
}

static void on_realert_choice(lv_event_t *e)
{
    (void)e;
    uint32_t i = lv_buttonmatrix_get_selected_button(s_btnm_realert);
    if (i < sizeof(REALERT_CHOICES_S) / sizeof(REALERT_CHOICES_S[0])) {
        app_config_set_realert_s(REALERT_CHOICES_S[i]);
        ui_refresh(NULL);
    }
}

static void on_batt_choice(lv_event_t *e)
{
    (void)e;
    uint32_t i = lv_buttonmatrix_get_selected_button(s_btnm_batt);
    if (i < sizeof(BATT_CHOICES_PCT) / sizeof(BATT_CHOICES_PCT[0])) {
        app_config_set_batt_low_pct(BATT_CHOICES_PCT[i]);
        ui_refresh(NULL);
    }
}

static void on_battv_choice(lv_event_t *e)
{
    (void)e;
    uint32_t i = lv_buttonmatrix_get_selected_button(s_btnm_battv);
    if (i < sizeof(BATTV_CHOICES_CV) / sizeof(BATTV_CHOICES_CV[0])) {
        app_config_set_batt_low_cv(BATTV_CHOICES_CV[i]);
        ui_refresh(NULL);
    }
}

/* the Settings screen's line under the battery alarm: what the battery said last */
static void batt_now_label(void)
{
    ble_bms_status_t b;
    ble_bms_get_status(&b);
    char buf[96];
    if (!b.enabled) {
        snprintf(buf, sizeof(buf), "No battery configured.");
    } else if (b.reads == 0) {
        snprintf(buf, sizeof(buf), "Repeater battery: no reading yet%s%s.", b.last_error[0] ? " - " : "",
                 b.last_error);
    } else {
        snprintf(buf, sizeof(buf), "Repeater battery: %u%%  %u.%02u V  %+.1f A  (%lu min ago)",
                 b.basic.soc_pct, b.basic.voltage_cv / 100u, b.basic.voltage_cv % 100u,
                 b.basic.current_ca / 100.0, (unsigned long)(b.age_s / 60u));
    }
    lv_label_set_text(s_lbl_batt_now, buf);
}

static void on_unit_choice(lv_event_t *e)
{
    (void)e;
    uint32_t i = lv_buttonmatrix_get_selected_button(s_btnm_unit);
    if (i <= 1) {
        app_config_set_unit_mode(i == 1 ? UNIT_MODE_FREEDOM : UNIT_MODE_MKS);
        ui_refresh(NULL);
    }
}

/* Bring the Settings screen's controls in line with the saved settings, then show it */
static void on_open_settings(lv_event_t *e)
{
    (void)e;
    pigalarm_settings_t cfg;
    app_config_get(&cfg);

    lv_slider_set_value(s_slider_bright, cfg.brightness_pct, LV_ANIM_OFF);
    bright_label(cfg.brightness_pct);

    size_t n = sizeof(SAVER_CHOICES_S) / sizeof(SAVER_CHOICES_S[0]);
    for (size_t i = 0; i < n; i++) {
        if (SAVER_CHOICES_S[i] == cfg.screensaver_s) {
            lv_buttonmatrix_set_button_ctrl(s_btnm_saver, i, LV_BUTTONMATRIX_CTRL_CHECKED);
        } else {
            lv_buttonmatrix_clear_button_ctrl(s_btnm_saver, i, LV_BUTTONMATRIX_CTRL_CHECKED);
        }
    }
    size_t nr = sizeof(REALERT_CHOICES_S) / sizeof(REALERT_CHOICES_S[0]);
    for (size_t i = 0; i < nr; i++) {
        if (REALERT_CHOICES_S[i] == cfg.realert_s) {
            lv_buttonmatrix_set_button_ctrl(s_btnm_realert, i, LV_BUTTONMATRIX_CTRL_CHECKED);
        } else {
            lv_buttonmatrix_clear_button_ctrl(s_btnm_realert, i, LV_BUTTONMATRIX_CTRL_CHECKED);
        }
    }
    size_t nb = sizeof(BATT_CHOICES_PCT) / sizeof(BATT_CHOICES_PCT[0]);
    for (size_t i = 0; i < nb; i++) {
        if (BATT_CHOICES_PCT[i] == cfg.batt_low_pct) {
            lv_buttonmatrix_set_button_ctrl(s_btnm_batt, i, LV_BUTTONMATRIX_CTRL_CHECKED);
        } else {
            lv_buttonmatrix_clear_button_ctrl(s_btnm_batt, i, LV_BUTTONMATRIX_CTRL_CHECKED);
        }
    }
    size_t nv = sizeof(BATTV_CHOICES_CV) / sizeof(BATTV_CHOICES_CV[0]);
    for (size_t i = 0; i < nv; i++) {
        if (BATTV_CHOICES_CV[i] == cfg.batt_low_cv) {
            lv_buttonmatrix_set_button_ctrl(s_btnm_battv, i, LV_BUTTONMATRIX_CTRL_CHECKED);
        } else {
            lv_buttonmatrix_clear_button_ctrl(s_btnm_battv, i, LV_BUTTONMATRIX_CTRL_CHECKED);
        }
    }
    batt_now_label();
    if (cfg.unit_mode == UNIT_MODE_FREEDOM) {
        lv_buttonmatrix_set_button_ctrl(s_btnm_unit, 1, LV_BUTTONMATRIX_CTRL_CHECKED);
        lv_buttonmatrix_clear_button_ctrl(s_btnm_unit, 0, LV_BUTTONMATRIX_CTRL_CHECKED);
    } else {
        lv_buttonmatrix_set_button_ctrl(s_btnm_unit, 0, LV_BUTTONMATRIX_CTRL_CHECKED);
        lv_buttonmatrix_clear_button_ctrl(s_btnm_unit, 1, LV_BUTTONMATRIX_CTRL_CHECKED);
    }

    char buf[128];
    snprintf(buf, sizeof(buf),
             "Settings are saved on the device as you change them\n"
             "and kept through restarts. Boot #%lu.",
             (unsigned long)cfg.boot_count);
    lv_label_set_text(s_lbl_settings_note, buf);

    lv_obj_scroll_to_y(s_settings, 0, LV_ANIM_OFF);
    lv_obj_remove_flag(s_settings, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_settings);
}

/* the bottom middle button (or the battery badge): the battery page, and back to temperature */
static void show_battery_page(bool show)
{
    ui_battery_show(show);
    if (show) {
        lv_obj_add_flag(s_icon_batt, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_icon_thermo, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(s_icon_batt, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_icon_thermo, LV_OBJ_FLAG_HIDDEN);
    }
    ui_refresh(NULL);
}

static void on_toggle_page(lv_event_t *e)
{
    (void)e;
    show_battery_page(!ui_battery_shown());
}

static void on_badge_batt(lv_event_t *e)
{
    (void)e;
    show_battery_page(true);
}

static void on_close_settings(lv_event_t *e)
{
    (void)e;
    settings_close();
}

static float display_temp(float temp_c, pigalarm_unit_mode_t mode)
{
    return (mode == UNIT_MODE_FREEDOM) ? c_to_f(temp_c) : temp_c;
}

static const char *unit_suffix(pigalarm_unit_mode_t mode)
{
    return (mode == UNIT_MODE_FREEDOM) ? "°F" : "°C";
}

static lv_obj_t *create_card(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_pos(card, x, y);
    lv_obj_set_size(card, w, h);
    lv_obj_set_style_bg_color(card, COL_CARD, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, COL_CARD_BORDER, 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_radius(card, 18, 0);
    lv_obj_set_style_pad_all(card, 18, 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    return card;
}

static lv_obj_t *create_badge(lv_obj_t *parent, const char *text)
{
    lv_obj_t *pill = lv_obj_create(parent);
    lv_obj_set_size(pill, LV_SIZE_CONTENT, 40);
    lv_obj_set_style_radius(pill, 20, 0);
    lv_obj_set_style_bg_color(pill, COL_BTN_DARK, 0);
    lv_obj_set_style_border_width(pill, 0, 0);
    lv_obj_set_style_pad_hor(pill, 16, 0);
    lv_obj_set_style_pad_ver(pill, 8, 0);
    lv_obj_remove_flag(pill, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *lbl = lv_label_create(pill);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_color(lbl, COL_TEXT, 0);
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_16, 0);
    lv_obj_center(lbl);
    return pill;
}

static void set_badge_status(lv_obj_t *badge, bool ok, lv_color_t fail_color)
{
    lv_obj_set_style_bg_color(badge, ok ? COL_OK : fail_color, 0);
}

/* Next threshold one step down (dir -1) or up (+1): whole degrees F when showing F, otherwise
 * the next multiple of 0.5 C. Stored in tenths of a degree C either way. */
static int32_t thresh_step(const pigalarm_settings_t *cfg, int dir)
{
    if (cfg->unit_mode == UNIT_MODE_FREEDOM) {
        long f = lroundf(c_to_f(decic_to_c(cfg->threshold_decic))) + dir;
        return (int32_t)lroundf(f_to_c((float)f) * 10.0f);
    }
    int32_t t = cfg->threshold_decic;
    int32_t below = (t >= 0) ? (t / 5) * 5 : -(((-t) + 4) / 5) * 5;    /* floor to a multiple of 5 */
    if (dir > 0) {
        return below + 5;
    }
    return (below == t) ? t - 5 : below;
}

static void on_thresh_minus(lv_event_t *e)
{
    (void)e;
    pigalarm_settings_t cfg;
    app_config_get(&cfg);
    app_config_set_threshold_decic(thresh_step(&cfg, -1));
    ui_refresh(NULL);
}

static void on_thresh_plus(lv_event_t *e)
{
    (void)e;
    pigalarm_settings_t cfg;
    app_config_get(&cfg);
    app_config_set_threshold_decic(thresh_step(&cfg, +1));
    ui_refresh(NULL);
}

static void on_test_alert(lv_event_t *e)
{
    (void)e;
    alert_manager_trigger_test();
    ui_refresh(NULL);
}

static void on_toggle_silence(lv_event_t *e)
{
    (void)e;
    alert_manager_toggle_silence();
    ui_refresh(NULL);
}

static void on_toggle_unit(lv_event_t *e)
{
    (void)e;
    pigalarm_settings_t cfg;
    app_config_get(&cfg);
    pigalarm_unit_mode_t next = (cfg.unit_mode == UNIT_MODE_MKS)
                                    ? UNIT_MODE_FREEDOM
                                    : UNIT_MODE_MKS;
    app_config_set_unit_mode(next);
    ui_refresh(NULL);
}

static void temp_span_label(void)
{
    lv_label_set_text_fmt(s_lbl_chart_hdr, "TEMPERATURE, LAST %s  (tap: %s)", TEMP_SPAN_NAME[s_temp_span],
                          TEMP_SPAN_NAME[(s_temp_span + 1) % (sizeof(TEMP_SPAN_PTS) / sizeof(TEMP_SPAN_PTS[0]))]);
}

/* a tap on the temperature chart: the next span (24 h, 6 h, 1 h) */
static void on_temp_span(lv_event_t *e)
{
    (void)e;
    s_temp_span = (s_temp_span + 1) % (sizeof(TEMP_SPAN_PTS) / sizeof(TEMP_SPAN_PTS[0]));
    temp_span_label();
    ui_refresh(NULL);
}

static void on_clock(lv_event_t *e)
{
    (void)e;
    ui_time_open();
}

static void on_badge_wifi(lv_event_t *e)
{
    (void)e;
    ui_network_open();
}

static void ui_refresh(lv_timer_t *timer)
{
    (void)timer;

    pigalarm_settings_t cfg;
    app_config_get(&cfg);

    alert_snapshot_t snap;
    alert_manager_get_snapshot(&snap);

    if (s_saver_layer) {
        saver_tick(&cfg, &snap);
        s_status_saving = s_saving;
        s_status_idle_ms = lv_display_get_inactive_time(NULL);
    }

    const pigalarm_unit_mode_t mode = cfg.unit_mode;
    const char *u = unit_suffix(mode);
    const float thresh_c = decic_to_c(cfg.threshold_decic);
    const float clear_c = decic_to_c(cfg.threshold_decic + cfg.hysteresis_decic);

    /* Status bar badges */
    set_badge_status(s_badge_wifi, wifi_manager_is_connected(), wifi_manager_is_enabled() ? COL_ALARM : COL_BTN_DARK);
    if (s_lbl_clock) {
        char clock[16], date[32];
        net_time_format_clock(clock, sizeof clock);
        net_time_format_date(date, sizeof date);
        if (date[0]) {
            lv_label_set_text_fmt(s_lbl_clock, "%s   %s", date, clock);
            lv_obj_set_style_text_color(s_lbl_clock, COL_TEXT, 0);
        } else {
            lv_label_set_text(s_lbl_clock, "Clock not set: tap to set up");
            lv_obj_set_style_text_color(s_lbl_clock, COL_MUTED, 0);
        }
    }
    set_badge_status(s_badge_ble, ble_nus_client_is_ready(), COL_BTN_DARK);
    set_badge_status(s_badge_bme, snap.last_reading.valid, COL_ALARM);
    {
        char bb[16];
        lv_obj_t *bl = lv_obj_get_child(s_badge_batt, 0);
        if (snap.batt_soc >= 0) {
            snprintf(bb, sizeof(bb), "%u.%uV %d%%", snap.batt_cv / 100u, (snap.batt_cv % 100u) / 10u,
                     (int)snap.batt_soc);
            lv_obj_set_style_bg_color(s_badge_batt, snap.batt_low ? COL_ALARM : COL_OK, 0);
        } else {
            snprintf(bb, sizeof(bb), "BATT --");
            lv_obj_set_style_bg_color(s_badge_batt, snap.batt_low ? COL_ALARM : COL_BTN_DARK, 0);
        }
        lv_label_set_text(bl, bb);
    }
    if (s_settings && !lv_obj_has_flag(s_settings, LV_OBJ_FLAG_HIDDEN)) {
        batt_now_label();
    }
    if (s_icon_batt) {
        ui_battery_icon_set(s_icon_batt, snap.batt_soc, snap.batt_low);
    }
    ui_battery_refresh(&cfg, &snap);
    ui_discover_refresh();

    /* Temperature hero card state styling */
    if (snap.state == ALERT_STATE_LOW_TEMP) {
        lv_obj_set_style_border_color(s_card_temp, COL_ALARM, 0);
        lv_label_set_text(s_lbl_state, snap.silenced ? "LOW TEMP (SILENCED)" : "LOW TEMP ALARM");
        lv_obj_set_style_text_color(s_lbl_state, COL_ALARM, 0);
        lv_obj_set_style_text_color(s_lbl_temp, COL_ALARM, 0);
    } else if (snap.state == ALERT_STATE_SENSOR_FAULT) {
        lv_obj_set_style_border_color(s_card_temp, COL_WARN, 0);
        lv_label_set_text(s_lbl_state, snap.silenced ? "BME280 LOST (SILENCED)" : "BME280 SENSOR LOST");
        lv_obj_set_style_text_color(s_lbl_state, COL_WARN, 0);
        lv_obj_set_style_text_color(s_lbl_temp, COL_WARN, 0);
    } else {
        lv_obj_set_style_border_color(s_card_temp, COL_CARD_BORDER, 0);
        lv_label_set_text(s_lbl_state, "MONITORING");
        lv_obj_set_style_text_color(s_lbl_state, COL_OK, 0);
        lv_obj_set_style_text_color(s_lbl_temp, COL_TEXT, 0);
    }

    char buf[96];
    if (snap.last_reading.valid) {
        float disp_t = display_temp(snap.last_reading.temperature_c, mode);
        snprintf(buf, sizeof(buf), "%.1f %s", disp_t, u);
        lv_label_set_text(s_lbl_temp, buf);

        if (mode == UNIT_MODE_FREEDOM) {
            float press_inhg = snap.last_reading.pressure_pa / 3386.389f;
            if (isnan(snap.last_reading.humidity_rh)) {
                snprintf(buf, sizeof(buf), "%.2f inHg", press_inhg);
            } else {
                snprintf(buf, sizeof(buf), "RH %.0f%%   |   %.2f inHg",
                         snap.last_reading.humidity_rh, press_inhg);
            }
        } else {
            float press_hpa = snap.last_reading.pressure_pa / 100.0f;
            if (isnan(snap.last_reading.humidity_rh)) {
                snprintf(buf, sizeof(buf), "%.1f hPa", press_hpa);
            } else {
                snprintf(buf, sizeof(buf), "RH %.0f%%   |   %.1f hPa",
                         snap.last_reading.humidity_rh, press_hpa);
            }
        }
        lv_label_set_text(s_lbl_env, buf);
    } else {
        snprintf(buf, sizeof(buf), "--- %s", u);
        lv_label_set_text(s_lbl_temp, buf);
        snprintf(buf, sizeof(buf), "Sensor offline (misses: %lu)",
                 (unsigned long)snap.last_reading.consecutive_errors);
        lv_label_set_text(s_lbl_env, buf);
    }

    lv_label_set_text(s_lbl_event, snap.last_event_msg);

    /* Threshold card */
    if (mode == UNIT_MODE_FREEDOM) {
        snprintf(buf, sizeof(buf), "%ld %s", lroundf(c_to_f(thresh_c)), u);
    } else {
        snprintf(buf, sizeof(buf), "%.1f %s", thresh_c, u);
    }
    lv_label_set_text(s_lbl_thresh, buf);
    if (cfg.realert_s % 60 == 0) {
        snprintf(buf, sizeof(buf), "Clears at %.1f %s  |  Repeats every %lu min",
                 display_temp(clear_c, mode), u, (unsigned long)(cfg.realert_s / 60));
    } else {
        snprintf(buf, sizeof(buf), "Clears at %.1f %s  |  Repeats every %lu s",
                 display_temp(clear_c, mode), u, (unsigned long)cfg.realert_s);
    }
    lv_label_set_text(s_lbl_thresh_sub, buf);

    /* Silence button state */
    if (snap.state != ALERT_STATE_NORMAL || snap.batt_low) {
        lv_obj_set_style_bg_color(s_btn_silence, snap.silenced ? COL_WARN : COL_ALARM, 0);
        lv_label_set_text(s_lbl_silence, snap.silenced ? "UNSILENCE" : "SILENCE ALARM");
    } else {
        lv_obj_set_style_bg_color(s_btn_silence, COL_BTN_DARK, 0);
        lv_label_set_text(s_lbl_silence, "SILENCE");
    }

    /* Lower-left Eagle / Globe unit toggle button:
     * - When displaying MKS (°C), show the Eagle icon to press for Freedom Units (°F).
     * - When displaying Freedom Units (°F), show the Globe icon to press to return to °C.
     */
    if (mode == UNIT_MODE_MKS) {
        lv_image_set_src(s_img_unit, &ui_icon_eagle);
        lv_obj_set_style_image_recolor(s_img_unit, lv_color_hex(0xFBBF24), 0);
        lv_label_set_text(s_lbl_unit, "°F");
    } else {
        lv_image_set_src(s_img_unit, &ui_icon_globe);
        lv_obj_set_style_image_recolor(s_img_unit, COL_ACCENT, 0);
        lv_label_set_text(s_lbl_unit, "°C");
    }

    /* Update trend chart: one-minute averages (trend_log.h) in points of per minutes, newest at
     * the right, values scaled by 10 for 0.1 degree precision */
    static int16_t mins[1440];
    const size_t per = TEMP_SPAN_PER_MIN[s_temp_span];
    const size_t pts = TEMP_SPAN_PTS[s_temp_span];
    size_t n = trend_log_get(TREND_TEMP, mins, pts * per, NULL, NULL);
    static int32_t pt_v[144];
    bool any = false;
    for (size_t p = 0; p < pts; p++) {
        size_t from_end = (pts - 1 - p) * per;
        pt_v[p] = LV_CHART_POINT_NONE;
        if (from_end >= n) {
            continue;
        }
        size_t e = n - from_end, b = e > per ? e - per : 0;
        int32_t sum = 0, cnt = 0;
        for (size_t i = b; i < e; i++) {
            if (mins[i] != TREND_LOG_NONE) {
                sum += mins[i];
                cnt++;
            }
        }
        if (cnt) {
            pt_v[p] = (int32_t)lroundf(display_temp((float)sum / (float)cnt / 100.0f, mode) * 10.0f);
            any = true;
        }
    }

    float disp_thresh = display_temp(thresh_c, mode);
    float min_v = disp_thresh - 3.0f;
    float max_v = disp_thresh + 8.0f;
    for (size_t p = 0; p < pts && any; p++) {
        if (pt_v[p] == LV_CHART_POINT_NONE) {
            continue;
        }
        float v = (float)pt_v[p] / 10.0f;
        if (v - 1.5f < min_v) {
            min_v = v - 1.5f;
        }
        if (v + 1.5f > max_v) {
            max_v = v + 1.5f;
        }
    }

    int32_t y_min = (int32_t)floorf(min_v * 10.0f);
    int32_t y_max = (int32_t)ceilf(max_v * 10.0f);
    if (y_max <= y_min + 10) {
        y_max = y_min + 10;
    }

    lv_chart_set_point_count(s_chart, (uint32_t)pts);
    lv_chart_set_axis_range(s_chart, LV_CHART_AXIS_PRIMARY_Y, y_min, y_max);

    int32_t thresh_pt = (int32_t)lroundf(disp_thresh * 10.0f);
    for (size_t i = 0; i < pts; i++) {
        lv_chart_set_value_by_id(s_chart, s_ser_thresh, (uint32_t)i, thresh_pt);
        lv_chart_set_value_by_id(s_chart, s_ser_temp, (uint32_t)i, pt_v[i]);
    }
    lv_chart_refresh(s_chart);
    ui_time_axis_update(s_temp_axis, (uint32_t)((pts - 1) * per * 60));

    snprintf(buf, sizeof(buf), "%.0f..%.0f %s", min_v, max_v, u);
    lv_label_set_text(s_lbl_chart_range, buf);
}

static lv_obj_t *create_card_title(lv_obj_t *card, const char *text)
{
    lv_obj_t *lbl = lv_label_create(card);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(lbl, COL_MUTED, 0);
    lv_obj_align(lbl, LV_ALIGN_TOP_LEFT, 0, 0);
    return lbl;
}

static lv_obj_t *create_choice(lv_obj_t *card, const char **map, int32_t h, lv_event_cb_t cb)
{
    lv_obj_t *m = lv_buttonmatrix_create(card);
    lv_buttonmatrix_set_map(m, map);
    lv_buttonmatrix_set_button_ctrl_all(m, LV_BUTTONMATRIX_CTRL_CHECKABLE);
    lv_buttonmatrix_set_one_checked(m, true);
    lv_obj_set_size(m, 632, h);
    lv_obj_set_style_pad_row(m, 10, 0);
    lv_obj_align(m, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_opa(m, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(m, 0, 0);
    lv_obj_set_style_pad_all(m, 0, 0);
    lv_obj_set_style_pad_column(m, 10, 0);
    lv_obj_set_style_text_font(m, &lv_font_montserrat_24, LV_PART_ITEMS);
    lv_obj_set_style_text_color(m, COL_TEXT, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(m, COL_BTN_DARK, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(m, COL_BTN, LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_radius(m, 14, LV_PART_ITEMS);
    lv_obj_add_event_cb(m, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return m;
}

/* The Settings screen: a full-screen panel over the dashboard, hidden until SETTINGS is tapped */
static void settings_create(lv_obj_t *scr)
{
    s_settings = lv_obj_create(scr);
    lv_obj_remove_style_all(s_settings);
    lv_obj_set_size(s_settings, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_settings, COL_BG, 0);
    lv_obj_set_style_bg_opa(s_settings, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_settings, LV_OBJ_FLAG_CLICKABLE);    /* taps don't fall through */
    lv_obj_set_scroll_dir(s_settings, LV_DIR_VER);          /* (taller than the screen: swipe up) */
    lv_obj_add_flag(s_settings, LV_OBJ_FLAG_HIDDEN);
    /* the cards stack top to bottom in the order they are made (their own x, y are not used) */
    lv_obj_set_flex_flow(s_settings, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_settings, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_settings, 20, 0);
    lv_obj_set_style_pad_bottom(s_settings, 40, 0);

    lv_obj_t *title = lv_label_create(s_settings);
    lv_label_set_text(title, LV_SYMBOL_SETTINGS "  SETTINGS");
    lv_obj_set_style_text_color(title, COL_TEXT, 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_28, 0);
    lv_obj_add_flag(title, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_set_pos(title, 24, 36);

    lv_obj_t *btn_done = lv_button_create(s_settings);
    lv_obj_add_flag(btn_done, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_set_size(btn_done, 180, 72);
    lv_obj_align(btn_done, LV_ALIGN_TOP_RIGHT, -24, 20);
    lv_obj_set_style_bg_color(btn_done, COL_BTN, 0);
    lv_obj_set_style_radius(btn_done, 16, 0);
    lv_obj_add_event_cb(btn_done, on_close_settings, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lbl_done = lv_label_create(btn_done);
    lv_label_set_text(lbl_done, "DONE");
    lv_obj_set_style_text_font(lbl_done, &lv_font_montserrat_24, 0);
    lv_obj_center(lbl_done);

    lv_obj_t *spacer = lv_obj_create(s_settings);         /* (the header's room) */
    lv_obj_remove_style_all(spacer);
    lv_obj_set_size(spacer, 10, 80);

    /* The pages behind Settings, one button each (from their own files) */
    lv_obj_t *nav = lv_obj_create(s_settings);
    lv_obj_remove_style_all(nav);
    lv_obj_set_size(nav, 672, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(nav, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_column(nav, 16, 0);
    lv_obj_set_style_pad_row(nav, 16, 0);
    lv_obj_remove_flag(nav, LV_OBJ_FLAG_SCROLLABLE);
    ui_network_add_button(nav);
    ui_time_add_button(nav);
    ui_ntfy_add_button(nav);
    ui_mirror_add_button(nav);

    /* Brightness */
    lv_obj_t *card_b = create_card(s_settings, 24, 120, 672, 200);
    create_card_title(card_b, "SCREEN BRIGHTNESS");
    s_lbl_bright = lv_label_create(card_b);
    lv_label_set_text(s_lbl_bright, "");
    lv_obj_set_style_text_font(s_lbl_bright, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_lbl_bright, COL_TEXT, 0);
    lv_obj_align(s_lbl_bright, LV_ALIGN_TOP_RIGHT, 0, -4);
    s_slider_bright = lv_slider_create(card_b);
    lv_slider_set_range(s_slider_bright, PIGALARM_BRIGHTNESS_MIN_PCT, PIGALARM_BRIGHTNESS_MAX_PCT);
    lv_obj_set_size(s_slider_bright, 580, 28);
    lv_obj_align(s_slider_bright, LV_ALIGN_BOTTOM_MID, 0, -30);
    lv_obj_set_style_bg_color(s_slider_bright, COL_BTN_DARK, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_slider_bright, COL_ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_slider_bright, COL_TEXT, LV_PART_KNOB);
    lv_obj_set_style_pad_all(s_slider_bright, 12, LV_PART_KNOB);
    lv_obj_add_event_cb(s_slider_bright, on_bright_changed, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_slider_bright, on_bright_released, LV_EVENT_RELEASED, NULL);

    /* Screen saver */
    lv_obj_t *card_s = create_card(s_settings, 24, 340, 672, 250);
    create_card_title(card_s, "SCREEN SAVER");
    lv_obj_t *sub = lv_label_create(card_s);
    lv_label_set_text(sub, "Screen off when idle. Tap to wake; alarms wake it too.");
    lv_obj_set_style_text_font(sub, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(sub, COL_MUTED, 0);
    lv_obj_align(sub, LV_ALIGN_TOP_LEFT, 0, 36);
    s_btnm_saver = create_choice(card_s, SAVER_MAP, 100, on_saver_choice);

    /* Units */
    lv_obj_t *card_u = create_card(s_settings, 24, 610, 672, 200);
    create_card_title(card_u, "TEMPERATURE UNITS");
    s_btnm_unit = create_choice(card_u, UNIT_MAP, 100, on_unit_choice);

    /* Alarm repeat */
    lv_obj_t *card_r = create_card(s_settings, 24, 830, 672, 300);
    create_card_title(card_r, "REPEAT ALARM EVERY");
    lv_obj_t *sub_r = lv_label_create(card_r);
    lv_label_set_text(sub_r, "While an alarm lasts and isn't silenced: radio and ntfy.");
    lv_obj_set_style_text_font(sub_r, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(sub_r, COL_MUTED, 0);
    lv_obj_align(sub_r, LV_ALIGN_TOP_LEFT, 0, 36);
    s_btnm_realert = create_choice(card_r, REALERT_MAP, 170, on_realert_choice);

    /* Repeater battery alarm */
    lv_obj_t *card_bt = create_card(s_settings, 24, 1150, 672, 340);
    create_card_title(card_bt, "REPEATER BATTERY ALARM: CHARGE");
    s_lbl_batt_now = lv_label_create(card_bt);
    lv_label_set_text(s_lbl_batt_now, "");
    lv_obj_set_style_text_font(s_lbl_batt_now, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(s_lbl_batt_now, COL_ACCENT, 0);
    lv_obj_align(s_lbl_batt_now, LV_ALIGN_TOP_LEFT, 0, 36);
    lv_obj_t *sub_bt = lv_label_create(card_bt);
    lv_label_set_text(sub_bt, "BATT LOW at or below the BMS's charge (it can drift).");
    lv_obj_set_style_text_font(sub_bt, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(sub_bt, COL_MUTED, 0);
    lv_obj_align(sub_bt, LV_ALIGN_TOP_LEFT, 0, 66);
    s_btnm_batt = create_choice(card_bt, BATT_MAP, 170, on_batt_choice);
    lv_obj_align(ui_discover_add_button(card_bt, 150, 56), LV_ALIGN_TOP_RIGHT, 0, -10);

    lv_obj_t *card_bv = create_card(s_settings, 24, 1510, 672, 300);
    create_card_title(card_bv, "REPEATER BATTERY ALARM: VOLTAGE");
    lv_obj_t *sub_bv = lv_label_create(card_bv);
    lv_label_set_text(sub_bv, "BATT LOW at or below this pack voltage (12.0 V = 3.0 V a cell).");
    lv_obj_set_style_text_font(sub_bv, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(sub_bv, COL_MUTED, 0);
    lv_obj_align(sub_bv, LV_ALIGN_TOP_LEFT, 0, 36);
    s_btnm_battv = create_choice(card_bv, BATTV_MAP, 170, on_battv_choice);

    s_lbl_settings_note = lv_label_create(s_settings);
    lv_label_set_text(s_lbl_settings_note, "");
    lv_obj_set_style_text_font(s_lbl_settings_note, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(s_lbl_settings_note, COL_MUTED, 0);
    lv_obj_set_style_text_align(s_lbl_settings_note, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(s_lbl_settings_note, 672);
}

void ui_main_init(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, COL_BG, 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* ---- Top Status Bar (720 px wide) ---- */
    lv_obj_t *lbl_title = lv_label_create(scr);
    lv_label_set_text(lbl_title, "PIGALARM");
    lv_obj_set_style_text_color(lbl_title, COL_TEXT, 0);
    lv_obj_set_style_text_font(lbl_title, &lv_font_montserrat_28, 0);
    lv_obj_set_pos(lbl_title, 24, 24);

    lv_obj_t *badge_row = lv_obj_create(scr);
    lv_obj_set_pos(badge_row, 220, 18);
    lv_obj_set_size(badge_row, 476, 48);
    lv_obj_set_style_bg_opa(badge_row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(badge_row, 0, 0);
    lv_obj_set_style_pad_all(badge_row, 0, 0);
    lv_obj_set_flex_flow(badge_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(badge_row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(badge_row, 10, 0);
    lv_obj_remove_flag(badge_row, LV_OBJ_FLAG_SCROLLABLE);

    s_badge_wifi = create_badge(badge_row, "Wi-Fi");
    lv_obj_add_flag(s_badge_wifi, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_badge_wifi, on_badge_wifi, LV_EVENT_CLICKED, NULL);
    s_badge_ble = create_badge(badge_row, "BLE HT");
    s_badge_bme = create_badge(badge_row, "BME280");
    s_badge_batt = create_badge(badge_row, "BATT --");
    lv_obj_add_flag(s_badge_batt, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_badge_batt, on_badge_batt, LV_EVENT_CLICKED, NULL);

    /* ---- Temperature Hero Card ---- */
    s_card_temp = create_card(scr, 24, 88, 672, 290);

    s_lbl_state = lv_label_create(s_card_temp);
    lv_label_set_text(s_lbl_state, "MONITORING");
    lv_obj_set_style_text_font(s_lbl_state, &lv_font_montserrat_22, 0);
    lv_obj_set_style_text_color(s_lbl_state, COL_OK, 0);
    lv_obj_align(s_lbl_state, LV_ALIGN_TOP_MID, 0, 4);

    s_lbl_temp = lv_label_create(s_card_temp);
    lv_label_set_text(s_lbl_temp, "--- °C");
    lv_obj_set_style_text_font(s_lbl_temp, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(s_lbl_temp, COL_TEXT, 0);
    lv_obj_align(s_lbl_temp, LV_ALIGN_CENTER, 0, -14);

    s_lbl_env = lv_label_create(s_card_temp);
    lv_label_set_text(s_lbl_env, "Waiting for BME280...");
    lv_obj_set_style_text_font(s_lbl_env, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(s_lbl_env, COL_MUTED, 0);
    lv_obj_align(s_lbl_env, LV_ALIGN_BOTTOM_MID, 0, -44);

    s_lbl_event = lv_label_create(s_card_temp);
    lv_label_set_text(s_lbl_event, "System monitoring");
    lv_obj_set_style_text_font(s_lbl_event, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(s_lbl_event, COL_ACCENT, 0);
    lv_obj_align(s_lbl_event, LV_ALIGN_BOTTOM_MID, 0, -4);

    /* ---- Trend Chart Card ---- */
    lv_obj_t *card_chart = create_card(scr, 24, 398, 672, 340);

    s_lbl_chart_hdr = lv_label_create(card_chart);
    lv_obj_set_style_text_font(s_lbl_chart_hdr, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(s_lbl_chart_hdr, COL_MUTED, 0);
    lv_obj_align(s_lbl_chart_hdr, LV_ALIGN_TOP_LEFT, 0, 0);
    temp_span_label();

    s_lbl_chart_range = lv_label_create(card_chart);
    lv_label_set_text(s_lbl_chart_range, "");
    lv_obj_set_style_text_font(s_lbl_chart_range, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(s_lbl_chart_range, COL_ACCENT, 0);
    lv_obj_align(s_lbl_chart_range, LV_ALIGN_TOP_RIGHT, 0, 0);

    s_chart = lv_chart_create(card_chart);
    lv_obj_set_size(s_chart, 632, 220);
    lv_obj_align(s_chart, LV_ALIGN_TOP_MID, 0, 32);
    lv_chart_set_type(s_chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(s_chart, TEMP_SPAN_PTS[s_temp_span]);
    lv_chart_set_div_line_count(s_chart, 4, 6);
    lv_obj_add_flag(s_chart, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_chart, on_temp_span, LV_EVENT_CLICKED, NULL);
    lv_obj_set_style_bg_color(s_chart, COL_BG, 0);
    lv_obj_set_style_border_color(s_chart, COL_CARD_BORDER, 0);
    lv_obj_set_style_line_color(s_chart, lv_color_hex(0x1E293B), LV_PART_MAIN);
    lv_obj_set_style_size(s_chart, 0, 0, LV_PART_INDICATOR);
    lv_obj_set_style_line_width(s_chart, 3, LV_PART_ITEMS);

    s_ser_thresh = lv_chart_add_series(s_chart, COL_ALARM, LV_CHART_AXIS_PRIMARY_Y);
    s_ser_temp = lv_chart_add_series(s_chart, COL_ACCENT, LV_CHART_AXIS_PRIMARY_Y);
    s_temp_axis = ui_time_axis_create(card_chart, s_chart, 44);

    /* ---- Threshold Control Card ---- */
    lv_obj_t *card_thresh = create_card(scr, 24, 758, 672, 210);

    lv_obj_t *lbl_th_hdr = lv_label_create(card_thresh);
    lv_label_set_text(lbl_th_hdr, "ALERT THRESHOLD");
    lv_obj_set_style_text_font(lbl_th_hdr, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(lbl_th_hdr, COL_MUTED, 0);
    lv_obj_align(lbl_th_hdr, LV_ALIGN_TOP_MID, 0, 0);

    lv_obj_t *btn_minus = lv_button_create(card_thresh);
    lv_obj_set_size(btn_minus, 130, 86);
    lv_obj_align(btn_minus, LV_ALIGN_LEFT_MID, 16, 4);
    lv_obj_set_style_bg_color(btn_minus, COL_BTN_DARK, 0);
    lv_obj_set_style_radius(btn_minus, 16, 0);
    lv_obj_add_event_cb(btn_minus, on_thresh_minus, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lbl_m = lv_label_create(btn_minus);
    lv_label_set_text(lbl_m, "-");
    lv_obj_set_style_text_font(lbl_m, &lv_font_montserrat_48, 0);
    lv_obj_center(lbl_m);

    lv_obj_t *btn_plus = lv_button_create(card_thresh);
    lv_obj_set_size(btn_plus, 130, 86);
    lv_obj_align(btn_plus, LV_ALIGN_RIGHT_MID, -16, 4);
    lv_obj_set_style_bg_color(btn_plus, COL_BTN_DARK, 0);
    lv_obj_set_style_radius(btn_plus, 16, 0);
    lv_obj_add_event_cb(btn_plus, on_thresh_plus, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lbl_p = lv_label_create(btn_plus);
    lv_label_set_text(lbl_p, "+");
    lv_obj_set_style_text_font(lbl_p, &lv_font_montserrat_48, 0);
    lv_obj_center(lbl_p);

    s_lbl_thresh = lv_label_create(card_thresh);
    lv_label_set_text(s_lbl_thresh, "");
    lv_obj_set_style_text_font(s_lbl_thresh, &lv_font_montserrat_36, 0);
    lv_obj_set_style_text_color(s_lbl_thresh, COL_TEXT, 0);
    lv_obj_align(s_lbl_thresh, LV_ALIGN_CENTER, 0, 4);

    s_lbl_thresh_sub = lv_label_create(card_thresh);
    lv_label_set_text(s_lbl_thresh_sub, "");
    lv_obj_set_style_text_font(s_lbl_thresh_sub, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_lbl_thresh_sub, COL_MUTED, 0);
    lv_obj_align(s_lbl_thresh_sub, LV_ALIGN_BOTTOM_MID, 0, 2);

    /* ---- Action Buttons Row ---- */
    lv_obj_t *btn_test = lv_button_create(scr);
    lv_obj_set_pos(btn_test, 24, 990);
    lv_obj_set_size(btn_test, 324, 92);
    lv_obj_set_style_bg_color(btn_test, COL_BTN, 0);
    lv_obj_set_style_radius(btn_test, 16, 0);
    lv_obj_add_event_cb(btn_test, on_test_alert, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lbl_test = lv_label_create(btn_test);
    lv_label_set_text(lbl_test, "TEST ALERT");
    lv_obj_set_style_text_font(lbl_test, &lv_font_montserrat_24, 0);
    lv_obj_center(lbl_test);

    s_btn_silence = lv_button_create(scr);
    lv_obj_set_pos(s_btn_silence, 372, 990);
    lv_obj_set_size(s_btn_silence, 324, 92);
    lv_obj_set_style_bg_color(s_btn_silence, COL_BTN_DARK, 0);
    lv_obj_set_style_radius(s_btn_silence, 16, 0);
    lv_obj_add_event_cb(s_btn_silence, on_toggle_silence, LV_EVENT_CLICKED, NULL);
    s_lbl_silence = lv_label_create(s_btn_silence);
    lv_label_set_text(s_lbl_silence, "SILENCE");
    lv_obj_set_style_text_font(s_lbl_silence, &lv_font_montserrat_24, 0);
    lv_obj_center(s_lbl_silence);

    /* ---- The date and time, between the buttons (tap: the Date & Time page) ---- */
    s_lbl_clock = lv_label_create(scr);
    lv_label_set_text(s_lbl_clock, "");
    lv_obj_set_style_text_font(s_lbl_clock, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_lbl_clock, COL_TEXT, 0);
    lv_obj_set_style_pad_all(s_lbl_clock, 12, 0);
    lv_obj_align(s_lbl_clock, LV_ALIGN_TOP_MID, 0, 1096);
    lv_obj_add_flag(s_lbl_clock, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_lbl_clock, on_clock, LV_EVENT_CLICKED, NULL);

    /* ---- The battery page: over everything above the bottom row of buttons ---- */
    ui_battery_create(scr, 1160);

    /* ---- Bottom Middle: battery icon (to the battery page) / thermometer (back) ---- */
    s_btn_page = lv_button_create(scr);
    lv_obj_set_size(s_btn_page, 248, 80);
    lv_obj_set_pos(s_btn_page, 196, 1280 - 24 - 80);
    lv_obj_set_style_bg_color(s_btn_page, COL_CARD, 0);
    lv_obj_set_style_border_color(s_btn_page, COL_CARD_BORDER, 0);
    lv_obj_set_style_border_width(s_btn_page, 2, 0);
    lv_obj_set_style_radius(s_btn_page, 18, 0);
    lv_obj_remove_flag(s_btn_page, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_btn_page, on_toggle_page, LV_EVENT_CLICKED, NULL);
    s_icon_batt = ui_battery_icon_create(s_btn_page);
    lv_obj_center(s_icon_batt);
    s_icon_thermo = ui_thermo_icon_create(s_btn_page);
    lv_obj_center(s_icon_thermo);
    lv_obj_add_flag(s_icon_thermo, LV_OBJ_FLAG_HIDDEN);

    /* ---- Lower-Left Eagle / Globe Unit Toggle Button ---- */
    s_btn_unit = lv_button_create(scr);
    lv_obj_set_size(s_btn_unit, 152, 80);
    lv_obj_align(s_btn_unit, LV_ALIGN_BOTTOM_LEFT, 24, -24);
    lv_obj_set_style_bg_color(s_btn_unit, COL_CARD, 0);
    lv_obj_set_style_border_color(s_btn_unit, COL_CARD_BORDER, 0);
    lv_obj_set_style_border_width(s_btn_unit, 2, 0);
    lv_obj_set_style_radius(s_btn_unit, 18, 0);
    lv_obj_set_flex_flow(s_btn_unit, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_btn_unit, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_btn_unit, 12, 0);
    lv_obj_add_event_cb(s_btn_unit, on_toggle_unit, LV_EVENT_CLICKED, NULL);

    s_img_unit = lv_image_create(s_btn_unit);
    lv_image_set_src(s_img_unit, &ui_icon_eagle);
    lv_obj_set_style_image_recolor_opa(s_img_unit, LV_OPA_COVER, 0);
    lv_obj_set_style_image_recolor(s_img_unit, lv_color_hex(0xFBBF24), 0);

    s_lbl_unit = lv_label_create(s_btn_unit);
    lv_label_set_text(s_lbl_unit, "°F");
    lv_obj_set_style_text_font(s_lbl_unit, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_lbl_unit, COL_TEXT, 0);

    /* ---- Lower-Right Settings Button ---- */
    lv_obj_t *btn_settings = lv_button_create(scr);
    lv_obj_set_size(btn_settings, 232, 80);
    lv_obj_align(btn_settings, LV_ALIGN_BOTTOM_RIGHT, -24, -24);
    lv_obj_set_style_bg_color(btn_settings, COL_CARD, 0);
    lv_obj_set_style_border_color(btn_settings, COL_CARD_BORDER, 0);
    lv_obj_set_style_border_width(btn_settings, 2, 0);
    lv_obj_set_style_radius(btn_settings, 18, 0);
    lv_obj_add_event_cb(btn_settings, on_open_settings, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lbl_settings = lv_label_create(btn_settings);
    lv_label_set_text(lbl_settings, LV_SYMBOL_SETTINGS "  SETTINGS");
    lv_obj_set_style_text_font(lbl_settings, &lv_font_montserrat_22, 0);
    lv_obj_set_style_text_color(lbl_settings, COL_TEXT, 0);
    lv_obj_center(lbl_settings);

    settings_create(scr);
    ui_network_create(scr);
    ui_ntfy_create(scr);        /* PHONE ALERTS, opened from Settings */
    ui_time_create(scr);
    ui_mirror_create(scr);      /* SCREEN MIRROR, opened from Settings */
    ui_discover_create(scr);

    /* The screen saver's black layer, above everything, catching the waking tap */
    s_saver_layer = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_saver_layer);
    lv_obj_set_size(s_saver_layer, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_saver_layer, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_saver_layer, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_saver_layer, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_saver_layer, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(s_saver_layer, on_saver_tap, LV_EVENT_RELEASED, NULL);
    {
        alert_snapshot_t snap;
        alert_manager_get_snapshot(&snap);
        s_seen_alert_count = snap.alert_count;
    }

    /* Refresh UI every 1 second */
    ui_refresh(NULL);
    lv_timer_create(ui_refresh, 1000, NULL);
}
