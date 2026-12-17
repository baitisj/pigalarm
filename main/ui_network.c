#include "ui_network.h"

#include <stdio.h>
#include <string.h>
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
#define COL_ALARM       lv_color_hex(0xEF4444)
#define COL_ACCENT      lv_color_hex(0x38BDF8)
#define COL_BTN         lv_color_hex(0x2563EB)
#define COL_BTN_DARK    lv_color_hex(0x334155)
#define COL_ROW         lv_color_hex(0x273449)

#define NEAR_ROWS 12
#define SCAN_EVERY_S 20
#define FORGET_ARM_MS 4000

static lv_obj_t *s_page;
static lv_obj_t *s_switch, *s_lbl_status, *s_lbl_status2;
static lv_obj_t *s_card_details;
static lv_obj_t *s_lbl_key[11], *s_lbl_val[11];
static lv_obj_t *s_lbl_scan;
static lv_obj_t *s_card_near, *s_card_saved, *s_btn_other;
static lv_obj_t *s_near_row[NEAR_ROWS], *s_near_ssid[NEAR_ROWS], *s_near_tag[NEAR_ROWS], *s_near_bars[NEAR_ROWS][4],
    *s_near_lock[NEAR_ROWS];
static lv_obj_t *s_saved_row[WIFI_MGR_SAVED_MAX], *s_saved_ssid[WIFI_MGR_SAVED_MAX], *s_saved_tag[WIFI_MGR_SAVED_MAX],
    *s_saved_forget[WIFI_MGR_SAVED_MAX], *s_saved_forget_lbl[WIFI_MGR_SAVED_MAX];
static lv_obj_t *s_lbl_saved_none;

static wifi_mgr_ap_t s_ap[WIFI_MGR_SCAN_MAX];
static size_t s_n_ap;
static wifi_mgr_saved_t s_saved[WIFI_MGR_SAVED_MAX];
static size_t s_n_saved;
static uint32_t s_seen_scan_gen = UINT32_MAX, s_seen_saved_gen = UINT32_MAX;
static char s_seen_conn[34];
static wifi_mgr_state_t s_seen_state = (wifi_mgr_state_t)-1;
static uint32_t s_switch_touched_ms;
static uint32_t s_last_scan_ms;
static int s_forget_armed = -1;
static uint32_t s_forget_armed_ms;
static char s_join_ssid[33];
static bool s_join_hidden;

static void refresh(void);

static const char *signal_word(int rssi)
{
    if (rssi >= -55) {
        return "Excellent";
    }
    if (rssi >= -65) {
        return "Good";
    }
    if (rssi >= -75) {
        return "Fair";
    }
    return "Weak";
}

static int signal_bars(int rssi)
{
    return rssi >= -55 ? 4 : rssi >= -65 ? 3 : rssi >= -75 ? 2 : 1;
}

/* ---- building blocks ---- */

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
    lv_obj_set_style_pad_row(c, 12, 0);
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

/* four bars, the left ones lit for the signal */
static void bars_create(lv_obj_t *parent, lv_obj_t *out[4])
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, 40, 30);
    lv_obj_align(box, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE);
    for (int i = 0; i < 4; i++) {
        lv_obj_t *b = lv_obj_create(box);
        lv_obj_remove_style_all(b);
        lv_obj_set_size(b, 7, 9 + i * 7);
        lv_obj_set_style_radius(b, 2, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, i * 10, 0);
        lv_obj_remove_flag(b, LV_OBJ_FLAG_CLICKABLE);
        out[i] = b;
    }
}

static void bars_set(lv_obj_t *b[4], int rssi)
{
    int n = signal_bars(rssi);
    for (int i = 0; i < 4; i++) {
        lv_obj_set_style_bg_color(b[i], i < n ? COL_TEXT : COL_BTN_DARK, 0);
    }
}

