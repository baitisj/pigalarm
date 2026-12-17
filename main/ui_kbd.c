#include "ui_kbd.h"

#include <string.h>
#include "lvgl.h"

#define COL_BG       lv_color_hex(0x0F172A)
#define COL_TEXT     lv_color_hex(0xF8FAFC)
#define COL_MUTED    lv_color_hex(0x94A3B8)
#define COL_CARD     lv_color_hex(0x1E293B)
#define COL_BORDER   lv_color_hex(0x334155)
#define COL_BTN      lv_color_hex(0x2563EB)
#define COL_BTN_DARK lv_color_hex(0x334155)
#define COL_ACCENT   lv_color_hex(0x38BDF8)

#define TEXT_MAX 128

static lv_obj_t *s_dlg, *s_title, *s_hint, *s_ta, *s_btn_show, *s_lbl_show, *s_kb;
static ui_kbd_done_cb_t s_cb;
static void *s_user;

void ui_kbd_close(void)
{
    if (s_dlg) {
        lv_obj_add_flag(s_dlg, LV_OBJ_FLAG_HIDDEN);
        lv_textarea_set_text(s_ta, "");     /* (no password left behind in the widget) */
    }
    s_cb = NULL;
    s_user = NULL;
}

static void finish(void)
{
    char text[TEXT_MAX + 1];
    const char *t = lv_textarea_get_text(s_ta);
    strncpy(text, t ? t : "", TEXT_MAX);
    text[TEXT_MAX] = '\0';
    ui_kbd_done_cb_t cb = s_cb;
    void *user = s_user;
    ui_kbd_close();
    if (cb) {
        cb(text, user);
    }
    memset(text, 0, sizeof text);
}

static void on_ok(lv_event_t *e)
{
    (void)e;
    finish();
}

static void on_cancel(lv_event_t *e)
{
    (void)e;
    ui_kbd_close();
}

static void on_show(lv_event_t *e)
{
    (void)e;
    bool hidden = lv_textarea_get_password_mode(s_ta);
    lv_textarea_set_password_mode(s_ta, !hidden);
    lv_label_set_text(s_lbl_show, hidden ? "HIDE" : "SHOW");
}

static lv_obj_t *button(lv_obj_t *parent, const char *text, lv_color_t bg, int32_t w, int32_t h, lv_event_cb_t cb,
                        lv_obj_t **lbl_out)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_bg_color(b, bg, 0);
    lv_obj_set_style_radius(b, 16, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(l, COL_TEXT, 0);
    lv_obj_center(l);
    if (lbl_out) {
        *lbl_out = l;
    }
    return b;
}

static void create(void)
{
    s_dlg = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(s_dlg);
    lv_obj_set_size(s_dlg, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_dlg, COL_BG, 0);
    lv_obj_set_style_bg_opa(s_dlg, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_dlg, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_dlg, LV_OBJ_FLAG_SCROLLABLE);

    s_title = lv_label_create(s_dlg);
    lv_obj_set_width(s_title, 672);
    lv_label_set_long_mode(s_title, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(s_title, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_title, COL_TEXT, 0);
    lv_obj_set_pos(s_title, 24, 36);

    s_hint = lv_label_create(s_dlg);
    lv_obj_set_width(s_hint, 672);
    lv_obj_set_style_text_font(s_hint, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(s_hint, COL_MUTED, 0);
    lv_obj_set_pos(s_hint, 24, 84);

    s_ta = lv_textarea_create(s_dlg);
    lv_textarea_set_one_line(s_ta, true);
    lv_obj_set_pos(s_ta, 24, 150);
    lv_obj_set_size(s_ta, 520, 84);
    lv_obj_set_style_text_font(s_ta, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_ta, COL_TEXT, 0);
    lv_obj_set_style_bg_color(s_ta, COL_CARD, 0);
    lv_obj_set_style_border_color(s_ta, COL_ACCENT, 0);
    lv_obj_set_style_border_width(s_ta, 2, 0);
    lv_obj_set_style_radius(s_ta, 14, 0);
    lv_obj_set_style_pad_all(s_ta, 20, 0);
    lv_obj_add_event_cb(s_ta, on_ok, LV_EVENT_READY, NULL);

    s_btn_show = button(s_dlg, "SHOW", COL_BTN_DARK, 136, 84, on_show, &s_lbl_show);
    lv_obj_set_pos(s_btn_show, 560, 150);

    lv_obj_t *cancel = button(s_dlg, "CANCEL", COL_BTN_DARK, 324, 84, on_cancel, NULL);
    lv_obj_set_pos(cancel, 24, 262);
    lv_obj_t *ok = button(s_dlg, "OK", COL_BTN, 324, 84, on_ok, NULL);
    lv_obj_set_pos(ok, 372, 262);

    s_kb = lv_keyboard_create(s_dlg);
    lv_obj_set_size(s_kb, LV_PCT(100), 560);
    lv_obj_align(s_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(s_kb, COL_CARD, 0);
    lv_obj_set_style_border_width(s_kb, 0, 0);
    lv_obj_set_style_pad_all(s_kb, 10, 0);
    lv_obj_set_style_pad_row(s_kb, 10, 0);
    lv_obj_set_style_pad_column(s_kb, 8, 0);
    lv_obj_set_style_text_font(s_kb, &lv_font_montserrat_28, LV_PART_ITEMS);
    lv_obj_set_style_text_color(s_kb, COL_TEXT, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(s_kb, COL_BTN_DARK, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(s_kb, lv_color_hex(0x475569), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(s_kb, COL_TEXT, LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_radius(s_kb, 12, LV_PART_ITEMS);
    lv_obj_add_event_cb(s_kb, on_ok, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(s_kb, on_cancel, LV_EVENT_CANCEL, NULL);
    lv_keyboard_set_textarea(s_kb, s_ta);
}

void ui_kbd_open(const char *title, const char *hint, const char *initial, bool password, size_t max_len,
                 ui_kbd_done_cb_t on_ok, void *user)
{
    if (s_dlg == NULL) {
        create();
    }
    s_cb = on_ok;
    s_user = user;
    lv_label_set_text(s_title, title ? title : "");
    lv_label_set_text(s_hint, hint ? hint : "");
    lv_textarea_set_max_length(s_ta, (uint32_t)(max_len ? (max_len < TEXT_MAX ? max_len : TEXT_MAX) : TEXT_MAX));
    lv_textarea_set_text(s_ta, initial ? initial : "");
    lv_textarea_set_password_mode(s_ta, password);
    lv_label_set_text(s_lbl_show, "SHOW");
    if (password) {
        lv_obj_remove_flag(s_btn_show, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_width(s_ta, 520);
    } else {
        lv_obj_add_flag(s_btn_show, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_width(s_ta, 672);
    }
    lv_keyboard_set_mode(s_kb, LV_KEYBOARD_MODE_TEXT_LOWER);
    lv_obj_add_state(s_ta, LV_STATE_FOCUSED);
    lv_obj_remove_flag(s_dlg, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_dlg);
}
