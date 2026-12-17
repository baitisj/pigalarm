/* The SCREEN MIRROR page, opened from Settings: the web mirror on or off, its address, and its
   password (typed on the shared on-screen keyboard, ui_kbd). The mirror itself is
   screen_mirror.c; every change here is saved there at once. */
#include "ui_mirror.h"

#include <stdio.h>
#include <string.h>
#include "screen_mirror.h"
#include "ui_kbd.h"
#include "ui_main.h"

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
static lv_obj_t *s_sw;
static lv_obj_t *s_lbl_url;
static lv_obj_t *s_lbl_url_note;
static lv_obj_t *s_lbl_pass;
static lv_obj_t *s_btn_clear;
static lv_timer_t *s_timer;

static lv_obj_t *card(lv_obj_t *parent, int32_t y, int32_t h, const char *title)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_set_pos(c, 24, y);
    lv_obj_set_size(c, 672, h);
    lv_obj_set_style_bg_color(c, COL_CARD, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(c, COL_CARD_BORDER, 0);
    lv_obj_set_style_border_width(c, 2, 0);
    lv_obj_set_style_radius(c, 18, 0);
    lv_obj_set_style_pad_all(c, 18, 0);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *t = lv_label_create(c);
    lv_label_set_text(t, title);
    lv_obj_set_style_text_font(t, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(t, COL_MUTED, 0);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);
    return c;
}

static lv_obj_t *label(lv_obj_t *parent, const char *text, const lv_font_t *font, lv_color_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    return l;
}

