#include "ui_ntfy.h"

#include <stdio.h>
#include <string.h>
#include "app_config.h"
#include "ntfy_client.h"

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
#define COL_FIELD       lv_color_hex(0x0F172A)

#define QR_PX 300

typedef enum {
    FIELD_URL,
    FIELD_TOPIC,
    FIELD_TOKEN,
    FIELD_COUNT,
} field_t;

static const char *FIELD_NAME[FIELD_COUNT] = {
    "SERVER",
    "TOPIC",
    "TOKEN",
};

static lv_obj_t *s_page;
static lv_obj_t *s_sw;
static lv_obj_t *s_lbl_status;
static lv_obj_t *s_lbl_fields_title;
static lv_obj_t *s_ta[FIELD_COUNT];
static lv_obj_t *s_qr;
static lv_obj_t *s_lbl_topic;
static lv_obj_t *s_lbl_server;
static lv_obj_t *s_btn_new;
static lv_obj_t *s_lbl_new;
static lv_obj_t *s_lbl_test;
static lv_obj_t *s_kb;
static lv_timer_t *s_timer;
static uint32_t s_new_armed_ms;         /* NEW TOPIC tapped once: a second tap within 4 s makes it */
static uint32_t s_test_note_ms;
static char s_qr_text[NTFY_URL_MAX + NTFY_TOPIC_MAX + 2];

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

static lv_obj_t *label(lv_obj_t *parent, const char *text, const lv_font_t *font, lv_color_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    return l;
}

static lv_obj_t *button(lv_obj_t *parent, const char *text, lv_color_t color, lv_event_cb_t cb, lv_obj_t **lbl_out)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_style_bg_color(b, color, 0);
    lv_obj_set_style_radius(b, 16, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = label(b, text, &lv_font_montserrat_24, COL_TEXT);
    lv_obj_center(l);
    if (lbl_out) {
        *lbl_out = l;
    }
    return b;
}

/* "45 s", "3 min", "2 h 5 min" */
static void fmt_age(char *out, size_t size, uint32_t s)
{
    if (s < 60) {
        snprintf(out, size, "%lu s", (unsigned long)s);
    } else if (s < 3600) {
        snprintf(out, size, "%lu min", (unsigned long)(s / 60));
    } else {
        snprintf(out, size, "%lu h %lu min", (unsigned long)(s / 3600), (unsigned long)((s % 3600) / 60));
    }
}

static void refresh_status(void)
{
    ntfy_status_t st;
    ntfy_client_get_status(&st);
    char buf[200], age[24];
    lv_color_t col = COL_MUTED;

    if (!st.enabled) {
        snprintf(buf, sizeof(buf), "Off. Alarms go to the radio only.\nSEND TEST still works.");
    } else if (!st.wifi) {
        snprintf(buf, sizeof(buf), "On, but no Wi-Fi. %u waiting:\nthey go out when Wi-Fi connects.",
                 (unsigned)st.pending);
        col = COL_WARN;
    } else if (st.pending && st.last_error[0]) {
        snprintf(buf, sizeof(buf), "Not delivered yet (%s).\n%u waiting, next try in %lu s.", st.last_error,
                 (unsigned)st.pending, (unsigned long)st.retry_in_s);
        col = COL_WARN;
    } else if (st.last_error[0]) {
        snprintf(buf, sizeof(buf), "Last message refused (%s).\nCheck the topic and token.", st.last_error);
        col = COL_ALARM;
    } else if (st.pending) {
        snprintf(buf, sizeof(buf), "Sending %u...", (unsigned)st.pending);
        col = COL_ACCENT;
    } else if (st.last_ok_age_s != UINT32_MAX) {
        fmt_age(age, sizeof(age), st.last_ok_age_s);
        snprintf(buf, sizeof(buf), "Working. Last delivered %s ago.\n%lu sent since restart.", age,
                 (unsigned long)st.sent);
        col = COL_OK;
    } else {
        snprintf(buf, sizeof(buf), "On, Wi-Fi up. Nothing sent yet:\ntap SEND TEST to try it.");
        col = COL_OK;
    }
    lv_label_set_text(s_lbl_status, buf);
    lv_obj_set_style_text_color(s_lbl_status, col, 0);

    uint32_t now = lv_tick_get();
    if (s_new_armed_ms && now - s_new_armed_ms > 4000) {
        s_new_armed_ms = 0;
        lv_label_set_text(s_lbl_new, "NEW TOPIC");
        lv_obj_set_style_bg_color(s_btn_new, COL_BTN_DARK, 0);
    }
    if (s_test_note_ms && now - s_test_note_ms > 4000) {
        s_test_note_ms = 0;
        lv_label_set_text(s_lbl_test, LV_SYMBOL_UPLOAD "  SEND TEST");
    }
}