/* a small padlock: a rounded body and a ring for the shackle */
static lv_obj_t *lock_create(lv_obj_t *parent)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, 22, 28);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *ring = lv_obj_create(box);
    lv_obj_remove_style_all(ring);
    lv_obj_set_size(ring, 14, 18);
    lv_obj_set_style_radius(ring, 7, 0);
    lv_obj_set_style_border_width(ring, 3, 0);
    lv_obj_set_style_border_color(ring, COL_MUTED, 0);
    lv_obj_align(ring, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_t *body = lv_obj_create(box);
    lv_obj_remove_style_all(body);
    lv_obj_set_size(body, 22, 15);
    lv_obj_set_style_radius(body, 3, 0);
    lv_obj_set_style_bg_color(body, COL_MUTED, 0);
    lv_obj_set_style_bg_opa(body, LV_OPA_COVER, 0);
    lv_obj_align(body, LV_ALIGN_BOTTOM_MID, 0, 0);
    return box;
}

static lv_obj_t *row_create(lv_obj_t *parent)
{
    lv_obj_t *r = lv_button_create(parent);
    lv_obj_set_size(r, 632, 80);
    lv_obj_set_style_bg_color(r, COL_ROW, 0);
    lv_obj_set_style_radius(r, 14, 0);
    lv_obj_set_style_shadow_width(r, 0, 0);
    lv_obj_set_style_pad_hor(r, 18, 0);
    lv_obj_set_style_border_color(r, COL_OK, 0);
    lv_obj_set_style_border_width(r, 0, 0);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
    return r;
}

/* ---- actions ---- */

static void on_back(lv_event_t *e)
{
    (void)e;
    ui_network_close();
}

static void on_switch(lv_event_t *e)
{
    (void)e;
    bool on = lv_obj_has_state(s_switch, LV_STATE_CHECKED);
    s_switch_touched_ms = lv_tick_get();
    wifi_manager_set_enabled(on);
    if (on) {
        s_last_scan_ms = lv_tick_get() - (SCAN_EVERY_S - 3) * 1000u;    /* a scan soon after it starts */
    }
    refresh();
}

static void on_scan(lv_event_t *e)
{
    (void)e;
    s_last_scan_ms = lv_tick_get();
    wifi_manager_scan();
    lv_label_set_text(s_lbl_scan, "Scanning...");
}

static void on_password(const char *text, void *user)
{
    (void)user;
    wifi_manager_connect(s_join_ssid, text, s_join_hidden);
    refresh();
}

static void ask_password(const char *ssid, bool hidden)
{
    snprintf(s_join_ssid, sizeof s_join_ssid, "%s", ssid);
    s_join_hidden = hidden;
    char title[64];
    snprintf(title, sizeof title, "Password for %s", ssid);
    ui_kbd_open(title,
                hidden ? "Leave it empty for an open network." : "Kept on this PigAlarm only, never shown again.",
                "", true, 64, on_password, NULL);
}

static void on_near_row(lv_event_t *e)
{
    size_t i = (size_t)(uintptr_t)lv_event_get_user_data(e);
    if (i >= s_n_ap) {
        return;
    }
    const wifi_mgr_ap_t *ap = &s_ap[i];
    wifi_mgr_status_t st;
    wifi_manager_get_status(&st);
    if (st.state == WIFI_MGR_CONNECTED && strcmp(st.ssid, ap->ssid) == 0) {
        return;
    }
    if (ap->saved) {
        wifi_manager_connect(ap->ssid, NULL, false);
    } else if (!ap->secure) {
        wifi_manager_connect(ap->ssid, "", false);
    } else {
        ask_password(ap->ssid, false);
        return;
    }
    refresh();
}

static void on_other_ssid(const char *text, void *user)
{
    (void)user;
    if (text[0] == '\0') {
        return;
    }
    ask_password(text, true);
}

static void on_other(lv_event_t *e)
{
    (void)e;
    ui_kbd_open("Join another network", "The network's name (SSID), as written: capitals count.", "", false, 32,
                on_other_ssid, NULL);
}

static void on_saved_row(lv_event_t *e)
{
    size_t i = (size_t)(uintptr_t)lv_event_get_user_data(e);
    if (i < s_n_saved) {
        wifi_manager_connect(s_saved[i].ssid, NULL, s_saved[i].hidden);
        refresh();
    }
}

