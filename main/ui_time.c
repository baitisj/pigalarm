#include "ui_time.h"

#include <stdio.h>
#include <string.h>
#include <time.h>
#include "net_time.h"
#include "ui_kbd.h"
#include "ui_main.h"
#include "wifi_manager.h"

#define COL_BG          lv_color_hex(0x0F172A)
#define COL_CARD        lv_color_hex(0x1E293B)
#define COL_CARD_BORDER lv_color_hex(0x334155)
#define COL_TEXT        lv_color_hex(0xF8FAFC)
#define COL_MUTED       lv_color_hex(0x94A3B8)
#define COL_OK          lv_color_hex(0x10B981)
#define COL_WARN        lv_color_hex(0xF59E0B)
#define COL_ACCENT      lv_color_hex(0x38BDF8)
#define COL_BTN         lv_color_hex(0x2563EB)
#define COL_BTN_DARK    lv_color_hex(0x334155)

static lv_obj_t *s_page;
static lv_obj_t *s_lbl_clock, *s_lbl_date, *s_lbl_sync;
static lv_obj_t *s_roller;
static lv_obj_t *s_btnm_24h;
static lv_obj_t *s_lbl_server;

static const char *H24_MAP[] = {
    "12-hour  (3:42 PM)",
    "24-hour  (15:42)",
    "",
};

static void refresh(void);

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, lv_color_t col, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, col, 0);
    return l;
}

static lv_obj_t *card(lv_obj_t *parent, const char *title)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_set_width(c, 672);
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(c, COL_CARD, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(c, COL_CARD_BORDER, 0);
    lv_obj_set_style_border_width(c, 2, 0);
    lv_obj_set_style_radius(c, 18, 0);
    lv_obj_set_style_pad_all(c, 18, 0);
    lv_obj_set_style_pad_row(c, 14, 0);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    if (title) {
        label(c, &lv_font_montserrat_20, COL_MUTED, title);
    }
    return c;
}

static lv_obj_t *button(lv_obj_t *parent, const char *text, lv_color_t bg, int32_t w, int32_t h)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_bg_color(b, bg, 0);
    lv_obj_set_style_radius(b, 16, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_t *l = label(b, &lv_font_montserrat_24, COL_TEXT, text);
    lv_obj_center(l);
    return b;
}

static void on_back(lv_event_t *e)
{
    (void)e;
    ui_time_close();
}

static void on_zone(lv_event_t *e)
{
    (void)e;
    net_time_set_zone(lv_roller_get_selected(s_roller));
    refresh();
}

static void on_24h(lv_event_t *e)
{
    (void)e;
    uint32_t i = lv_buttonmatrix_get_selected_button(s_btnm_24h);
    if (i <= 1) {
        net_time_set_24h(i == 1);
        refresh();
    }
}

static void on_server_entered(const char *text, void *user)
{
    (void)user;
    if (net_time_set_server(text) == ESP_OK) {
        net_time_sync_now();
    }
    refresh();
}

static void on_server(lv_event_t *e)
{
    (void)e;
    char cur[64];
    net_time_get_server(cur, sizeof cur);
    ui_kbd_open("Time server", "An NTP server's name, e.g. pool.ntp.org or your router's address.", cur, false, 63,
                on_server_entered, NULL);
}

static void on_sync(lv_event_t *e)
{
    (void)e;
    net_time_sync_now();
    lv_label_set_text(s_lbl_sync, wifi_manager_is_connected() ? "Asking the time server..." : "Waiting for Wi-Fi");
}