/* The fields, the QR code and the topic text from the saved settings */
static void load(void)
{
    pigalarm_ntfy_settings_t n;
    app_config_get_ntfy(&n);
    if (n.enabled) {
        lv_obj_add_state(s_sw, LV_STATE_CHECKED);
    } else {
        lv_obj_remove_state(s_sw, LV_STATE_CHECKED);
    }
    lv_textarea_set_text(s_ta[FIELD_URL], n.url);
    lv_textarea_set_text(s_ta[FIELD_TOPIC], n.topic);
    lv_textarea_set_text(s_ta[FIELD_TOKEN], n.token);

    snprintf(s_qr_text, sizeof(s_qr_text), "%s/%s", n.url, n.topic);
    lv_qrcode_update(s_qr, s_qr_text, (uint32_t)strlen(s_qr_text));
    lv_label_set_text(s_lbl_topic, n.topic);
    const char *host = strstr(n.url, "://");
    lv_label_set_text_fmt(s_lbl_server, "on %s", host ? host + 3 : n.url);

    s_new_armed_ms = 0;
    lv_label_set_text(s_lbl_new, "NEW TOPIC");
    lv_obj_set_style_bg_color(s_btn_new, COL_BTN_DARK, 0);

    lv_label_set_text(s_lbl_fields_title, "SERVER, TOPIC AND ACCESS TOKEN");
    lv_obj_set_style_text_color(s_lbl_fields_title, COL_MUTED, 0);
    for (int i = 0; i < FIELD_COUNT; i++) {
        lv_obj_set_style_border_color(s_ta[i], COL_CARD_BORDER, 0);
    }
    refresh_status();
}

static void kb_close(void)
{
    lv_obj_t *ta = lv_keyboard_get_textarea(s_kb);
    if (ta) {
        lv_obj_remove_state(ta, LV_STATE_FOCUSED);
    }
    lv_keyboard_set_textarea(s_kb, NULL);
    lv_obj_add_flag(s_kb, LV_OBJ_FLAG_HIDDEN);
}

static void field_error(field_t f, const char *msg)
{
    lv_label_set_text(s_lbl_fields_title, msg);
    lv_obj_set_style_text_color(s_lbl_fields_title, COL_ALARM, 0);
    lv_obj_set_style_border_color(s_ta[f], COL_ALARM, 0);
}