static lv_obj_t *button(lv_obj_t *parent, const char *text, lv_color_t color, int32_t w, int32_t h,
                        lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_bg_color(b, color, 0);
    lv_obj_set_style_radius(b, 16, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = label(b, text, &lv_font_montserrat_24, COL_TEXT);
    lv_obj_center(l);
    return b;
}

static void refresh(void)
{
    bool on = screen_mirror_enabled();
    if (on) {
        lv_obj_add_state(s_sw, LV_STATE_CHECKED);
    } else {
        lv_obj_remove_state(s_sw, LV_STATE_CHECKED);
    }

    char url[40];
    screen_mirror_url(url, sizeof url);
    if (!on) {
        lv_label_set_text(s_lbl_url, "Off");
        lv_obj_set_style_text_color(s_lbl_url, COL_MUTED, 0);
        lv_label_set_text(s_lbl_url_note, "Turn it on above to see this screen in a web browser.");
    } else if (!url[0]) {
        lv_label_set_text(s_lbl_url, "Waiting for Wi-Fi");
        lv_obj_set_style_text_color(s_lbl_url, COL_WARN, 0);
        lv_label_set_text(s_lbl_url_note, "The address shows here once Wi-Fi connects.");
    } else {
        lv_label_set_text(s_lbl_url, url);
        lv_obj_set_style_text_color(s_lbl_url, COL_ACCENT, 0);
        lv_label_set_text(s_lbl_url_note, "Open it in a browser on the same Wi-Fi.\nTaps there work like taps here.");
    }

    if (screen_mirror_has_password()) {
        lv_label_set_text(s_lbl_pass, "Set. The browser asks for it\n(any user name).");
        lv_obj_set_style_text_color(s_lbl_pass, COL_OK, 0);
        lv_obj_remove_flag(s_btn_clear, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_label_set_text(s_lbl_pass, "None. Anyone on the Wi-Fi can see\nand touch the screen.");
        lv_obj_set_style_text_color(s_lbl_pass, COL_MUTED, 0);
        lv_obj_add_flag(s_btn_clear, LV_OBJ_FLAG_HIDDEN);
    }
}

static void on_timer(lv_timer_t *t)
{
    (void)t;
    if (ui_mirror_shown()) {
        refresh();                        /* the address appears when Wi-Fi connects */
    }
}

static void on_switch(lv_event_t *e)
{
    (void)e;
    bool want = lv_obj_has_state(s_sw, LV_STATE_CHECKED);
    screen_mirror_set_enabled(want);      /* on a failure (no PSRAM) refresh shows it still off */
    refresh();
}

static void on_pass_ok(const char *text, void *user)
{
    (void)user;
    screen_mirror_set_password(text);     /* "" (OK on an empty field) removes it */
    refresh();
}

static void on_set_pass(lv_event_t *e)
{
    (void)e;
    ui_kbd_open("MIRROR PASSWORD", "The web browser asks for this. Empty: no password.", "", true,
                SCREEN_MIRROR_PASS_MAX, on_pass_ok, NULL);
}

static void on_clear_pass(lv_event_t *e)
{
    (void)e;
    screen_mirror_set_password("");
    refresh();
}

static void on_back(lv_event_t *e)
{
    (void)e;
    ui_mirror_show(false);
}

static void on_open(lv_event_t *e)
{
    (void)e;
    ui_mirror_show(true);
}

void ui_mirror_create(lv_obj_t *scr)
{
    s_page = lv_obj_create(scr);
    lv_obj_remove_style_all(s_page);
    lv_obj_set_size(s_page, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_page, COL_BG, 0);
    lv_obj_set_style_bg_opa(s_page, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_page, LV_OBJ_FLAG_CLICKABLE);       /* taps don't fall through */
    lv_obj_remove_flag(s_page, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_page, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *title = label(s_page, LV_SYMBOL_EYE_OPEN "  SCREEN MIRROR", &lv_font_montserrat_28, COL_TEXT);
    lv_obj_set_pos(title, 24, 36);
    lv_obj_t *back = button(s_page, "BACK", COL_BTN, 180, 72, on_back);
    lv_obj_align(back, LV_ALIGN_TOP_RIGHT, -24, 20);

    /* on / off */
    lv_obj_t *c_on = card(s_page, 120, 200, "MIRROR ON THE WI-FI");
    lv_obj_t *sub = label(c_on, "This screen in a web browser on the same\nWi-Fi, with touches.",
                          &lv_font_montserrat_18, COL_MUTED);
    lv_obj_align(sub, LV_ALIGN_TOP_LEFT, 0, 40);
    s_sw = lv_switch_create(c_on);
    lv_obj_set_size(s_sw, 140, 70);
    lv_obj_align(s_sw, LV_ALIGN_RIGHT_MID, 0, 10);
    lv_obj_set_style_bg_color(s_sw, COL_BTN_DARK, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_sw, COL_OK, LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_add_event_cb(s_sw, on_switch, LV_EVENT_VALUE_CHANGED, NULL);

    /* the address */
    lv_obj_t *c_url = card(s_page, 340, 230, "ADDRESS");
    s_lbl_url = label(c_url, "", &lv_font_montserrat_36, COL_ACCENT);
    lv_obj_align(s_lbl_url, LV_ALIGN_TOP_LEFT, 0, 44);
    s_lbl_url_note = label(c_url, "", &lv_font_montserrat_18, COL_MUTED);
    lv_obj_align(s_lbl_url_note, LV_ALIGN_TOP_LEFT, 0, 120);

    /* the password */
    lv_obj_t *c_pass = card(s_page, 590, 300, "PASSWORD");
    s_lbl_pass = label(c_pass, "", &lv_font_montserrat_22, COL_MUTED);
    lv_obj_align(s_lbl_pass, LV_ALIGN_TOP_LEFT, 0, 44);
    lv_obj_t *set = button(c_pass, "SET PASSWORD", COL_BTN, 300, 80, on_set_pass);
    lv_obj_align(set, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    s_btn_clear = button(c_pass, "REMOVE", COL_BTN_DARK, 220, 80, on_clear_pass);
    lv_obj_align(s_btn_clear, LV_ALIGN_BOTTOM_RIGHT, 0, 0);

    lv_obj_t *note = label(s_page, "Saved on the device; kept through restarts.", &lv_font_montserrat_18, COL_MUTED);
    lv_obj_align(note, LV_ALIGN_TOP_MID, 0, 920);

    s_timer = lv_timer_create(on_timer, 1000, NULL);
}

lv_obj_t *ui_mirror_add_button(lv_obj_t *parent)
{
    return ui_main_nav_button(parent, LV_SYMBOL_EYE_OPEN, "Mirror", on_open);
}

void ui_mirror_show(bool show)
{
    if (!s_page) {
        return;
    }
    if (show) {
        refresh();
        lv_obj_remove_flag(s_page, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(s_page);
    } else {
        ui_kbd_close();
        lv_obj_add_flag(s_page, LV_OBJ_FLAG_HIDDEN);
    }
}

bool ui_mirror_shown(void)
{
    return s_page && !lv_obj_has_flag(s_page, LV_OBJ_FLAG_HIDDEN);
}
