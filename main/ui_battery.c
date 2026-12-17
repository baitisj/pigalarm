#include "ui_battery.h"

#include <stdio.h>
#include <string.h>
#include "ble_bms.h"
#include "ui_discover.h"

#define COL_BG          lv_color_hex(0x0F172A)
#define COL_CARD        lv_color_hex(0x1E293B)
#define COL_CARD_BORDER lv_color_hex(0x334155)
#define COL_TEXT        lv_color_hex(0xF8FAFC)
#define COL_MUTED       lv_color_hex(0x94A3B8)
#define COL_OK          lv_color_hex(0x10B981)
#define COL_WARN        lv_color_hex(0xF59E0B)
#define COL_ALARM       lv_color_hex(0xEF4444)
#define COL_ACCENT      lv_color_hex(0x38BDF8)
#define COL_DARK        lv_color_hex(0x334155)

#define CELL_LO_MV 2500             /* a LiFePO4 cell's bar: empty at 2.50 V, full at 3.65 V */
#define CELL_HI_MV 3650
#define TREND_PTS 144               /* the chart's points: 24 h in 10-minute steps */
#define CELL_ROWS 4                 /* Jeff's 12 V packs: 4 cells in series */

static lv_obj_t *s_page;
static lv_obj_t *s_card_hero, *s_lbl_state, *s_lbl_soc, *s_bar_soc, *s_lbl_ah;
static lv_obj_t *s_lbl_volts, *s_lbl_amps, *s_lbl_amps_sub, *s_lbl_temp, *s_lbl_temp_sub;
static lv_obj_t *s_lbl_cells_hdr, *s_bar_cell[CELL_ROWS], *s_lbl_cell[CELL_ROWS];
static lv_obj_t *s_chart, *s_lbl_trend_range;
static lv_chart_series_t *s_ser_v, *s_ser_min;
static lv_obj_t *s_lbl_kind, *s_lbl_foot;

static lv_obj_t *card(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_set_pos(c, x, y);
    lv_obj_set_size(c, w, h);
    lv_obj_set_style_bg_color(c, COL_CARD, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(c, COL_CARD_BORDER, 0);
    lv_obj_set_style_border_width(c, 2, 0);
    lv_obj_set_style_radius(c, 18, 0);
    lv_obj_set_style_pad_all(c, 18, 0);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    return c;
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, lv_color_t color, lv_align_t align, int32_t x,
                       int32_t y)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, "");
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_align(l, align, x, y);
    return l;
}