static void on_field(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t *ta = lv_event_get_target_obj(e);
    field_t f = (field_t)(uintptr_t)lv_event_get_user_data(e);

    if (code == LV_EVENT_FOCUSED) {
        lv_keyboard_set_textarea(s_kb, ta);
        lv_keyboard_set_mode(s_kb, LV_KEYBOARD_MODE_TEXT_LOWER);
        lv_obj_remove_flag(s_kb, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(s_kb);
        lv_obj_set_style_border_color(ta, COL_ACCENT, 0);
    } else if (code == LV_EVENT_CANCEL) {
        kb_close();
        load();                             /* put back what was saved */
    } else if (code == LV_EVENT_READY) {
        const char *text = lv_textarea_get_text(ta);
        esp_err_t err = ESP_OK;
        switch (f) {
        case FIELD_URL:
            err = app_config_set_ntfy_url(text);
            if (err == ESP_ERR_INVALID_ARG) {
                field_error(f, "SERVER: https://host or http://host:port");
                return;
            }
            ntfy_client_flush();            /* waiting messages were for the old server */
            break;
        case FIELD_TOPIC:
            err = app_config_set_ntfy_topic(text);
            if (err == ESP_ERR_INVALID_ARG) {
                field_error(f, "TOPIC: letters, digits, - and _ (up to 64)");
                return;
            }
            ntfy_client_flush();
            break;
        case FIELD_TOKEN:
            err = app_config_set_ntfy_token(text);
            if (err == ESP_ERR_INVALID_ARG) {
                field_error(f, "TOKEN: no spaces or quotes");
                return;
            }
            break;
        default:
            break;
        }
        kb_close();
        load();
    }
}

static void on_switch(lv_event_t *e)
{
    (void)e;
    bool on = lv_obj_has_state(s_sw, LV_STATE_CHECKED);
    app_config_set_ntfy_enabled(on);
    if (!on) {
        ntfy_client_flush();
    }
    refresh_status();
}

static void on_new_topic(lv_event_t *e)
{
    (void)e;
    if (!s_new_armed_ms) {
        s_new_armed_ms = lv_tick_get();
        if (s_new_armed_ms == 0) {
            s_new_armed_ms = 1;
        }
        lv_label_set_text(s_lbl_new, "SURE? TAP AGAIN");
        lv_obj_set_style_bg_color(s_btn_new, COL_ALARM, 0);
        return;
    }
    s_new_armed_ms = 0;
    lv_label_set_text(s_lbl_new, "NEW TOPIC");
    lv_obj_set_style_bg_color(s_btn_new, COL_BTN_DARK, 0);
    app_config_new_ntfy_topic(NULL, 0);
    ntfy_client_flush();
    kb_close();
    load();
}

static void on_test(lv_event_t *e)
{
    (void)e;
    ntfy_client_send_test();
    lv_label_set_text(s_lbl_test, LV_SYMBOL_OK "  TEST QUEUED: WATCH YOUR PHONE");
    s_test_note_ms = lv_tick_get();
    if (s_test_note_ms == 0) {
        s_test_note_ms = 1;
    }
    refresh_status();
}

static void on_done(lv_event_t *e)
{
    (void)e;
    ui_ntfy_show(false);
}

static void on_open(lv_event_t *e)
{
    (void)e;
    ui_ntfy_show(true);
}

static void on_timer(lv_timer_t *t)
{
    (void)t;
    if (ui_ntfy_shown()) {
        refresh_status();
    }
}

static void field_row(lv_obj_t *parent, field_t f, int32_t y)
{
    lv_obj_t *l = label(parent, FIELD_NAME[f], &lv_font_montserrat_20, COL_MUTED);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, 0, y + 20);

    lv_obj_t *ta = lv_textarea_create(parent);
    lv_textarea_set_one_line(ta, true);
    lv_obj_set_size(ta, 492, 64);
    lv_obj_align(ta, LV_ALIGN_TOP_LEFT, 140, y);
    lv_obj_set_style_text_font(ta, &lv_font_montserrat_22, 0);
    lv_obj_set_style_text_color(ta, COL_TEXT, 0);
    lv_obj_set_style_bg_color(ta, COL_FIELD, 0);
    lv_obj_set_style_border_color(ta, COL_CARD_BORDER, 0);
    lv_obj_set_style_border_width(ta, 2, 0);
    lv_obj_set_style_radius(ta, 12, 0);
    lv_obj_set_style_pad_top(ta, 17, 0);
    lv_obj_set_style_pad_left(ta, 14, 0);
    lv_obj_set_style_text_color(ta, COL_MUTED, LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_add_event_cb(ta, on_field, LV_EVENT_ALL, (void *)(uintptr_t)f);
    switch (f) {
    case FIELD_URL:
        lv_textarea_set_max_length(ta, NTFY_URL_MAX - 1);
        lv_textarea_set_placeholder_text(ta, "https://ntfy.sh");
        break;
    case FIELD_TOPIC:
        lv_textarea_set_max_length(ta, NTFY_TOPIC_MAX - 1);
        lv_textarea_set_accepted_chars(ta, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_");
        break;
    case FIELD_TOKEN:
        lv_textarea_set_max_length(ta, NTFY_TOKEN_MAX - 1);
        lv_textarea_set_password_mode(ta, true);
        lv_textarea_set_placeholder_text(ta, "none (only if the server needs one)");
        break;
    default:
        break;
    }
    s_ta[f] = ta;
}

void ui_ntfy_create(lv_obj_t *scr)
{
    s_page = lv_obj_create(scr);
    lv_obj_remove_style_all(s_page);
    lv_obj_set_size(s_page, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_page, COL_BG, 0);
    lv_obj_set_style_bg_opa(s_page, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_page, LV_OBJ_FLAG_CLICKABLE);        /* taps don't fall through */
    lv_obj_remove_flag(s_page, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_page, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *title = label(s_page, LV_SYMBOL_BELL "  PHONE ALERTS", &lv_font_montserrat_28, COL_TEXT);
    lv_obj_set_pos(title, 24, 36);

    lv_obj_t *done = button(s_page, "DONE", COL_BTN, on_done, NULL);
    lv_obj_set_size(done, 180, 72);
    lv_obj_align(done, LV_ALIGN_TOP_RIGHT, -24, 20);

    /* on/off and how it's going */
    lv_obj_t *c1 = card(s_page, 24, 120, 672, 190);
    lv_obj_t *t1 = label(c1, "SEND ALARMS TO PHONES (ntfy)", &lv_font_montserrat_20, COL_MUTED);
    lv_obj_align(t1, LV_ALIGN_TOP_LEFT, 0, 0);
    s_sw = lv_switch_create(c1);
    lv_obj_set_size(s_sw, 120, 60);
    lv_obj_align(s_sw, LV_ALIGN_TOP_RIGHT, 0, -6);
    lv_obj_set_style_bg_color(s_sw, COL_BTN_DARK, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_sw, COL_OK, LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_add_event_cb(s_sw, on_switch, LV_EVENT_VALUE_CHANGED, NULL);
    s_lbl_status = label(c1, "", &lv_font_montserrat_22, COL_MUTED);
    lv_obj_set_width(s_lbl_status, 632);
    lv_obj_align(s_lbl_status, LV_ALIGN_TOP_LEFT, 0, 70);

    /* where they go */
    lv_obj_t *c2 = card(s_page, 24, 330, 672, 330);
    s_lbl_fields_title = label(c2, "", &lv_font_montserrat_20, COL_MUTED);
    lv_obj_align(s_lbl_fields_title, LV_ALIGN_TOP_LEFT, 0, 0);
    field_row(c2, FIELD_URL, 40);
    field_row(c2, FIELD_TOPIC, 130);
    field_row(c2, FIELD_TOKEN, 220);

    /* subscribing */
    lv_obj_t *c3 = card(s_page, 24, 680, 672, 440);
    lv_obj_t *t3 = label(c3, "SUBSCRIBE A PHONE", &lv_font_montserrat_20, COL_MUTED);
    lv_obj_align(t3, LV_ALIGN_TOP_LEFT, 0, 0);
    s_qr = lv_qrcode_create(c3);
    lv_qrcode_set_size(s_qr, QR_PX);
    lv_qrcode_set_dark_color(s_qr, lv_color_black());
    lv_qrcode_set_light_color(s_qr, lv_color_white());
    lv_obj_set_style_border_color(s_qr, lv_color_white(), 0);
    lv_obj_set_style_border_width(s_qr, 14, 0);
    lv_obj_align(s_qr, LV_ALIGN_TOP_LEFT, 0, 44);

    lv_obj_t *how = label(c3, "1. Install the ntfy app\n    (Android or iPhone).\n2. Scan the code, or\n    subscribe to:",
                          &lv_font_montserrat_20, COL_TEXT);
    lv_obj_align(how, LV_ALIGN_TOP_LEFT, QR_PX + 46, 44);
    s_lbl_topic = label(c3, "", &lv_font_montserrat_22, COL_ACCENT);
    lv_label_set_long_mode(s_lbl_topic, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_lbl_topic, 632 - QR_PX - 46);
    lv_obj_align(s_lbl_topic, LV_ALIGN_TOP_LEFT, QR_PX + 46, 160);
    s_lbl_server = label(c3, "", &lv_font_montserrat_20, COL_MUTED);
    lv_obj_align(s_lbl_server, LV_ALIGN_TOP_LEFT, QR_PX + 46, 230);

    s_btn_new = button(c3, "NEW TOPIC", COL_BTN_DARK, on_new_topic, &s_lbl_new);
    lv_obj_set_size(s_btn_new, 632 - QR_PX - 46, 72);
    lv_obj_align(s_btn_new, LV_ALIGN_TOP_LEFT, QR_PX + 46, 290);
    lv_obj_set_style_text_font(s_lbl_new, &lv_font_montserrat_22, 0);
    lv_obj_t *note = label(c3, "Phones on the old topic\nstop getting alarms.", &lv_font_montserrat_16, COL_MUTED);
    lv_obj_align(note, LV_ALIGN_TOP_LEFT, QR_PX + 46, 368);

    lv_obj_t *test = button(s_page, LV_SYMBOL_UPLOAD "  SEND TEST", COL_BTN, on_test, &s_lbl_test);
    lv_obj_set_size(test, 672, 100);
    lv_obj_set_pos(test, 24, 1140);

    s_kb = lv_keyboard_create(s_page);
    lv_obj_set_size(s_kb, LV_PCT(100), 440);
    lv_obj_align(s_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_text_font(s_kb, &lv_font_montserrat_24, LV_PART_ITEMS);
    lv_obj_add_flag(s_kb, LV_OBJ_FLAG_HIDDEN);

    s_timer = lv_timer_create(on_timer, 1000, NULL);
}

lv_obj_t *ui_ntfy_add_button(lv_obj_t *parent)
{
    lv_obj_t *b = button(parent, LV_SYMBOL_BELL "  PHONE ALERTS", COL_BTN, on_open, NULL);
    lv_obj_set_size(b, 300, 80);
    return b;
}

void ui_ntfy_show(bool show)
{
    if (!s_page) {
        return;
    }
    if (show) {
        load();
        lv_obj_remove_flag(s_page, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(s_page);
    } else {
        kb_close();
        lv_obj_add_flag(s_page, LV_OBJ_FLAG_HIDDEN);
    }
}

bool ui_ntfy_shown(void)
{
    return s_page && !lv_obj_has_flag(s_page, LV_OBJ_FLAG_HIDDEN);
}
