#include "ui_main.h"

#include <math.h>
#include <stdio.h>
#include "alert_manager.h"
#include "app_config.h"
#include "ble_nus_client.h"
#include "bsp/display.h"
#include "esp_log.h"
#include "lvgl.h"
#include "ui_icons.h"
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

static lv_obj_t *s_card_temp = NULL;
static lv_obj_t *s_lbl_state = NULL;
static lv_obj_t *s_lbl_temp = NULL;
static lv_obj_t *s_lbl_env = NULL;
static lv_obj_t *s_lbl_event = NULL;

static lv_obj_t *s_chart = NULL;
static lv_chart_series_t *s_ser_temp = NULL;
static lv_chart_series_t *s_ser_thresh = NULL;
static lv_obj_t *s_lbl_chart_range = NULL;

static lv_obj_t *s_lbl_thresh = NULL;
static lv_obj_t *s_lbl_thresh_sub = NULL;

static lv_obj_t *s_btn_silence = NULL;
static lv_obj_t *s_lbl_silence = NULL;

static lv_obj_t *s_btn_unit = NULL;
static lv_obj_t *s_img_unit = NULL;
static lv_obj_t *s_lbl_unit = NULL;

/* Screen saver: after the saved idle time the backlight goes off and a black layer covers the
 * screen; a tap on it wakes the screen without reaching the button underneath. An alarm that is
 * active and not silenced, or any new alert, wakes it and keeps it on. */
static const char *TAG = "ui";
static const uint16_t SAVER_STEPS_S[] = {
    120,
    600,
    0,
};
static lv_obj_t *s_btn_saver = NULL;
static lv_obj_t *s_lbl_saver = NULL;
static lv_obj_t *s_saver_layer = NULL;
static bool s_saving = false;
static uint32_t s_seen_alert_count = 0;

static void ui_refresh(lv_timer_t *timer);

static void saver_wake(const char *why)
{
    lv_display_trigger_activity(NULL);
    if (!s_saving) {
        return;
    }
    s_saving = false;
    lv_obj_add_flag(s_saver_layer, LV_OBJ_FLAG_HIDDEN);
    esp_err_t err = bsp_display_backlight_on();
    ESP_LOGI(TAG, "Screen on (%s); backlight on: %s", why, esp_err_to_name(err));
}