static lv_obj_t *bar(lv_obj_t *parent, int32_t w, int32_t h, int32_t max)
{
    lv_obj_t *b = lv_bar_create(parent);
    lv_obj_set_size(b, w, h);
    lv_bar_set_range(b, 0, max);
    lv_obj_set_style_bg_color(b, COL_DARK, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(b, h / 2, LV_PART_MAIN);
    lv_obj_set_style_radius(b, h / 2, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(b, COL_OK, LV_PART_INDICATOR);
    return b;
}

/* ---- icons, drawn from rounded rectangles so they scale and recolor ---- */

static lv_obj_t *box(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, int32_t r)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_radius(o, r, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(o, LV_OBJ_FLAG_EVENT_BUBBLE);
    return o;
}

lv_obj_t *ui_battery_icon_create(lv_obj_t *parent)
{
    lv_obj_t *icon = box(parent, 0, 0, 96, 52, 0);         /* body 86 x 52 and a terminal nub */
    lv_obj_t *body = box(icon, 0, 0, 86, 52, 10);
    lv_obj_set_style_border_width(body, 5, 0);
    lv_obj_set_style_border_color(body, COL_TEXT, 0);
    lv_obj_t *nub = box(icon, 86, 15, 10, 22, 4);
    lv_obj_set_style_bg_color(nub, COL_TEXT, 0);
    lv_obj_set_style_bg_opa(nub, LV_OPA_COVER, 0);
    /* child 0 of the body: the charge, 5 px inside the 5 px border on every side (a child's
     * position counts from inside the border, so it is aligned, not placed) */
    lv_obj_t *fill = box(body, 0, 0, 66, 32, 4);
    lv_obj_align(fill, LV_ALIGN_LEFT_MID, 5, 0);
    lv_obj_set_style_bg_opa(fill, LV_OPA_COVER, 0);
    ui_battery_icon_set(icon, -1, false);
    return icon;
}

void ui_battery_icon_set(lv_obj_t *icon, int pct, bool low)
{
    lv_obj_t *fill = lv_obj_get_child(lv_obj_get_child(icon, 0), 0);
    if (pct < 0) {
        lv_obj_set_width(fill, 0);
        return;
    }
    int32_t w = 66 * (pct > 100 ? 100 : pct) / 100;
    lv_obj_set_width(fill, w < 6 ? 6 : w);
    lv_obj_set_style_bg_color(fill, low ? COL_ALARM : pct <= 25 ? COL_WARN : COL_OK, 0);
}

lv_obj_t *ui_thermo_icon_create(lv_obj_t *parent)
{
    lv_obj_t *icon = box(parent, 0, 0, 40, 64, 0);
    lv_obj_t *tube = box(icon, 10, 0, 20, 44, 10);
    lv_obj_set_style_border_width(tube, 4, 0);
    lv_obj_set_style_border_color(tube, COL_TEXT, 0);
    lv_obj_t *bulb = box(icon, 2, 28, 36, 36, 18);
    lv_obj_set_style_bg_color(bulb, COL_ALARM, 0);
    lv_obj_set_style_bg_opa(bulb, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(bulb, 4, 0);
    lv_obj_set_style_border_color(bulb, COL_TEXT, 0);
    lv_obj_t *mercury = box(icon, 16, 14, 8, 22, 4);
    lv_obj_set_style_bg_color(mercury, COL_ALARM, 0);
    lv_obj_set_style_bg_opa(mercury, LV_OPA_COVER, 0);
    return icon;
}

/* ---- the page ---- */

void ui_battery_create(lv_obj_t *scr, int32_t h)
{
    s_page = lv_obj_create(scr);
    lv_obj_remove_style_all(s_page);
    lv_obj_set_size(s_page, LV_PCT(100), h);
    lv_obj_set_style_bg_color(s_page, COL_BG, 0);
    lv_obj_set_style_bg_opa(s_page, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_page, LV_OBJ_FLAG_CLICKABLE);         /* taps don't fall through */
    lv_obj_remove_flag(s_page, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_page, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *title = label(s_page, &lv_font_montserrat_28, COL_TEXT, LV_ALIGN_TOP_LEFT, 24, 24);
    lv_label_set_text(title, "REPEATER BATTERY");
    s_lbl_kind = label(s_page, &lv_font_montserrat_18, COL_MUTED, LV_ALIGN_TOP_LEFT, 24, 60);
    lv_obj_align(ui_discover_add_button(s_page, 170, 60), LV_ALIGN_TOP_RIGHT, -24, 14);

    /* the charge */
    s_card_hero = card(s_page, 24, 88, 672, 280);
    s_lbl_state = label(s_card_hero, &lv_font_montserrat_22, COL_OK, LV_ALIGN_TOP_MID, 0, 4);
    s_lbl_soc = label(s_card_hero, &lv_font_montserrat_48, COL_TEXT, LV_ALIGN_TOP_MID, 0, 46);
    s_bar_soc = bar(s_card_hero, 600, 34, 100);
    lv_obj_align(s_bar_soc, LV_ALIGN_TOP_MID, 0, 124);
    s_lbl_ah = label(s_card_hero, &lv_font_montserrat_20, COL_MUTED, LV_ALIGN_BOTTOM_MID, 0, -6);

    /* voltage, current, temperature */
    static const char *const TITLES[] = {
        "VOLTAGE",
        "CURRENT",
        "TEMPERATURE",
    };
    lv_obj_t **vals[] = {
        &s_lbl_volts,
        &s_lbl_amps,
        &s_lbl_temp,
    };
    for (int i = 0; i < 3; i++) {
        lv_obj_t *t = card(s_page, 24 + i * 232, 388, 208, 150);
        lv_obj_t *lt = label(t, &lv_font_montserrat_18, COL_MUTED, LV_ALIGN_TOP_MID, 0, 0);
        lv_label_set_text(lt, TITLES[i]);
        *vals[i] = label(t, &lv_font_montserrat_36, COL_TEXT, LV_ALIGN_CENTER, 0, 8);
        if (i == 1) {
            s_lbl_amps_sub = label(t, &lv_font_montserrat_16, COL_MUTED, LV_ALIGN_BOTTOM_MID, 0, 4);
        } else if (i == 2) {
            s_lbl_temp_sub = label(t, &lv_font_montserrat_16, COL_MUTED, LV_ALIGN_BOTTOM_MID, 0, 4);
        }
    }

    /* the cells */
    lv_obj_t *cc = card(s_page, 24, 558, 672, 236);
    lv_obj_t *ct = label(cc, &lv_font_montserrat_18, COL_MUTED, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_label_set_text(ct, "CELLS");
    s_lbl_cells_hdr = label(cc, &lv_font_montserrat_18, COL_ACCENT, LV_ALIGN_TOP_RIGHT, 0, 0);
    for (int i = 0; i < CELL_ROWS; i++) {
        int32_t y = 40 + i * 40;
        s_bar_cell[i] = bar(cc, 420, 22, CELL_HI_MV - CELL_LO_MV);
        lv_obj_align(s_bar_cell[i], LV_ALIGN_TOP_LEFT, 40, y + 4);
        s_lbl_cell[i] = label(cc, &lv_font_montserrat_22, COL_TEXT, LV_ALIGN_TOP_LEFT, 480, y);
        lv_obj_t *n = label(cc, &lv_font_montserrat_22, COL_MUTED, LV_ALIGN_TOP_LEFT, 0, y);
        lv_label_set_text_fmt(n, "%d", i + 1);
    }

    /* the voltage over the last day */
    lv_obj_t *tc = card(s_page, 24, 814, 672, 250);
    lv_obj_t *tt = label(tc, &lv_font_montserrat_18, COL_MUTED, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_label_set_text(tt, "VOLTAGE, LAST 24 H");
    s_lbl_trend_range = label(tc, &lv_font_montserrat_18, COL_ACCENT, LV_ALIGN_TOP_RIGHT, 0, 0);
    s_chart = lv_chart_create(tc);
    lv_obj_set_size(s_chart, 632, 170);
    lv_obj_align(s_chart, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_chart_set_type(s_chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(s_chart, TREND_PTS);
    lv_chart_set_div_line_count(s_chart, 4, 6);
    lv_obj_set_style_bg_color(s_chart, COL_BG, 0);
    lv_obj_set_style_border_color(s_chart, COL_CARD_BORDER, 0);
    lv_obj_set_style_line_color(s_chart, COL_DARK, LV_PART_MAIN);
    lv_obj_set_style_size(s_chart, 0, 0, LV_PART_INDICATOR);
    lv_obj_set_style_line_width(s_chart, 3, LV_PART_ITEMS);
    s_ser_v = lv_chart_add_series(s_chart, COL_ACCENT, LV_CHART_AXIS_PRIMARY_Y);
    s_ser_min = lv_chart_add_series(s_chart, COL_ALARM, LV_CHART_AXIS_PRIMARY_Y);

    s_lbl_foot = label(s_page, &lv_font_montserrat_18, COL_MUTED, LV_ALIGN_TOP_MID, 0, 1080);
    lv_obj_set_style_text_align(s_lbl_foot, LV_TEXT_ALIGN_CENTER, 0);
}

void ui_battery_show(bool show)
{
    if (!s_page) {
        return;
    }
    if (show) {
        lv_obj_remove_flag(s_page, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_page, LV_OBJ_FLAG_HIDDEN);
    }
}

bool ui_battery_shown(void)
{
    return s_page && !lv_obj_has_flag(s_page, LV_OBJ_FLAG_HIDDEN);
}

static void ago(char *buf, size_t n, uint32_t s)
{
    if (s < 90) {
        snprintf(buf, n, "%lu s ago", (unsigned long)s);
    } else if (s < 5400) {
        snprintf(buf, n, "%lu min ago", (unsigned long)(s / 60));
    } else {
        snprintf(buf, n, "%lu h ago", (unsigned long)(s / 3600));
    }
}

static void trend(const pigalarm_settings_t *cfg)
{
    static uint16_t cv[BLE_BMS_TREND_MAX];
    size_t n = ble_bms_get_trend(cv, BLE_BMS_TREND_MAX);
    /* the polls in TREND_PTS buckets, newest at the right (a 120 s poll: 5 a bucket) */
    size_t per = (BLE_BMS_TREND_MAX + TREND_PTS - 1) / TREND_PTS;
    int32_t lo = 1300, hi = 1300;
    bool any = false;
    for (size_t p = 0; p < TREND_PTS; p++) {
        size_t from_end = (TREND_PTS - 1 - p) * per;     /* polls between this bucket and now */
        if (from_end >= n) {
            lv_chart_set_value_by_id(s_chart, s_ser_v, p, LV_CHART_POINT_NONE);
            continue;
        }
        size_t end = n - from_end, start = end > per ? end - per : 0;
        uint32_t sum = 0;
        for (size_t i = start; i < end; i++) {
            sum += cv[i];
        }
        int32_t v = (int32_t)(sum / (end - start));
        lv_chart_set_value_by_id(s_chart, s_ser_v, p, v);
        lo = any && lo < v ? lo : v;
        hi = any && hi > v ? hi : v;
        any = true;
    }
    int32_t vmin = cfg->batt_low_cv;
    for (size_t p = 0; p < TREND_PTS; p++) {
        lv_chart_set_value_by_id(s_chart, s_ser_min, p, vmin ? vmin : LV_CHART_POINT_NONE);
    }
    int32_t y0 = (vmin && vmin < lo ? vmin : lo) - 20, y1 = hi + 20;
    if (y1 - y0 < 100) {
        y1 = y0 + 100;
    }
    lv_chart_set_axis_range(s_chart, LV_CHART_AXIS_PRIMARY_Y, y0, y1);
    lv_chart_refresh(s_chart);
    if (any) {
        lv_label_set_text_fmt(s_lbl_trend_range, "%d.%02d .. %d.%02d V", (int)(lo / 100), (int)(lo % 100),
                              (int)(hi / 100), (int)(hi % 100));
    } else {
        lv_label_set_text(s_lbl_trend_range, "no readings yet");
    }
}

void ui_battery_refresh(const pigalarm_settings_t *cfg, const alert_snapshot_t *snap)
{
    if (!ui_battery_shown()) {
        return;
    }
    ble_bms_status_t b;
    ble_bms_get_status(&b);
    const bms_jbd_basic_t *r = &b.basic;
    bool have = b.reads > 0;
    char buf[160], when[24];

    lv_label_set_text_fmt(s_lbl_kind, "%s%s%s", b.label, b.kind[0] ? "  |  " : "", b.kind);

    lv_color_t state_col = COL_OK;
    if (!b.enabled) {
        lv_label_set_text(s_lbl_state, "NO BATTERY CONFIGURED");
        state_col = COL_MUTED;
    } else if (!have) {
        lv_label_set_text(s_lbl_state, "WAITING FOR THE FIRST READING");
        state_col = COL_MUTED;
    } else if (snap->batt_low) {
        lv_label_set_text(s_lbl_state, snap->silenced ? "BATTERY LOW (SILENCED)" : "BATTERY LOW");
        state_col = COL_ALARM;
    } else if (!b.valid) {
        lv_label_set_text(s_lbl_state, "READING IS STALE");
        state_col = COL_WARN;
    } else if (r->protection) {
        lv_label_set_text(s_lbl_state, "BMS PROTECTION ON");
        state_col = COL_WARN;
    } else {
        lv_label_set_text(s_lbl_state, "HEALTHY");
    }
    lv_obj_set_style_text_color(s_lbl_state, state_col, 0);
    lv_obj_set_style_border_color(s_card_hero, lv_color_eq(state_col, COL_OK) ? COL_CARD_BORDER : state_col, 0);

    if (have) {
        lv_label_set_text_fmt(s_lbl_soc, "%u %%", r->soc_pct);
        lv_bar_set_value(s_bar_soc, r->soc_pct, LV_ANIM_OFF);
        lv_obj_set_style_bg_color(s_bar_soc, snap->batt_low ? COL_ALARM : r->soc_pct <= 25 ? COL_WARN : COL_OK,
                                  LV_PART_INDICATOR);
        snprintf(buf, sizeof buf, "%lu.%lu of %lu.%lu Ah   |   %u cycle%s",
                 (unsigned long)(r->remaining_cah / 100), (unsigned long)(r->remaining_cah % 100 / 10),
                 (unsigned long)(r->full_cah / 100), (unsigned long)(r->full_cah % 100 / 10), r->cycles,
                 r->cycles == 1 ? "" : "s");
        lv_label_set_text(s_lbl_ah, buf);
        lv_label_set_text_fmt(s_lbl_volts, "%u.%02u V", r->voltage_cv / 100u, r->voltage_cv % 100u);
        lv_obj_set_style_text_color(s_lbl_volts,
                                    cfg->batt_low_cv && r->voltage_cv <= cfg->batt_low_cv ? COL_ALARM : COL_TEXT, 0);
        int32_t ca = r->current_ca;
        int32_t a10 = (ca < 0 ? -ca : ca) / 10;
        lv_label_set_text_fmt(s_lbl_amps, "%ld.%ld A", (long)(a10 / 10), (long)(a10 % 10));
        lv_label_set_text(s_lbl_amps_sub, ca < -5 ? "discharging" : ca > 5 ? "charging" : "idle");
        if (r->n_temps > 0) {
            float c = r->temps_dc[0] / 10.0f;
            float t = cfg->unit_mode == UNIT_MODE_FREEDOM ? c * 9.0f / 5.0f + 32.0f : c;
            snprintf(buf, sizeof buf, "%.0f %s", t, cfg->unit_mode == UNIT_MODE_FREEDOM ? "°F" : "°C");
            lv_label_set_text(s_lbl_temp, buf);
            lv_label_set_text(s_lbl_temp_sub, r->n_temps > 1 ? "cell sensor 1" : "cell sensor");
        } else {
            lv_label_set_text(s_lbl_temp, "--");
            lv_label_set_text(s_lbl_temp_sub, "");
        }
    } else {
        lv_label_set_text(s_lbl_soc, "-- %");
        lv_bar_set_value(s_bar_soc, 0, LV_ANIM_OFF);
        lv_label_set_text(s_lbl_ah, b.last_error[0] ? b.last_error : "");
        lv_label_set_text(s_lbl_volts, "--");
        lv_label_set_text(s_lbl_amps, "--");
        lv_label_set_text(s_lbl_amps_sub, "");
        lv_label_set_text(s_lbl_temp, "--");
        lv_label_set_text(s_lbl_temp_sub, "");
    }

    /* the cells: each bar from 2.50 to 3.65 V, the spread between the highest and lowest */
    uint16_t mn = 0xFFFF, mx = 0;
    for (int i = 0; i < b.n_cell_mv; i++) {
        mn = b.cell_mv[i] < mn ? b.cell_mv[i] : mn;
        mx = b.cell_mv[i] > mx ? b.cell_mv[i] : mx;
    }
    for (int i = 0; i < CELL_ROWS; i++) {
        if (i >= b.n_cell_mv) {
            lv_bar_set_value(s_bar_cell[i], 0, LV_ANIM_OFF);
            lv_label_set_text(s_lbl_cell[i], "--");
            continue;
        }
        uint16_t mv = b.cell_mv[i];
        int32_t v = (int32_t)mv - CELL_LO_MV;
        lv_bar_set_value(s_bar_cell[i], v < 0 ? 0 : v, LV_ANIM_OFF);
        lv_obj_set_style_bg_color(s_bar_cell[i], mv < 3000 ? COL_ALARM : mv < 3200 ? COL_WARN : COL_OK,
                                  LV_PART_INDICATOR);
        lv_label_set_text_fmt(s_lbl_cell[i], "%u.%03u V%s", mv / 1000u, mv % 1000u,
                              b.n_cell_mv > 1 && mv == mx ? "  high" : b.n_cell_mv > 1 && mv == mn ? "  low" : "");
    }
    if (b.n_cell_mv > 0) {
        lv_label_set_text_fmt(s_lbl_cells_hdr, "%u cells   |   spread %u mV", b.n_cell_mv, (unsigned)(mx - mn));
        lv_obj_set_style_text_color(s_lbl_cells_hdr, mx - mn > 100 ? COL_WARN : COL_ACCENT, 0);
    } else {
        lv_label_set_text(s_lbl_cells_hdr, "");
    }

    trend(cfg);

    /* MOSFETs, protection, when it was read */
    if (have) {
        ago(when, sizeof when, b.age_s);
        snprintf(buf, sizeof buf, "Charge %s   |   Discharge %s   |   %s\nRead %s, every %d s   |   %lu reads",
                 r->fets & 1 ? "ON" : "OFF", r->fets & 2 ? "ON" : "OFF",
                 r->protection ? "PROTECTION ON" : "no protection alarms", when,
#ifdef CONFIG_PIGALARM_BMS_POLL_SEC
                 CONFIG_PIGALARM_BMS_POLL_SEC,
#else
                 120,
#endif
                 (unsigned long)b.reads);
    } else {
        snprintf(buf, sizeof buf, "%s", b.enabled ? "Polling the battery over Bluetooth..." : "");
    }
    lv_label_set_text(s_lbl_foot, buf);
}