static void on_forget(lv_event_t *e)
{
    int i = (int)(uintptr_t)lv_event_get_user_data(e);
    if (i < 0 || (size_t)i >= s_n_saved) {
        return;
    }
    if (s_forget_armed == i && lv_tick_elaps(s_forget_armed_ms) < FORGET_ARM_MS) {
        wifi_manager_forget(s_saved[i].ssid);
        s_forget_armed = -1;
        lv_label_set_text(s_saved_forget_lbl[i], "...");
        return;
    }
    if (s_forget_armed >= 0 && (size_t)s_forget_armed < WIFI_MGR_SAVED_MAX) {
        lv_label_set_text(s_saved_forget_lbl[s_forget_armed], "FORGET");
    }
    s_forget_armed = i;
    s_forget_armed_ms = lv_tick_get();
    lv_label_set_text(s_saved_forget_lbl[i], "SURE?");
}

/* ---- refresh ---- */

static void details_row(int i, const char *key, const char *val)
{
    lv_label_set_text(s_lbl_key[i], key);
    lv_label_set_text(s_lbl_val[i], val);
}

static void refresh_lists(const wifi_mgr_status_t *st)
{
    s_n_ap = wifi_manager_get_scan(s_ap, WIFI_MGR_SCAN_MAX);
    s_n_saved = wifi_manager_get_saved(s_saved, WIFI_MGR_SAVED_MAX);
    bool connected = st->state == WIFI_MGR_CONNECTED;

    size_t shown = s_n_ap < NEAR_ROWS ? s_n_ap : NEAR_ROWS;
    for (size_t i = 0; i < NEAR_ROWS; i++) {
        if (i >= shown) {
            lv_obj_add_flag(s_near_row[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const wifi_mgr_ap_t *ap = &s_ap[i];
        bool here = connected && strcmp(st->ssid, ap->ssid) == 0;
        bool joining = st->state == WIFI_MGR_CONNECTING && strcmp(st->ssid, ap->ssid) == 0;
        lv_obj_remove_flag(s_near_row[i], LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(s_near_ssid[i], ap->ssid);
        bars_set(s_near_bars[i], ap->rssi);
        if (ap->secure) {
            lv_obj_remove_flag(s_near_lock[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_near_lock[i], LV_OBJ_FLAG_HIDDEN);
        }
        lv_label_set_text(s_near_tag[i], here ? "Connected" : joining ? "Joining..." : ap->saved ? "Saved" : "");
        lv_obj_set_style_text_color(s_near_tag[i], here ? COL_OK : COL_ACCENT, 0);
        lv_obj_set_style_border_width(s_near_row[i], here ? 3 : 0, 0);
    }
    if (!st->enabled) {
        lv_label_set_text(s_lbl_scan, "Wi-Fi is off");
    } else if (st->scanning) {
        lv_label_set_text(s_lbl_scan, "Scanning...");
    } else if (s_n_ap == 0) {
        lv_label_set_text(s_lbl_scan, "None found yet");
    } else {
        lv_label_set_text_fmt(s_lbl_scan, "%u found", (unsigned)s_n_ap);
    }

    for (size_t i = 0; i < WIFI_MGR_SAVED_MAX; i++) {
        if (i >= s_n_saved) {
            lv_obj_add_flag(s_saved_row[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        bool here = connected && strcmp(st->ssid, s_saved[i].ssid) == 0;
        lv_obj_remove_flag(s_saved_row[i], LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(s_saved_ssid[i], s_saved[i].ssid);
        lv_label_set_text(s_saved_tag[i], here ? "Connected" : s_saved[i].hidden ? "Hidden" :
                                          i == 0 ? "Most recent" : "");
        lv_obj_set_style_text_color(s_saved_tag[i], here ? COL_OK : COL_MUTED, 0);
        if (s_forget_armed != (int)i) {
            lv_label_set_text(s_saved_forget_lbl[i], "FORGET");
        }
    }
    if (s_n_saved == 0) {
        lv_obj_remove_flag(s_lbl_saved_none, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_lbl_saved_none, LV_OBJ_FLAG_HIDDEN);
    }
}

static void refresh(void)
{
    if (!ui_network_shown()) {
        return;
    }
    wifi_mgr_status_t st;
    wifi_manager_get_status(&st);

    if (lv_tick_elaps(s_switch_touched_ms) > 2000) {
        if (st.enabled) {
            lv_obj_add_state(s_switch, LV_STATE_CHECKED);
        } else {
            lv_obj_remove_state(s_switch, LV_STATE_CHECKED);
        }
    }
    if (s_forget_armed >= 0 && lv_tick_elaps(s_forget_armed_ms) >= FORGET_ARM_MS) {
        if ((size_t)s_forget_armed < WIFI_MGR_SAVED_MAX) {
            lv_label_set_text(s_saved_forget_lbl[s_forget_armed], "FORGET");
        }
        s_forget_armed = -1;
    }

    char line[96], line2[96];
    line2[0] = '\0';
    lv_color_t col = COL_ACCENT;
    switch (st.state) {
    case WIFI_MGR_OFF:
        snprintf(line, sizeof line, "Off");
        snprintf(line2, sizeof line2, "Turn on to join a network. Alerts still go out by radio.");
        col = COL_MUTED;
        break;
    case WIFI_MGR_CONNECTED:
        snprintf(line, sizeof line, "Connected to %s", st.ssid);
        snprintf(line2, sizeof line2, "%s signal  -  %s", signal_word(st.rssi), st.ip[0] ? st.ip : "getting address");
        col = COL_OK;
        break;
    case WIFI_MGR_CONNECTING:
        snprintf(line, sizeof line, "Joining %s...", st.ssid);
        col = COL_WARN;
        break;
    default:
        snprintf(line, sizeof line, "Not connected");
        snprintf(line2, sizeof line2, "%s", st.message);
        col = COL_ALARM;
        break;
    }
    if (st.state == WIFI_MGR_CONNECTING && st.message[0] && strncmp(st.message, "Joining", 7) != 0) {
        snprintf(line2, sizeof line2, "%s", st.message);
    }
    lv_label_set_text(s_lbl_status, line);
    lv_obj_set_style_text_color(s_lbl_status, col, 0);
    lv_label_set_text(s_lbl_status2, line2);

    if (st.state == WIFI_MGR_CONNECTED) {
        char b[48];
        lv_obj_remove_flag(s_card_details, LV_OBJ_FLAG_HIDDEN);
        details_row(0, "Network", st.ssid);
        snprintf(b, sizeof b, "%s (%d dBm)", signal_word(st.rssi), st.rssi);
        details_row(1, "Signal", b);
        details_row(2, "IP address", st.ip);
        details_row(3, "Subnet mask", st.netmask);
        details_row(4, "Router", st.gateway);
        details_row(5, "DNS", st.dns);
        snprintf(b, sizeof b, "%u (2.4 GHz)", (unsigned)st.channel);
        details_row(6, "Channel", st.channel ? b : "-");
        details_row(7, "Security", st.security[0] ? st.security : "-");
        details_row(8, "MAC address", st.mac);
        details_row(9, "Device name", st.hostname);
        uint32_t s = st.connected_s;
        if (s < 3600) {
            snprintf(b, sizeof b, "%lu min", (unsigned long)(s / 60));
        } else if (s < 86400) {
            snprintf(b, sizeof b, "%lu h %lu min", (unsigned long)(s / 3600), (unsigned long)(s % 3600 / 60));
        } else {
            snprintf(b, sizeof b, "%lu d %lu h", (unsigned long)(s / 86400), (unsigned long)(s % 86400 / 3600));
        }
        details_row(10, "Connected for", b);
    } else {
        lv_obj_add_flag(s_card_details, LV_OBJ_FLAG_HIDDEN);
    }

    if (st.enabled) {
        lv_obj_remove_flag(s_card_near, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_btn_other, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_card_near, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_btn_other, LV_OBJ_FLAG_HIDDEN);
    }

    if (st.scan_gen != s_seen_scan_gen || st.saved_gen != s_seen_saved_gen || st.state != s_seen_state ||
        strcmp(st.ssid, s_seen_conn) != 0 || st.scanning) {
        s_seen_scan_gen = st.scan_gen;
        s_seen_saved_gen = st.saved_gen;
        s_seen_state = st.state;
        snprintf(s_seen_conn, sizeof s_seen_conn, "%s", st.ssid);
        refresh_lists(&st);
    }

    if (st.enabled && !st.scanning && lv_tick_elaps(s_last_scan_ms) > SCAN_EVERY_S * 1000u) {
        s_last_scan_ms = lv_tick_get();
        wifi_manager_scan();
    }
}

static void on_timer(lv_timer_t *t)
{
    (void)t;
    refresh();
}

/* ---- the page ---- */

void ui_network_create(lv_obj_t *scr)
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

    lv_obj_t *title = label(s_page, &lv_font_montserrat_28, COL_TEXT, LV_SYMBOL_WIFI "  WI-FI");
    lv_obj_add_flag(title, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_set_pos(title, 24, 36);
    lv_obj_t *back = button(s_page, "BACK", COL_BTN, 180, 72);
    lv_obj_add_flag(back, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_align(back, LV_ALIGN_TOP_RIGHT, -24, 20);
    lv_obj_add_event_cb(back, on_back, LV_EVENT_CLICKED, NULL);
    lv_obj_t *spacer = lv_obj_create(s_page);           /* (the header's room) */
    lv_obj_remove_style_all(spacer);
    lv_obj_set_size(spacer, 10, 80);

    /* the switch and the status */
    lv_obj_t *cs = card(s_page, NULL);
    lv_obj_t *top = lv_obj_create(cs);
    lv_obj_remove_style_all(top);
    lv_obj_set_size(top, 632, 64);
    lv_obj_t *lw = label(top, &lv_font_montserrat_28, COL_TEXT, "Wi-Fi");
    lv_obj_align(lw, LV_ALIGN_LEFT_MID, 0, 0);
    s_switch = lv_switch_create(top);
    lv_obj_set_size(s_switch, 120, 60);
    lv_obj_align(s_switch, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_style_bg_color(s_switch, COL_BTN_DARK, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_switch, COL_OK, LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_add_event_cb(s_switch, on_switch, LV_EVENT_VALUE_CHANGED, NULL);
    s_lbl_status = label(cs, &lv_font_montserrat_24, COL_ACCENT, "");
    lv_obj_set_width(s_lbl_status, 632);
    lv_label_set_long_mode(s_lbl_status, LV_LABEL_LONG_MODE_DOTS);
    s_lbl_status2 = label(cs, &lv_font_montserrat_18, COL_MUTED, "");
    lv_obj_set_width(s_lbl_status2, 632);

    /* nearby */
    s_card_near = card(s_page, NULL);
    lv_obj_t *nh = lv_obj_create(s_card_near);
    lv_obj_remove_style_all(nh);
    lv_obj_set_size(nh, 632, 60);
    lv_obj_t *nt = label(nh, &lv_font_montserrat_20, COL_MUTED, "NETWORKS NEARBY");
    lv_obj_align(nt, LV_ALIGN_TOP_LEFT, 0, 0);
    s_lbl_scan = label(nh, &lv_font_montserrat_18, COL_ACCENT, "");
    lv_obj_align(s_lbl_scan, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_t *scan = button(nh, "SCAN", COL_BTN_DARK, 150, 60);
    lv_obj_align(scan, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(scan, on_scan, LV_EVENT_CLICKED, NULL);
    for (size_t i = 0; i < NEAR_ROWS; i++) {
        lv_obj_t *r = row_create(s_card_near);
        s_near_row[i] = r;
        bars_create(r, s_near_bars[i]);
        s_near_ssid[i] = label(r, &lv_font_montserrat_24, COL_TEXT, "");
        lv_obj_set_width(s_near_ssid[i], 340);
        lv_label_set_long_mode(s_near_ssid[i], LV_LABEL_LONG_MODE_DOTS);
        lv_obj_align(s_near_ssid[i], LV_ALIGN_LEFT_MID, 58, 0);
        s_near_tag[i] = label(r, &lv_font_montserrat_18, COL_ACCENT, "");
        lv_obj_align(s_near_tag[i], LV_ALIGN_RIGHT_MID, -40, 0);
        s_near_lock[i] = lock_create(r);
        lv_obj_align(s_near_lock[i], LV_ALIGN_RIGHT_MID, 0, 0);
        lv_obj_add_event_cb(r, on_near_row, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        lv_obj_add_flag(r, LV_OBJ_FLAG_HIDDEN);
    }

    s_btn_other = button(s_page, "JOIN ANOTHER NETWORK...", COL_BTN_DARK, 672, 80);
    lv_obj_add_event_cb(s_btn_other, on_other, LV_EVENT_CLICKED, NULL);

    /* saved */
    s_card_saved = card(s_page, "SAVED NETWORKS");
    label(s_card_saved, &lv_font_montserrat_18, COL_MUTED,
          "Joined by themselves, most recent first. Tap one to join it now.");
    s_lbl_saved_none = label(s_card_saved, &lv_font_montserrat_22, COL_TEXT, "None yet.");
    for (size_t i = 0; i < WIFI_MGR_SAVED_MAX; i++) {
        lv_obj_t *r = row_create(s_card_saved);
        s_saved_row[i] = r;
        s_saved_ssid[i] = label(r, &lv_font_montserrat_24, COL_TEXT, "");
        lv_obj_set_width(s_saved_ssid[i], 290);
        lv_label_set_long_mode(s_saved_ssid[i], LV_LABEL_LONG_MODE_DOTS);
        lv_obj_align(s_saved_ssid[i], LV_ALIGN_LEFT_MID, 0, 0);
        s_saved_tag[i] = label(r, &lv_font_montserrat_18, COL_MUTED, "");
        lv_obj_align(s_saved_tag[i], LV_ALIGN_LEFT_MID, 310, 0);
        lv_obj_t *f = lv_button_create(r);
        lv_obj_set_size(f, 150, 60);
        lv_obj_set_style_bg_color(f, lv_color_hex(0x7F1D1D), 0);
        lv_obj_set_style_radius(f, 12, 0);
        lv_obj_set_style_shadow_width(f, 0, 0);
        lv_obj_align(f, LV_ALIGN_RIGHT_MID, 0, 0);
        s_saved_forget_lbl[i] = label(f, &lv_font_montserrat_20, COL_TEXT, "FORGET");
        lv_obj_center(s_saved_forget_lbl[i]);
        lv_obj_add_event_cb(f, on_forget, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        s_saved_forget[i] = f;
        lv_obj_add_event_cb(r, on_saved_row, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        lv_obj_add_flag(r, LV_OBJ_FLAG_HIDDEN);
    }

    /* details */
    s_card_details = card(s_page, "CONNECTION");
    for (int i = 0; i < 11; i++) {
        lv_obj_t *r = lv_obj_create(s_card_details);
        lv_obj_remove_style_all(r);
        lv_obj_set_size(r, 632, 28);
        s_lbl_key[i] = label(r, &lv_font_montserrat_20, COL_MUTED, "");
        lv_obj_align(s_lbl_key[i], LV_ALIGN_LEFT_MID, 0, 0);
        s_lbl_val[i] = label(r, &lv_font_montserrat_20, COL_TEXT, "");
        lv_obj_align(s_lbl_val[i], LV_ALIGN_LEFT_MID, 220, 0);
    }
    lv_obj_add_flag(s_card_details, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *note = label(s_page, &lv_font_montserrat_18, COL_MUTED,
                           "Wi-Fi carries the phone alerts and sets the clock;\n"
                           "the radio alarm works without it. Passwords stay on this PigAlarm.");
    lv_obj_set_width(note, 672);
    lv_obj_set_style_text_align(note, LV_TEXT_ALIGN_CENTER, 0);

    lv_timer_create(on_timer, 1000, NULL);
}

static void on_nav(lv_event_t *e)
{
    (void)e;
    ui_network_open();
}

lv_obj_t *ui_network_add_button(lv_obj_t *row)
{
    return ui_main_nav_button(row, LV_SYMBOL_WIFI, "Wi-Fi", on_nav);
}

void ui_network_open(void)
{
    if (s_page == NULL) {
        return;
    }
    s_seen_scan_gen = UINT32_MAX;
    s_forget_armed = -1;
    lv_obj_scroll_to_y(s_page, 0, LV_ANIM_OFF);
    lv_obj_remove_flag(s_page, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_page);
    s_last_scan_ms = lv_tick_get() - SCAN_EVERY_S * 1000u - 1;     /* scan at once */
    refresh();
}

void ui_network_close(void)
{
    ui_kbd_close();
    if (s_page) {
        lv_obj_add_flag(s_page, LV_OBJ_FLAG_HIDDEN);
    }
}

bool ui_network_shown(void)
{
    return s_page && !lv_obj_has_flag(s_page, LV_OBJ_FLAG_HIDDEN);
}
