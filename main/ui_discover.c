#include "ui_discover.h"

#include <stdio.h>
#include <string.h>
#include "ble_bms.h"
#include "ui_battery.h"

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

#define ROWS BMS_DISC_MAX
#define ROW_H 196
#define CONFIRM_MS 5000             /* USE, then SURE? for this long */

typedef struct {
    lv_obj_t *card, *lbl_label, *lbl_name, *lbl_addr, *lbl_signal, *bars[4];
    lv_obj_t *icon, *lbl_soc, *lbl_volts, *btn_use, *lbl_use, *lbl_watching;
    bool shown_battery;
    uint8_t addr[6];                /* the device in this row now */
    uint8_t addr_type;
    char label[20];
} row_t;

static lv_obj_t *s_panel, *s_spinner, *s_lbl_status, *s_lbl_watch, *s_btnm_filter, *s_list, *s_lbl_empty;
static row_t s_rows[ROWS];
static bool s_all;
static uint32_t s_open_tick;
static bool s_confirm;              /* USE tapped once: SURE? on this battery (by address, as rows move) */
static uint8_t s_confirm_addr[6];
static uint32_t s_confirm_tick;
static bms_disc_entry_t s_copy[BMS_DISC_MAX];

static const char *FILTER_MAP[] = {
    "BATTERIES",
    "ALL DEVICES",
    "",
};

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

static lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(o, LV_OBJ_FLAG_EVENT_BUBBLE);
    return o;
}

static void on_done(lv_event_t *e)
{
    (void)e;
    ui_discover_show(false);
}

static void on_filter(lv_event_t *e)
{
    (void)e;
    s_all = lv_buttonmatrix_get_selected_button(s_btnm_filter) == 1;
    ble_bms_discover(true, s_all);
    ui_discover_refresh();
}

/* USE: once to ask, again within 5 s to make it the watched battery */
static void on_use(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    row_t *r = &s_rows[i];
    if (!s_confirm || memcmp(s_confirm_addr, r->addr, 6) != 0 || lv_tick_elaps(s_confirm_tick) > CONFIRM_MS) {
        s_confirm = true;
        memcpy(s_confirm_addr, r->addr, 6);
        s_confirm_tick = lv_tick_get();
        ui_discover_refresh();
        return;
    }
    s_confirm = false;
    ble_bms_use(r->addr, r->addr_type, r->label);
    ui_discover_refresh();
}