static void refresh(void)
{
    if (!ui_time_shown()) {
        return;
    }
    char clock[16], date[32], server[64], line[128];
    net_time_format_clock(clock, sizeof clock);
    net_time_format_date(date, sizeof date);
    net_time_get_server(server, sizeof server);
    lv_label_set_text(s_lbl_clock, clock);
    lv_label_set_text(s_lbl_date, date[0] ? date : "Date not known yet");
    lv_label_set_text(s_lbl_server, server);

    time_t last = net_time_last_sync();
    lv_color_t col = COL_MUTED;
    if (last) {
        long ago = (long)(time(NULL) - last);
        if (ago < 90) {
            snprintf(line, sizeof line, "Set from %s just now", server);
        } else if (ago < 5400) {
            snprintf(line, sizeof line, "Set from %s %ld min ago", server, ago / 60);
        } else {
            snprintf(line, sizeof line, "Set from %s %ld h ago", server, ago / 3600);
        }
        col = COL_OK;
    } else if (!wifi_manager_is_enabled()) {
        snprintf(line, sizeof line, "Wi-Fi is off: the clock is set over Wi-Fi.");
        col = COL_WARN;
    } else if (!wifi_manager_is_connected()) {
        snprintf(line, sizeof line, "Waiting for Wi-Fi to set the clock");
        col = COL_WARN;
    } else {
        snprintf(line, sizeof line, "Asking %s...", server);
    }
    lv_label_set_text(s_lbl_sync, line);
    lv_obj_set_style_text_color(s_lbl_sync, col, 0);
}

static void on_timer(lv_timer_t *t)
{
    (void)t;
    refresh();
}