static void saver_sleep(uint16_t idle_s)
{
    s_saving = true;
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

static void saver_label(uint16_t seconds)
{
    char buf[40];
    if (seconds == 0) {
        snprintf(buf, sizeof(buf), "SCREEN\nALWAYS ON");
    } else if (seconds % 60 == 0) {
        snprintf(buf, sizeof(buf), "SCREEN OFF\nAFTER %u MIN", (unsigned)(seconds / 60));
    } else {
        snprintf(buf, sizeof(buf), "SCREEN OFF\nAFTER %u S", (unsigned)seconds);
    }
    lv_label_set_text(s_lbl_saver, buf);
}

static void on_cycle_saver(lv_event_t *e)
{
    (void)e;
    pigalarm_settings_t cfg;
    app_config_get(&cfg);
    size_t n = sizeof(SAVER_STEPS_S) / sizeof(SAVER_STEPS_S[0]);
    size_t next = 0;
    for (size_t i = 0; i < n; i++) {
        if (SAVER_STEPS_S[i] == cfg.screensaver_s) {
            next = (i + 1) % n;
            break;
        }
    }
    app_config_set_screensaver_s(SAVER_STEPS_S[next]);
    saver_label(SAVER_STEPS_S[next]);
}

static void saver_tick(const pigalarm_settings_t *cfg, const alert_snapshot_t *snap)
{
    if (snap->alert_count != s_seen_alert_count) {
        s_seen_alert_count = snap->alert_count;
        saver_wake("new alert");
    }
    if (snap->state != ALERT_STATE_NORMAL && !snap->silenced) {
        saver_wake("alarm active");
        return;
    }
    if (!s_saving && cfg->screensaver_s > 0 &&
        lv_display_get_inactive_time(NULL) >= (uint32_t)cfg->screensaver_s * 1000u) {
        saver_sleep(cfg->screensaver_s);
    }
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

static void on_thresh_minus(lv_event_t *e)
{
    (void)e;
    pigalarm_settings_t cfg;
    app_config_get(&cfg);
    /* Step by 0.5 C internally (MKS) */
    app_config_set_threshold_decic(cfg.threshold_decic - 5);
    ui_refresh(NULL);
}

static void on_thresh_plus(lv_event_t *e)
{
    (void)e;
    pigalarm_settings_t cfg;
    app_config_get(&cfg);
    app_config_set_threshold_decic(cfg.threshold_decic + 5);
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

static void ui_refresh(lv_timer_t *timer)
{
    (void)timer;

    pigalarm_settings_t cfg;
    app_config_get(&cfg);

    alert_snapshot_t snap;
    alert_manager_get_snapshot(&snap);

    if (s_saver_layer) {
        saver_tick(&cfg, &snap);
    }

    const pigalarm_unit_mode_t mode = cfg.unit_mode;
    const char *u = unit_suffix(mode);
    const float thresh_c = decic_to_c(cfg.threshold_decic);
    const float clear_c = decic_to_c(cfg.threshold_decic + cfg.hysteresis_decic);

    /* Status bar badges */
    set_badge_status(s_badge_wifi, wifi_manager_is_connected(), COL_ALARM);
    set_badge_status(s_badge_ble, ble_nus_client_is_ready(), COL_BTN_DARK);
    set_badge_status(s_badge_bme, snap.last_reading.valid, COL_ALARM);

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
            snprintf(buf, sizeof(buf), "RH %.0f%%   |   %.2f inHg",
                     snap.last_reading.humidity_rh, press_inhg);
        } else {
            float press_hpa = snap.last_reading.pressure_pa / 100.0f;
            snprintf(buf, sizeof(buf), "RH %.0f%%   |   %.1f hPa",
                     snap.last_reading.humidity_rh, press_hpa);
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
    snprintf(buf, sizeof(buf), "%.1f %s", display_temp(thresh_c, mode), u);
    lv_label_set_text(s_lbl_thresh, buf);
    snprintf(buf, sizeof(buf), "Clears at %.1f %s  |  Re-alert every %lu min",
             display_temp(clear_c, mode), u, (unsigned long)cfg.realert_min);
    lv_label_set_text(s_lbl_thresh_sub, buf);

    /* Silence button state */
    if (snap.state != ALERT_STATE_NORMAL) {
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

    /* Update trend chart (values scaled by 10 for 0.1 degree precision) */
    static float trend_c[PIGALARM_TREND_CAPACITY];
    size_t count = alert_manager_get_trend(trend_c, PIGALARM_TREND_CAPACITY);

    float disp_thresh = display_temp(thresh_c, mode);
    float min_v = disp_thresh - 3.0f;
    float max_v = disp_thresh + 8.0f;

    for (size_t i = 0; i < count; i++) {
        float v = display_temp(trend_c[i], mode);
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

    lv_chart_set_axis_range(s_chart, LV_CHART_AXIS_PRIMARY_Y, y_min, y_max);

    int32_t thresh_pt = (int32_t)lroundf(disp_thresh * 10.0f);
    for (size_t i = 0; i < PIGALARM_TREND_CAPACITY; i++) {
        lv_chart_set_value_by_id(s_chart, s_ser_thresh, i, thresh_pt);
        if (i < PIGALARM_TREND_CAPACITY - count) {
            lv_chart_set_value_by_id(s_chart, s_ser_temp, i, LV_CHART_POINT_NONE);
        } else {
            size_t idx = i - (PIGALARM_TREND_CAPACITY - count);
            int32_t pt = (int32_t)lroundf(display_temp(trend_c[idx], mode) * 10.0f);
            lv_chart_set_value_by_id(s_chart, s_ser_temp, i, pt);
        }
    }
    lv_chart_refresh(s_chart);

    snprintf(buf, sizeof(buf), "%.0f..%.0f %s", min_v, max_v, u);
    lv_label_set_text(s_lbl_chart_range, buf);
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
    lv_obj_set_pos(badge_row, 260, 18);
    lv_obj_set_size(badge_row, 436, 48);
    lv_obj_set_style_bg_opa(badge_row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(badge_row, 0, 0);
    lv_obj_set_style_pad_all(badge_row, 0, 0);
    lv_obj_set_flex_flow(badge_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(badge_row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(badge_row, 10, 0);
    lv_obj_remove_flag(badge_row, LV_OBJ_FLAG_SCROLLABLE);

    s_badge_wifi = create_badge(badge_row, "Wi-Fi");
    s_badge_ble = create_badge(badge_row, "BLE HT");
    s_badge_bme = create_badge(badge_row, "BME280");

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

    lv_obj_t *lbl_chart_hdr = lv_label_create(card_chart);
    lv_label_set_text(lbl_chart_hdr, "TEMPERATURE TREND");
    lv_obj_set_style_text_font(lbl_chart_hdr, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(lbl_chart_hdr, COL_MUTED, 0);
    lv_obj_align(lbl_chart_hdr, LV_ALIGN_TOP_LEFT, 0, 0);

    s_lbl_chart_range = lv_label_create(card_chart);
    lv_label_set_text(s_lbl_chart_range, "");
    lv_obj_set_style_text_font(s_lbl_chart_range, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(s_lbl_chart_range, COL_ACCENT, 0);
    lv_obj_align(s_lbl_chart_range, LV_ALIGN_TOP_RIGHT, 0, 0);

    s_chart = lv_chart_create(card_chart);
    lv_obj_set_size(s_chart, 632, 260);
    lv_obj_align(s_chart, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_chart_set_type(s_chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(s_chart, PIGALARM_TREND_CAPACITY);
    lv_chart_set_div_line_count(s_chart, 4, 6);
    lv_obj_set_style_bg_color(s_chart, COL_BG, 0);
    lv_obj_set_style_border_color(s_chart, COL_CARD_BORDER, 0);
    lv_obj_set_style_line_color(s_chart, lv_color_hex(0x1E293B), LV_PART_MAIN);
    lv_obj_set_style_size(s_chart, 0, 0, LV_PART_INDICATOR);
    lv_obj_set_style_line_width(s_chart, 3, LV_PART_ITEMS);

    s_ser_thresh = lv_chart_add_series(s_chart, COL_ALARM, LV_CHART_AXIS_PRIMARY_Y);
    s_ser_temp = lv_chart_add_series(s_chart, COL_ACCENT, LV_CHART_AXIS_PRIMARY_Y);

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
    lv_label_set_text(s_lbl_thresh, "2.0 °C");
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

    /* ---- Lower-Right Screen Saver Button (cycles 2 min, 10 min, always on) ---- */
    s_btn_saver = lv_button_create(scr);
    lv_obj_set_size(s_btn_saver, 232, 80);
    lv_obj_align(s_btn_saver, LV_ALIGN_BOTTOM_RIGHT, -24, -24);
    lv_obj_set_style_bg_color(s_btn_saver, COL_CARD, 0);
    lv_obj_set_style_border_color(s_btn_saver, COL_CARD_BORDER, 0);
    lv_obj_set_style_border_width(s_btn_saver, 2, 0);
    lv_obj_set_style_radius(s_btn_saver, 18, 0);
    lv_obj_add_event_cb(s_btn_saver, on_cycle_saver, LV_EVENT_CLICKED, NULL);
    s_lbl_saver = lv_label_create(s_btn_saver);
    lv_obj_set_style_text_font(s_lbl_saver, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(s_lbl_saver, COL_TEXT, 0);
    lv_obj_set_style_text_align(s_lbl_saver, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(s_lbl_saver);
    {
        pigalarm_settings_t cfg;
        app_config_get(&cfg);
        saver_label(cfg.screensaver_s);
    }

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