static void row_create(int i)
{
    row_t *r = &s_rows[i];
    lv_obj_t *c = lv_obj_create(s_list);
    r->card = c;
    lv_obj_set_size(c, 672, ROW_H);
    lv_obj_set_style_bg_color(c, COL_CARD, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(c, COL_CARD_BORDER, 0);
    lv_obj_set_style_border_width(c, 2, 0);
    lv_obj_set_style_radius(c, 18, 0);
    lv_obj_set_style_pad_all(c, 18, 0);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(c, LV_OBJ_FLAG_EVENT_BUBBLE);           /* (a swipe on a row scrolls the list) */
    lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);

    /* left: who it is */
    r->lbl_label = label(c, &lv_font_montserrat_28, COL_TEXT, LV_ALIGN_TOP_LEFT, 0, -2);
    r->lbl_name = label(c, &lv_font_montserrat_18, COL_MUTED, LV_ALIGN_TOP_LEFT, 0, 40);
    r->lbl_addr = label(c, &lv_font_montserrat_24, COL_ACCENT, LV_ALIGN_TOP_LEFT, 0, 72);
    for (int b = 0; b < 4; b++) {
        lv_obj_t *bar = plain(c);
        lv_obj_set_size(bar, 8, 8 + 6 * b);
        lv_obj_align(bar, LV_ALIGN_BOTTOM_LEFT, 12 * b, -2);
        lv_obj_set_style_radius(bar, 2, 0);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
        r->bars[b] = bar;
    }
    r->lbl_signal = label(c, &lv_font_montserrat_18, COL_MUTED, LV_ALIGN_BOTTOM_LEFT, 58, 0);

    /* right: its charge, and USE */
    r->lbl_soc = label(c, &lv_font_montserrat_36, COL_TEXT, LV_ALIGN_TOP_RIGHT, 0, -6);
    r->icon = ui_battery_icon_create(c);
    lv_obj_align(r->icon, LV_ALIGN_TOP_RIGHT, -150, -2);
    r->lbl_volts = label(c, &lv_font_montserrat_18, COL_MUTED, LV_ALIGN_TOP_RIGHT, 0, 42);
    lv_obj_set_style_text_align(r->lbl_volts, LV_TEXT_ALIGN_RIGHT, 0);

    r->btn_use = lv_button_create(c);
    lv_obj_set_size(r->btn_use, 180, 64);
    lv_obj_align(r->btn_use, LV_ALIGN_BOTTOM_RIGHT, 0, 2);
    lv_obj_set_style_radius(r->btn_use, 14, 0);
    lv_obj_add_event_cb(r->btn_use, on_use, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    r->lbl_use = lv_label_create(r->btn_use);
    lv_obj_set_style_text_font(r->lbl_use, &lv_font_montserrat_24, 0);
    lv_obj_center(r->lbl_use);

    r->lbl_watching = label(c, &lv_font_montserrat_22, COL_ACCENT, LV_ALIGN_BOTTOM_RIGHT, -6, -14);
    lv_label_set_text(r->lbl_watching, LV_SYMBOL_OK "  WATCHING");
}

void ui_discover_create(lv_obj_t *scr)
{
    s_panel = lv_obj_create(scr);
    lv_obj_remove_style_all(s_panel);
    lv_obj_set_size(s_panel, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_panel, COL_BG, 0);
    lv_obj_set_style_bg_opa(s_panel, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_panel, LV_OBJ_FLAG_CLICKABLE);       /* taps don't fall through */
    lv_obj_remove_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_panel, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *title = label(s_panel, &lv_font_montserrat_28, COL_TEXT, LV_ALIGN_TOP_LEFT, 24, 36);
    lv_label_set_text(title, LV_SYMBOL_BLUETOOTH "  FIND BATTERIES");

    lv_obj_t *done = lv_button_create(s_panel);
    lv_obj_set_size(done, 180, 72);
    lv_obj_align(done, LV_ALIGN_TOP_RIGHT, -24, 20);
    lv_obj_set_style_bg_color(done, COL_BTN, 0);
    lv_obj_set_style_radius(done, 16, 0);
    lv_obj_add_event_cb(done, on_done, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lbl_done = lv_label_create(done);
    lv_label_set_text(lbl_done, "DONE");
    lv_obj_set_style_text_font(lbl_done, &lv_font_montserrat_24, 0);
    lv_obj_center(lbl_done);

    /* what it is doing, and which battery is watched now */
    lv_obj_t *st = lv_obj_create(s_panel);
    lv_obj_set_pos(st, 24, 112);
    lv_obj_set_size(st, 672, 120);
    lv_obj_set_style_bg_color(st, COL_CARD, 0);
    lv_obj_set_style_border_color(st, COL_CARD_BORDER, 0);
    lv_obj_set_style_border_width(st, 2, 0);
    lv_obj_set_style_radius(st, 18, 0);
    lv_obj_set_style_pad_all(st, 18, 0);
    lv_obj_remove_flag(st, LV_OBJ_FLAG_SCROLLABLE);
    s_spinner = lv_spinner_create(st);
    lv_obj_set_size(s_spinner, 44, 44);
    lv_obj_align(s_spinner, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_arc_width(s_spinner, 6, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_spinner, 6, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_spinner, COL_BTN_DARK, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_spinner, COL_ACCENT, LV_PART_INDICATOR);
    s_lbl_status = label(st, &lv_font_montserrat_22, COL_TEXT, LV_ALIGN_TOP_LEFT, 64, 0);
    s_lbl_watch = label(st, &lv_font_montserrat_18, COL_MUTED, LV_ALIGN_BOTTOM_LEFT, 64, 0);

    s_btnm_filter = lv_buttonmatrix_create(s_panel);
    lv_buttonmatrix_set_map(s_btnm_filter, FILTER_MAP);
    lv_buttonmatrix_set_button_ctrl_all(s_btnm_filter, LV_BUTTONMATRIX_CTRL_CHECKABLE);
    lv_buttonmatrix_set_one_checked(s_btnm_filter, true);
    lv_buttonmatrix_set_button_ctrl(s_btnm_filter, 0, LV_BUTTONMATRIX_CTRL_CHECKED);
    lv_obj_set_size(s_btnm_filter, 672, 72);
    lv_obj_set_pos(s_btnm_filter, 24, 248);
    lv_obj_set_style_bg_opa(s_btnm_filter, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_btnm_filter, 0, 0);
    lv_obj_set_style_pad_all(s_btnm_filter, 0, 0);
    lv_obj_set_style_pad_column(s_btnm_filter, 10, 0);
    lv_obj_set_style_text_font(s_btnm_filter, &lv_font_montserrat_22, LV_PART_ITEMS);
    lv_obj_set_style_text_color(s_btnm_filter, COL_TEXT, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(s_btnm_filter, COL_BTN_DARK, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(s_btnm_filter, COL_BTN, LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_radius(s_btnm_filter, 14, LV_PART_ITEMS);
    lv_obj_add_event_cb(s_btnm_filter, on_filter, LV_EVENT_VALUE_CHANGED, NULL);

    /* the list: one row a device, swipe to scroll */
    s_list = lv_obj_create(s_panel);
    lv_obj_remove_style_all(s_list);
    lv_obj_set_pos(s_list, 24, 340);
    lv_obj_set_size(s_list, 672, 1280 - 340);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_list, 16, 0);
    lv_obj_set_style_pad_bottom(s_list, 24, 0);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_CLICKABLE);
    for (int i = 0; i < ROWS; i++) {
        row_create(i);
    }
    s_lbl_empty = lv_label_create(s_list);
    lv_obj_set_width(s_lbl_empty, 672);
    lv_obj_set_style_text_font(s_lbl_empty, &lv_font_montserrat_22, 0);
    lv_obj_set_style_text_color(s_lbl_empty, COL_MUTED, 0);
    lv_obj_set_style_text_align(s_lbl_empty, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(s_lbl_empty, 120, 0);
    lv_label_set_text(s_lbl_empty, "Listening for batteries...\n\n"
                                   "A battery goes quiet while a phone app is\n"
                                   "connected to it: close the app, then wait\n"
                                   "a few seconds.");
}

void ui_discover_show(bool show)
{
    if (!s_panel) {
        return;
    }
    if (show == ui_discover_shown()) {
        return;
    }
    ble_bms_discover(show, s_all);
    s_confirm = false;
    if (show) {
        s_open_tick = lv_tick_get();
        lv_obj_scroll_to_y(s_list, 0, LV_ANIM_OFF);
        lv_obj_remove_flag(s_panel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(s_panel);
        ui_discover_refresh();
    } else {
        lv_obj_add_flag(s_panel, LV_OBJ_FLAG_HIDDEN);
    }
}

bool ui_discover_shown(void)
{
    return s_panel && !lv_obj_has_flag(s_panel, LV_OBJ_FLAG_HIDDEN);
}

static void ago(char *buf, size_t n, uint32_t ms)
{
    uint32_t s = ms / 1000;
    if (s < 3) {
        snprintf(buf, n, "just now");
    } else if (s < 90) {
        snprintf(buf, n, "%lu s ago", (unsigned long)s);
    } else {
        snprintf(buf, n, "%lu min ago", (unsigned long)(s / 60));
    }
}

/* 1 to 4 bars: -90, -80, -70, -60 dBm and stronger */
static int bars_of(int rssi)
{
    return rssi >= -60 ? 4 : rssi >= -70 ? 3 : rssi >= -80 ? 2 : rssi >= -90 ? 1 : 0;
}

static void row_fill(int i, const bms_disc_entry_t *e, uint32_t now, bool watched, const ble_bms_status_t *st)
{
    row_t *r = &s_rows[i];
    char buf[96], when[24];
    bool batt = e->guess != BMS_DISC_NONE;
    memcpy(r->addr, e->addr, 6);
    r->addr_type = e->addr_type;
    bms_disc_label(e->addr, r->label, sizeof r->label);

    lv_obj_remove_flag(r->card, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_border_color(r->card, watched ? COL_ACCENT : COL_CARD_BORDER, 0);
    lv_obj_set_style_border_width(r->card, watched ? 3 : 2, 0);

    if (batt) {
        lv_label_set_text(r->lbl_label, r->label);
    } else {
        lv_label_set_text(r->lbl_label, e->name[0] ? e->name : "(no name)");
    }
    lv_obj_set_style_text_color(r->lbl_label, batt ? COL_TEXT : COL_MUTED, 0);
    const char *kind = watched && st->kind[0] ? st->kind : e->kind[0] ? e->kind :
                       e->guess == BMS_DISC_ECO ? "Eco-Worthy BMC?" :
                       e->guess == BMS_DISC_JBD ? "JBD?" : "not a battery";
    if (batt) {
        snprintf(buf, sizeof buf, "%s   |   %s", e->name[0] ? e->name : "(no name)", kind);
    } else {
        snprintf(buf, sizeof buf, "%s", kind);
    }
    lv_label_set_text(r->lbl_name, buf);

    bms_disc_addr_text(e->addr, buf, sizeof buf);
    lv_label_set_text(r->lbl_addr, buf);

    int nb = bars_of(e->rssi);
    lv_color_t bc = nb >= 3 ? COL_OK : nb == 2 ? COL_WARN : COL_ALARM;
    for (int b = 0; b < 4; b++) {
        lv_obj_set_style_bg_color(r->bars[b], b < nb ? bc : COL_BTN_DARK, 0);
    }
    ago(when, sizeof when, now - e->seen_ms);
    snprintf(buf, sizeof buf, "%d dBm   |   heard %s", e->rssi, when);
    lv_label_set_text(r->lbl_signal, buf);
    lv_obj_set_style_text_color(r->lbl_signal, now - e->seen_ms > BMS_DISC_FRESH_MS ? COL_WARN : COL_MUTED, 0);

    /* the charge: the watched battery's own polls, or the finder's quick read */
    int soc = -1;
    uint16_t cv = 0;
    const char *note = "";
    if (watched && st->reads > 0) {
        soc = st->basic.soc_pct;
        cv = st->basic.voltage_cv;
    } else if (watched) {
        note = "first reading soon";
    } else if (e->read == BMS_DISC_READ_OK || (e->read == BMS_DISC_READ_BUSY && e->voltage_cv > 0)) {
        soc = e->soc_pct;
        cv = e->voltage_cv;
    } else if (e->read == BMS_DISC_READ_BUSY) {
        note = "reading...";
    } else if (e->read == BMS_DISC_READ_FAILED) {
        note = e->err[0] ? e->err : "no answer";
    } else if (batt) {
        note = e->connectable ? "reading soon" : "won't connect";
    }
    if (!batt) {
        lv_obj_add_flag(r->icon, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(r->lbl_soc, "");
        lv_label_set_text(r->lbl_volts, "");
    } else if (soc >= 0) {
        lv_obj_remove_flag(r->icon, LV_OBJ_FLAG_HIDDEN);
        ui_battery_icon_set(r->icon, soc, false);
        lv_label_set_text_fmt(r->lbl_soc, "%d %%", soc);
        lv_obj_set_style_text_color(r->lbl_soc, soc <= 10 ? COL_ALARM : soc <= 25 ? COL_WARN : COL_TEXT, 0);
        snprintf(buf, sizeof buf, "%u.%02u V", cv / 100u, cv % 100u);
        lv_label_set_text(r->lbl_volts, buf);
    } else {
        lv_obj_remove_flag(r->icon, LV_OBJ_FLAG_HIDDEN);
        ui_battery_icon_set(r->icon, -1, false);
        lv_label_set_text(r->lbl_soc, "-- %");
        lv_obj_set_style_text_color(r->lbl_soc, COL_MUTED, 0);
        lv_label_set_text(r->lbl_volts, note);
    }

    /* USE / SURE? / WATCHING */
    bool confirming = s_confirm && memcmp(s_confirm_addr, e->addr, 6) == 0 &&
                      lv_tick_elaps(s_confirm_tick) <= CONFIRM_MS;
    if (watched) {
        lv_obj_add_flag(r->btn_use, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(r->lbl_watching, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(r->lbl_watching, LV_OBJ_FLAG_HIDDEN);
        if (batt) {
            lv_obj_remove_flag(r->btn_use, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(r->btn_use, LV_OBJ_FLAG_HIDDEN);
        }
        lv_label_set_text(r->lbl_use, confirming ? "SURE?" : "USE");
        lv_obj_set_style_bg_color(r->btn_use, confirming ? COL_WARN : COL_BTN, 0);
    }
}

void ui_discover_refresh(void)
{
    if (!ui_discover_shown()) {
        return;
    }
    uint32_t now;
    int watched;
    size_t n = ble_bms_discover_get(s_copy, BMS_DISC_MAX, &now, &watched);
    ble_bms_status_t st;
    ble_bms_get_status(&st);

    /* the watched battery first, then batteries, then the rest, each in the order heard */
    int order[BMS_DISC_MAX];
    size_t k = 0, n_batt = 0;
    if (watched >= 0) {
        order[k++] = watched;
    }
    for (int pass = 0; pass < 2; pass++) {
        for (size_t i = 0; i < n; i++) {
            bool batt = s_copy[i].guess != BMS_DISC_NONE;
            if ((int)i == watched || batt != (pass == 0) || (!s_all && !batt)) {
                continue;
            }
            order[k++] = (int)i;
        }
    }
    for (size_t i = 0; i < n; i++) {
        n_batt += s_copy[i].guess != BMS_DISC_NONE;
    }
    for (int i = 0; i < ROWS; i++) {
        if ((size_t)i < k) {
            row_fill(i, &s_copy[order[i]], now, order[i] == watched, &st);
        } else {
            lv_obj_add_flag(s_rows[i].card, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (k == 0) {
        lv_obj_remove_flag(s_lbl_empty, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_lbl_empty, LV_OBJ_FLAG_HIDDEN);
    }

    uint32_t up = lv_tick_elaps(s_open_tick) / 1000;
    char buf[128];
    if (s_all) {
        snprintf(buf, sizeof buf, "Listening  %lu:%02lu   |   %u batter%s, %u other%s", (unsigned long)(up / 60),
                 (unsigned long)(up % 60), (unsigned)n_batt, n_batt == 1 ? "y" : "ies", (unsigned)(n - n_batt),
                 n - n_batt == 1 ? "" : "s");
    } else {
        snprintf(buf, sizeof buf, "Listening  %lu:%02lu   |   %u batter%s found", (unsigned long)(up / 60),
                 (unsigned long)(up % 60), (unsigned)n_batt, n_batt == 1 ? "y" : "ies");
    }
    lv_label_set_text(s_lbl_status, buf);

    if (!st.enabled) {
        snprintf(buf, sizeof buf, "Watching no battery yet: tap USE on one.");
    } else if (st.reads > 0) {
        snprintf(buf, sizeof buf, "Watching %s: %u %%, %u.%02u V", st.label[0] ? st.label : "the repeater battery",
                 st.basic.soc_pct, st.basic.voltage_cv / 100u, st.basic.voltage_cv % 100u);
    } else {
        snprintf(buf, sizeof buf, "Watching %s: no reading yet", st.label[0] ? st.label : "the repeater battery");
    }
    lv_label_set_text(s_lbl_watch, buf);
}

static void on_open(lv_event_t *e)
{
    (void)e;
    ui_discover_show(true);
}

lv_obj_t *ui_discover_add_button(lv_obj_t *parent, int32_t w, int32_t h)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_bg_color(b, COL_BTN, 0);
    lv_obj_set_style_radius(b, 14, 0);
    lv_obj_add_event_cb(b, on_open, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, LV_SYMBOL_BLUETOOTH "  FIND");
    lv_obj_set_style_text_font(l, &lv_font_montserrat_22, 0);
    lv_obj_set_style_text_color(l, COL_TEXT, 0);
    lv_obj_center(l);
    return b;
}