void ui_time_create(lv_obj_t *scr)
{
    s_page = lv_obj_create(scr);
    lv_obj_remove_style_all(s_page);
    lv_obj_set_size(s_page, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_page, COL_BG, 0);
    lv_obj_set_style_bg_opa(s_page, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_page, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scroll_dir(s_page, LV_DIR_VER);
    lv_obj_set_flex_flow(s_page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_page, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_bottom(s_page, 40, 0);
    lv_obj_set_style_pad_row(s_page, 20, 0);
    lv_obj_add_flag(s_page, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *title = label(s_page, &lv_font_montserrat_28, COL_TEXT, "DATE & TIME");
    lv_obj_add_flag(title, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_set_pos(title, 24, 36);
    lv_obj_t *back = button(s_page, "BACK", COL_BTN, 180, 72);
    lv_obj_add_flag(back, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_align(back, LV_ALIGN_TOP_RIGHT, -24, 20);
    lv_obj_add_event_cb(back, on_back, LV_EVENT_CLICKED, NULL);
    lv_obj_t *spacer = lv_obj_create(s_page);           /* (the header's room) */
    lv_obj_remove_style_all(spacer);
    lv_obj_set_size(spacer, 10, 80);

    /* the clock */
    lv_obj_t *cc = card(s_page, NULL);
    lv_obj_set_flex_align(cc, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_lbl_clock = label(cc, &lv_font_montserrat_48, COL_TEXT, "--:--");
    s_lbl_date = label(cc, &lv_font_montserrat_24, COL_TEXT, "");
    s_lbl_sync = label(cc, &lv_font_montserrat_18, COL_MUTED, "");
    lv_obj_t *sync = button(cc, "SET IT NOW", COL_BTN_DARK, 300, 70);
    lv_obj_add_event_cb(sync, on_sync, LV_EVENT_CLICKED, NULL);

    /* the zone */
    lv_obj_t *cz = card(s_page, "TIME ZONE");
    s_roller = lv_roller_create(cz);
    {
        static char opts[1024];
        size_t at = 0;
        for (size_t i = 0; i < net_time_zone_count(); i++) {
            int n = snprintf(opts + at, sizeof opts - at, "%s%s", i ? "\n" : "", net_time_zone(i)->label);
            if (n < 0 || (size_t)n >= sizeof opts - at) {
                break;
            }
            at += (size_t)n;
        }
        lv_roller_set_options(s_roller, opts, LV_ROLLER_MODE_NORMAL);
    }
    lv_obj_set_width(s_roller, 632);
    lv_obj_set_style_text_font(s_roller, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(s_roller, COL_MUTED, 0);
    lv_obj_set_style_bg_color(s_roller, COL_BG, 0);
    lv_obj_set_style_border_color(s_roller, COL_CARD_BORDER, 0);
    lv_obj_set_style_text_line_space(s_roller, 22, 0);
    lv_obj_set_style_bg_color(s_roller, COL_BTN, LV_PART_SELECTED);
    lv_obj_set_style_text_color(s_roller, COL_TEXT, LV_PART_SELECTED);
    lv_obj_set_style_text_font(s_roller, &lv_font_montserrat_24, LV_PART_SELECTED);
    lv_roller_set_visible_row_count(s_roller, 5);           /* (after the font and spacing) */
    lv_obj_add_event_cb(s_roller, on_zone, LV_EVENT_VALUE_CHANGED, NULL);

    /* 12 / 24 h */
    lv_obj_t *ch = card(s_page, "CLOCK");
    s_btnm_24h = lv_buttonmatrix_create(ch);
    lv_buttonmatrix_set_map(s_btnm_24h, H24_MAP);
    lv_buttonmatrix_set_button_ctrl_all(s_btnm_24h, LV_BUTTONMATRIX_CTRL_CHECKABLE);
    lv_buttonmatrix_set_one_checked(s_btnm_24h, true);
    lv_obj_set_size(s_btnm_24h, 632, 90);
    lv_obj_set_style_bg_opa(s_btnm_24h, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_btnm_24h, 0, 0);
    lv_obj_set_style_pad_all(s_btnm_24h, 0, 0);
    lv_obj_set_style_pad_column(s_btnm_24h, 10, 0);
    lv_obj_set_style_text_font(s_btnm_24h, &lv_font_montserrat_22, LV_PART_ITEMS);
    lv_obj_set_style_text_color(s_btnm_24h, COL_TEXT, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(s_btnm_24h, COL_BTN_DARK, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(s_btnm_24h, COL_BTN, LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_radius(s_btnm_24h, 14, LV_PART_ITEMS);
    lv_obj_add_event_cb(s_btnm_24h, on_24h, LV_EVENT_VALUE_CHANGED, NULL);

    /* the server */
    lv_obj_t *cs = card(s_page, "TIME SERVER");
    lv_obj_t *srow = lv_obj_create(cs);
    lv_obj_remove_style_all(srow);
    lv_obj_set_size(srow, 632, 70);
    s_lbl_server = label(srow, &lv_font_montserrat_24, COL_TEXT, "");
    lv_obj_set_width(s_lbl_server, 420);
    lv_label_set_long_mode(s_lbl_server, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(s_lbl_server, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_t *chg = button(srow, "CHANGE", COL_BTN_DARK, 180, 70);
    lv_obj_align(chg, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(chg, on_server, LV_EVENT_CLICKED, NULL);
    label(cs, &lv_font_montserrat_18, COL_MUTED, "Asked when Wi-Fi joins, then every hour.");

    lv_obj_t *note = label(s_page, &lv_font_montserrat_18, COL_MUTED,
                           "This board keeps no time with the power off:\n"
                           "after a power cut the clock comes back with Wi-Fi.");
    lv_obj_set_width(note, 672);
    lv_obj_set_style_text_align(note, LV_TEXT_ALIGN_CENTER, 0);

    lv_timer_create(on_timer, 1000, NULL);
}

static void on_nav(lv_event_t *e)
{
    (void)e;
    ui_time_open();
}

lv_obj_t *ui_time_add_button(lv_obj_t *row)
{
    return ui_main_nav_button(row, NULL, "Date & Time", on_nav);
}

void ui_time_open(void)
{
    if (s_page == NULL) {
        return;
    }
    lv_roller_set_selected(s_roller, (uint32_t)net_time_get_zone(), LV_ANIM_OFF);
    bool h24 = net_time_get_24h();
    lv_buttonmatrix_set_button_ctrl(s_btnm_24h, h24 ? 1 : 0, LV_BUTTONMATRIX_CTRL_CHECKED);
    lv_buttonmatrix_clear_button_ctrl(s_btnm_24h, h24 ? 0 : 1, LV_BUTTONMATRIX_CTRL_CHECKED);
    lv_obj_scroll_to_y(s_page, 0, LV_ANIM_OFF);
    lv_obj_remove_flag(s_page, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_page);
    refresh();
}

void ui_time_close(void)
{
    ui_kbd_close();
    if (s_page) {
        lv_obj_add_flag(s_page, LV_OBJ_FLAG_HIDDEN);
    }
}

bool ui_time_shown(void)
{
    return s_page && !lv_obj_has_flag(s_page, LV_OBJ_FLAG_HIDDEN);
}
