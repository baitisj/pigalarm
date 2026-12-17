#include "ble_bms.h"
#include "app_config.h"
#include "bms_eco.h"

#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "sdkconfig.h"

static const char *TAG = "ble_bms";

static SemaphoreHandle_t s_lock = NULL;
static ble_bms_status_t s_status = {
    .age_s = UINT32_MAX,
};
static int64_t s_last_ok_us = 0;
static ble_bms_cb_t s_cb = NULL;
static uint16_t s_trend[BLE_BMS_TREND_MAX];
static size_t s_trend_head, s_trend_n;     /* (the next slot to write; how many are kept) */

/* the battery finder: wanted by the screen (any task), applied in the host task */
static volatile bool s_disc_want, s_disc_all;
static bms_disc_table_t s_disc;            /* (under s_lock) */

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

size_t ble_bms_get_trend(uint16_t *cv, size_t max)
{
    if (!cv || !s_lock) {
        return 0;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t n = s_trend_n < max ? s_trend_n : max;
    size_t first = (s_trend_head + BLE_BMS_TREND_MAX - n) % BLE_BMS_TREND_MAX;
    for (size_t i = 0; i < n; i++) {
        cv[i] = s_trend[(first + i) % BLE_BMS_TREND_MAX];
    }
    xSemaphoreGive(s_lock);
    return n;
}

void ble_bms_set_cb(ble_bms_cb_t cb)
{
    s_cb = cb;
}

void ble_bms_get_status(ble_bms_status_t *out)
{
    if (!out) {
        return;
    }
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    *out = s_status;
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
    if (s_last_ok_us > 0) {
        int64_t age = (esp_timer_get_time() - s_last_ok_us) / 1000000LL;
        out->age_s = age > (int64_t)UINT32_MAX - 1 ? UINT32_MAX - 1 : (uint32_t)age;
#if CONFIG_PIGALARM_BLE_ENABLE && CONFIG_BT_NIMBLE_ENABLED && CONFIG_PIGALARM_BMS_ENABLE
        out->valid = out->age_s <= 3u * (uint32_t)CONFIG_PIGALARM_BMS_POLL_SEC + 60u;
#endif
    }
}

bool ble_bms_discovering(void)
{
    return s_disc_want;
}

#if CONFIG_PIGALARM_BLE_ENABLE && CONFIG_BT_NIMBLE_ENABLED

#include "ble_nus_client.h"
#include "host/ble_hs.h"
#include "host/ble_uuid.h"
#include "nimble/nimble_port.h"
#include "mbedtls/sha256.h"

#if CONFIG_PIGALARM_BMS_ENABLE

#define SESSION_MS 45000            /* a poll's whole time: scan (when needed), connect, read */
#define PROBE_MS 20000              /* a finder's read: connect, read the charge, hang up */
#define RETRY_FAST_S 30u            /* a failed poll: the next one this soon ... */
#define RETRY_FAST_FAILS 3u         /* ... for the first failures in a row */
#define CONNECT_STUCK_US 15000000LL /* a connect asked for 10 s: past 15 s, cancel it and go on */
#define FORGET_AFTER_FAILS 3        /* then look for the battery's address again */

enum { PROTO_JBD, PROTO_ECO };

static const struct {
    uint16_t svc, rx, tx;           /* (notify, write) */
    int proto;
} BMS_UUIDS[] = {                   /* the first one a battery has wins */
    {0xFF00, 0xFF01, 0xFF02, PROTO_JBD},    /* JBD, most batteries (BATT_29C3) */
    {0xFF06, 0xFF07, 0xFF08, PROTO_JBD},    /* the same frames on Eleksol's module */
    {0x0001, 0x0003, 0x0002, PROTO_ECO},    /* Eco-Worthy's BMC board (the repeater's, ECO46B0) */
};
#define N_VARIANTS ((int)(sizeof BMS_UUIDS / sizeof BMS_UUIDS[0]))

static struct ble_npl_callout s_poll_co, s_guard_co, s_probe_co, s_apply_co;
static bool s_inited, s_enabled, s_due, s_connecting, s_have_addr, s_cfg_addr_ok, s_disc_on;
static ble_addr_t s_addr, s_cfg_addr;

/* what the link to a battery is for: the watched battery's poll, or the finder's read of one */
enum { SESS_NONE, SESS_POLL, SESS_PROBE };
static int s_sess = SESS_NONE;
static ble_addr_t s_probe_addr;
static int64_t s_connect_us;        /* when the pending connect began */

/* a battery picked on the screen, waiting for the host task (under s_lock) */
static bool s_use_pending;
static ble_addr_t s_use_addr;
static char s_use_label[20];
static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static int s_variant;
static uint16_t s_svc_start[N_VARIANTS], s_svc_ends[N_VARIANTS];
static uint16_t s_svc_end, s_rx_val, s_tx_val, s_cccd;
static bool s_tx_no_rsp, s_got;
static bms_jbd_framer_t s_framer;
static bms_eco_framer_t s_eco_framer;
static bms_jbd_basic_t s_reading;  /* an Eco-Worthy read in progress (battery, then status) */

/* the poll is over, good or not: hang up, tell the alarm, arm the next one */
static void finish(bool ok, const char *why)
{
    if (!s_due) {
        return;
    }
    s_due = false;
    ble_npl_callout_stop(&s_guard_co);
    bool own_link = s_sess == SESS_POLL;
    if (own_link) {
        s_sess = SESS_NONE;
    }
    if (!ok) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status.fails++;
        snprintf(s_status.last_error, sizeof s_status.last_error, "%s", why);
        if (s_status.fails >= FORGET_AFTER_FAILS && !s_cfg_addr_ok) {
            s_have_addr = false;
        }
        xSemaphoreGive(s_lock);
        ESP_LOGW(TAG, "Battery poll failed: %s", why);
    }
    if (own_link && s_conn != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
    }
    /* after a failure, try again in 30 s the first few times (a battery just picked, or one
     * that missed a poll), then at the usual pace */
    uint32_t next_s = CONFIG_PIGALARM_BMS_POLL_SEC;
    if (!ok && s_status.fails <= RETRY_FAST_FAILS && next_s > RETRY_FAST_S) {
        next_s = RETRY_FAST_S;
    }
    ble_npl_callout_reset(&s_poll_co, ble_npl_time_ms_to_ticks32(next_s * 1000u));
    if (s_cb) {
        ble_bms_status_t st;
        ble_bms_get_status(&st);
        s_cb(&st);
    }
    ble_central_resume();
}

/* the finder's read of a battery is over: note it in the list, hang up */
static void probe_done(bool ok, const char *why)
{
    if (s_sess != SESS_PROBE) {
        return;
    }
    s_sess = SESS_NONE;
    ble_npl_callout_stop(&s_probe_co);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int i = bms_disc_find(&s_disc, s_probe_addr.val);
    if (i >= 0) {
        bms_disc_entry_t *e = &s_disc.e[i];
        e->read = ok ? BMS_DISC_READ_OK : BMS_DISC_READ_FAILED;
        e->read_ms = now_ms();
        snprintf(e->err, sizeof e->err, "%s", ok ? "" : why);
    }
    xSemaphoreGive(s_lock);
    if (!ok) {
        ESP_LOGI(TAG, "Finder: read failed: %s", why);
    }
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
    }
    ble_central_resume();
}

/* whatever the link is for is over */
static void end_session(bool ok, const char *why)
{
    if (s_sess == SESS_PROBE) {
        probe_done(ok, why);
    } else if (s_sess == SESS_POLL) {
        finish(ok, why);
    }
}

/*
 * A connect that never reported back (bench 12-17: a "link dropped" came while a connect was
 * pending, and its CONNECT event never did): s_connecting stayed set and every later poll
 * waited out its 45 s with no try. Past 15 s, cancel it if NimBLE still has it, and go on.
 */
static void connect_check(void)
{
    if (!s_connecting || esp_timer_get_time() - s_connect_us < CONNECT_STUCK_US) {
        return;
    }
    bool active = ble_gap_conn_active();
    ESP_LOGW(TAG, "A battery connect got no answer in 15 s (%s); going on",
             active ? "cancelling it" : "NimBLE had already dropped it");
    if (active) {
        ble_gap_conn_cancel();              /* (its CONNECT event, an error, then changes nothing) */
    }
    s_connecting = false;
}

static void probe_guard_cb(struct ble_npl_event *ev)
{
    (void)ev;
    connect_check();
    if (s_sess != SESS_PROBE) {
        return;
    }
    if (s_connecting) {
        ble_gap_conn_cancel();
        s_connecting = false;
    }
    probe_done(false, s_got ? "no answer" : "no answer in 20 s");
}

static void poll_cb(struct ble_npl_event *ev)
{
    (void)ev;
    connect_check();
    s_due = true;
    ble_npl_callout_reset(&s_guard_co, ble_npl_time_ms_to_ticks32(SESSION_MS));
    ESP_LOGI(TAG, "Battery poll: %s", s_have_addr ? "connecting" : "scanning for it");
    if (!s_have_addr && ble_gap_disc_active()) {
        ble_gap_disc_cancel();              /* a fresh scan: its duplicate filter may hide the battery */
    }
    ble_central_resume();
}

static void guard_cb(struct ble_npl_event *ev)
{
    (void)ev;
    connect_check();
    if (s_connecting && s_sess == SESS_POLL) {
        ble_gap_conn_cancel();              /* (its CONNECT event then comes with an error) */
        s_connecting = false;
    }
    if (s_got && s_sess == SESS_POLL) {
        finish(true, "");                   /* (the charge came; only the status or cells did not) */
        return;
    }
    finish(false, s_have_addr ? "no answer in 45 s" : "not found in 45 s");
}

static bool parse_addr(const char *s, ble_addr_t *out)
{
    unsigned b[6];
    if (!s || sscanf(s, "%2x:%2x:%2x:%2x:%2x:%2x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != 6) {
        return false;
    }
    out->type = BLE_ADDR_PUBLIC;
    for (int i = 0; i < 6; i++) {
        out->val[i] = (uint8_t)b[5 - i];     /* NimBLE keeps addresses little-endian */
    }
    return true;
}

static void apply_cb(struct ble_npl_event *ev);

void ble_bms_start(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    if (!s_inited) {
        ble_npl_callout_init(&s_poll_co, nimble_port_get_dflt_eventq(), poll_cb, NULL);
        ble_npl_callout_init(&s_guard_co, nimble_port_get_dflt_eventq(), guard_cb, NULL);
        ble_npl_callout_init(&s_probe_co, nimble_port_get_dflt_eventq(), probe_guard_cb, NULL);
        ble_npl_callout_init(&s_apply_co, nimble_port_get_dflt_eventq(), apply_cb, NULL);
        s_inited = true;
    }
    pigalarm_settings_t cfg;
    app_config_get(&cfg);
    const char *label = CONFIG_PIGALARM_BMS_LABEL;
    if (cfg.bms_picked) {                   /* picked on the FIND BATTERIES screen */
        s_cfg_addr.type = cfg.bms_addr_type;
        memcpy(s_cfg_addr.val, cfg.bms_addr, 6);
        s_cfg_addr_ok = true;
        label = cfg.bms_label;
    } else {
        s_cfg_addr_ok = parse_addr(CONFIG_PIGALARM_BMS_ADDR, &s_cfg_addr);
    }
    s_enabled = s_cfg_addr_ok || CONFIG_PIGALARM_BMS_NAME[0] != '\0' ||
                strlen(CONFIG_PIGALARM_BMS_ADDR_SHA256) == 64;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.enabled = s_enabled;
    snprintf(s_status.label, sizeof s_status.label, "%s", label);
    xSemaphoreGive(s_lock);
    ble_npl_callout_reset(&s_apply_co, 0);  /* (a finder or a pick from before the sync) */
    if (!s_enabled) {
        ESP_LOGI(TAG, "No battery configured (CONFIG_PIGALARM_BMS_NAME / _ADDR, or pick one on the screen)");
        return;
    }
    if (s_cfg_addr_ok) {
        s_addr = s_cfg_addr;
        s_have_addr = true;
    }
    ESP_LOGI(TAG, "Battery '%s'%s: first poll in 20 s, then every %d s",
             cfg.bms_picked ? label : CONFIG_PIGALARM_BMS_NAME,
             cfg.bms_picked ? " (picked on the screen)" : s_cfg_addr_ok ? " (address set)" : "",
             CONFIG_PIGALARM_BMS_POLL_SEC);
    ble_npl_callout_reset(&s_poll_co, ble_npl_time_ms_to_ticks32(20000));
}

/* ---- the battery finder ---- */

void ble_bms_discover(bool on, bool all_devices)
{
    s_disc_all = all_devices;
    s_disc_want = on;
    if (s_inited) {
        ble_npl_callout_reset(&s_apply_co, 0);
    }
}

void ble_bms_use(const uint8_t addr[6], uint8_t addr_type, const char *label)
{
    app_config_set_bms(addr, addr_type, label);
    if (!s_lock) {
        return;                             /* (ble_bms_start reads it from the settings) */
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_use_pending = true;
    s_use_addr.type = addr_type;
    memcpy(s_use_addr.val, addr, 6);
    snprintf(s_use_label, sizeof s_use_label, "%s", label ? label : "");
    xSemaphoreGive(s_lock);
    if (s_inited) {
        ble_npl_callout_reset(&s_apply_co, 0);
    }
}

size_t ble_bms_discover_get(bms_disc_entry_t *out, size_t max, uint32_t *now, int *watched)
{
    *now = now_ms();
    *watched = -1;
    if (!s_lock) {
        return 0;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t n = s_disc.n < max ? s_disc.n : max;
    memcpy(out, s_disc.e, n * sizeof out[0]);
    const ble_addr_t *w = s_have_addr ? &s_addr : s_cfg_addr_ok ? &s_cfg_addr : NULL;
    if (w) {
        int i = bms_disc_find(&s_disc, w->val);
        *watched = i >= 0 && (size_t)i < n ? i : -1;
    }
    xSemaphoreGive(s_lock);
    return n;
}

bool ble_bms_use_label(const char *label)
{
    if (!s_lock || !label) {
        return false;
    }
    bool found = false;
    ble_addr_t a;
    char l[20];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < s_disc.n && !found; i++) {
        bms_disc_label(s_disc.e[i].addr, l, sizeof l);
        if (strcmp(l, label) == 0 && s_disc.e[i].guess != BMS_DISC_NONE) {
            a.type = s_disc.e[i].addr_type;
            memcpy(a.val, s_disc.e[i].addr, 6);
            found = true;
        }
    }
    xSemaphoreGive(s_lock);
    if (found) {
        ble_bms_use(a.val, a.type, label);
    }
    return found;
}

void ble_bms_describe(char *buf, size_t n)
{
    pigalarm_settings_t cfg;
    app_config_get(&cfg);
    char w[20] = "";
    if (s_have_addr || s_cfg_addr_ok) {
        bms_disc_label(s_have_addr ? s_addr.val : s_cfg_addr.val, w, sizeof w);
    }
    snprintf(buf, n, "watching %s (%s), link %s%s, poll %s, finder %s",
             w[0] ? w : "(not found yet)", cfg.bms_picked ? "picked on the screen" : "the build's",
             s_sess == SESS_POLL ? "poll" : s_sess == SESS_PROBE ? "finder read" : "idle",
             s_connecting ? " (connecting)" : s_conn != BLE_HS_CONN_HANDLE_NONE ? " (up)" : "",
             s_due ? "due" : "waiting", s_disc_on ? "on" : "off");
}

/* host task: the finder turned on or off, a battery picked */
static void apply_cb(struct ble_npl_event *ev)
{
    (void)ev;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool use = s_use_pending;
    s_use_pending = false;
    ble_addr_t addr = s_use_addr;
    char label[sizeof s_use_label];
    memcpy(label, s_use_label, sizeof label);
    xSemaphoreGive(s_lock);

    if (use) {
        if (s_due) {
            finish(false, "switching battery");
        }
        s_cfg_addr = addr;
        s_cfg_addr_ok = true;
        s_addr = addr;
        s_have_addr = true;
        s_enabled = true;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        memset(&s_status, 0, sizeof s_status);  /* a new battery: its readings start over */
        s_status.enabled = true;
        s_status.age_s = UINT32_MAX;
        snprintf(s_status.label, sizeof s_status.label, "%s", label);
        s_trend_head = s_trend_n = 0;
        xSemaphoreGive(s_lock);
        s_last_ok_us = 0;
        ESP_LOGI(TAG, "Watching %s from now on (picked on the screen); first poll in 2 s", label);
        ble_npl_callout_reset(&s_poll_co, ble_npl_time_ms_to_ticks32(2000));
    }

    bool want = s_disc_want;
    if (want != s_disc_on) {
        s_disc_on = want;
        if (want) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            bms_disc_clear(&s_disc);
            xSemaphoreGive(s_lock);
        }
        ESP_LOGI(TAG, "Finder %s", want ? "on: scanning for batteries" : "off");
        if (ble_gap_disc_active()) {
            ble_gap_disc_cancel();          /* (the scan's duplicate filter changes) */
        }
    }
    ble_central_resume();
}

/* the address as "A5:C2:37:..." hashed, against CONFIG_PIGALARM_BMS_ADDR_SHA256 (the address
 * itself stays out of this public repository) */
static bool addr_hash_matches(const ble_addr_t *a)
{
    const char *want = CONFIG_PIGALARM_BMS_ADDR_SHA256;
    if (strlen(want) != 64) {
        return false;
    }
    char text[18], hex[65];
    uint8_t h[32];
    snprintf(text, sizeof text, "%02X:%02X:%02X:%02X:%02X:%02X",
             a->val[5], a->val[4], a->val[3], a->val[2], a->val[1], a->val[0]);
    if (mbedtls_sha256((const unsigned char *)text, 17, h, 0) != 0) {
        return false;
    }
    for (int i = 0; i < 32; i++) {
        snprintf(hex + 2 * i, 3, "%02x", h[i]);
    }
    return strcmp(hex, want) == 0;
}

/* the finder: note an advertisement that looks like a battery (or any named device) */
static void disc_note(const struct ble_gap_disc_desc *disc, const struct ble_hs_adv_fields *fields)
{
    uint16_t u16[8];
    size_t nu = 0;
    for (int i = 0; i < fields->num_uuids16 && nu < 8; i++) {
        u16[nu++] = fields->uuids16[i].value;
    }
    bms_disc_guess_t g = bms_disc_guess(fields->name, fields->name ? fields->name_len : 0, u16, nu);
    bool watched = (s_have_addr && memcmp(disc->addr.val, s_addr.val, 6) == 0) ||
                   (s_cfg_addr_ok && memcmp(disc->addr.val, s_cfg_addr.val, 6) == 0);
    bool connectable = disc->event_type == BLE_HCI_ADV_RPT_EVTYPE_ADV_IND ||
                       disc->event_type == BLE_HCI_ADV_RPT_EVTYPE_DIR_IND;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint32_t now = now_ms();
    bms_disc_expire(&s_disc, now);
    bms_disc_heard(&s_disc, disc->addr.val, disc->addr.type, fields->name, fields->name ? fields->name_len : 0,
                   disc->rssi, connectable, g, watched, s_disc_all, now);
    xSemaphoreGive(s_lock);
}

void ble_bms_on_adv(const struct ble_gap_disc_desc *disc, const struct ble_hs_adv_fields *fields)
{
    if (s_disc_on) {
        disc_note(disc, fields);
    }
    if (!s_enabled || s_have_addr) {
        return;                             /* (the address, once known, is kept until polls fail) */
    }
    bool match = false;
    if (s_cfg_addr_ok && memcmp(disc->addr.val, s_cfg_addr.val, 6) == 0) {
        match = true;
    }
    size_t n = strlen(CONFIG_PIGALARM_BMS_NAME);
    if (!match && n > 0 && fields->name && fields->name_len == n &&
        memcmp(fields->name, CONFIG_PIGALARM_BMS_NAME, n) == 0) {
        match = true;
    }
    if (!match && addr_hash_matches(&disc->addr)) {
        match = true;
    }
    if (match) {
        ESP_LOGI(TAG, "Found the battery '%s' (rssi %d)", CONFIG_PIGALARM_BMS_NAME, disc->rssi);
        s_addr = disc->addr;
        s_have_addr = true;
    }
}

bool ble_bms_wants_scan(void)
{
    if (s_disc_on && !ble_bms_busy()) {
        return true;                        /* (the finder listens whenever no battery link is up) */
    }
    return s_enabled && s_due && !s_have_addr && !s_connecting && s_conn == BLE_HS_CONN_HANDLE_NONE;
}

static bool poll_ready(void)
{
    return s_enabled && s_due && s_have_addr;
}

/* the finder's next battery to read, into s_probe_addr */
static bool probe_ready(void)
{
    if (!s_disc_on) {
        return false;
    }
    const uint8_t *skip = s_have_addr ? s_addr.val : s_cfg_addr_ok ? s_cfg_addr.val : NULL;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int i = bms_disc_next_read(&s_disc, now_ms(), skip);
    if (i >= 0) {
        s_probe_addr.type = s_disc.e[i].addr_type;
        memcpy(s_probe_addr.val, s_disc.e[i].addr, 6);
    }
    xSemaphoreGive(s_lock);
    return i >= 0;
}

bool ble_bms_busy(void)
{
    return s_connecting || s_conn != BLE_HS_CONN_HANDLE_NONE || s_sess != SESS_NONE;
}

bool ble_bms_wants_connect(void)
{
    connect_check();
    if (s_connecting || s_conn != BLE_HS_CONN_HANDLE_NONE || s_sess != SESS_NONE) {
        return false;
    }
    return poll_ready() || probe_ready();
}

static int on_write_req(uint16_t conn, const struct ble_gatt_error *error, struct ble_gatt_attr *attr, void *arg)
{
    (void)conn;
    (void)attr;
    (void)arg;
    if (error->status != 0) {
        end_session(false, "request write failed");
    }
    return 0;
}

static void write_req(const uint8_t *req, size_t len)
{
    int rc = s_tx_no_rsp ? ble_gattc_write_no_rsp_flat(s_conn, s_tx_val, req, (uint16_t)len)
                         : ble_gattc_write_flat(s_conn, s_tx_val, req, (uint16_t)len, on_write_req, NULL);
    if (rc != 0) {
        end_session(false, "request write failed");
    }
}

static void send_eco(uint8_t cmd)
{
    uint8_t req[BMS_ECO_REQ_LEN];
    bms_eco_request(cmd, req);
    write_req(req, sizeof req);
}

static void send_request(void)
{
    s_got = false;
    if (BMS_UUIDS[s_variant].proto == PROTO_ECO) {
        bms_eco_framer_reset(&s_eco_framer);
        memset(&s_reading, 0, sizeof s_reading);
        send_eco(BMS_ECO_CMD_HELLO);        /* the board's handshake first, as its app does */
        return;
    }
    uint8_t req[BMS_JBD_REQ_LEN];
    bms_jbd_request(BMS_JBD_CMD_BASIC, req);
    bms_jbd_framer_reset(&s_framer);
    write_req(req, sizeof req);
}

/* the finder's read of a battery: its charge into the list, then hang up */
static void probe_commit(const bms_jbd_basic_t *b)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int i = bms_disc_find(&s_disc, s_probe_addr.val);
    if (i >= 0) {
        s_disc.e[i].soc_pct = b->soc_pct;
        s_disc.e[i].voltage_cv = b->voltage_cv;
    }
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "Finder: a battery at %u%% %u.%02u V", b->soc_pct, b->voltage_cv / 100, b->voltage_cv % 100);
    probe_done(true, "");
}

/* a good reading: keep it for the heartbeat and the alarm (count: a new read, not only its
 * MOSFET status filled in) */
static void commit(const bms_jbd_basic_t *b, bool count)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.basic = *b;
    if (count) {
        s_status.reads++;
        s_trend[s_trend_head] = b->voltage_cv;
        s_trend_head = (s_trend_head + 1) % BLE_BMS_TREND_MAX;
        s_trend_n += s_trend_n < BLE_BMS_TREND_MAX ? 1u : 0u;
    }
    s_status.fails = 0;
    s_status.last_error[0] = '\0';
    xSemaphoreGive(s_lock);
    s_last_ok_us = esp_timer_get_time();
    s_got = true;
    ESP_LOGI(TAG, "Battery: %u%% %u.%02u V %ld mA, %lu/%lu cAh, prot 0x%04x, fets %u",
             b->soc_pct, b->voltage_cv / 100, b->voltage_cv % 100, (long)b->current_ca * 10,
             (unsigned long)b->remaining_cah, (unsigned long)b->full_cah, b->protection, b->fets);
}

static void keep_cells(const uint16_t *mv, size_t n)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(s_status.cell_mv, mv, n * sizeof mv[0]);
    s_status.n_cell_mv = (uint8_t)n;
    xSemaphoreGive(s_lock);
}

static int on_cccd_written(uint16_t conn, const struct ble_gatt_error *error, struct ble_gatt_attr *attr, void *arg)
{
    (void)conn;
    (void)attr;
    (void)arg;
    if (error->status != 0) {
        end_session(false, "notify enable failed");
        return 0;
    }
    send_request();
    return 0;
}

static int on_dsc(uint16_t conn, const struct ble_gatt_error *error, uint16_t chr_val_handle,
                  const struct ble_gatt_dsc *dsc, void *arg)
{
    (void)chr_val_handle;
    (void)arg;
    if (error->status == 0 && dsc) {
        if (s_cccd == 0 && ble_uuid_u16(&dsc->uuid.u) == BLE_GATT_DSC_CLT_CFG_UUID16) {
            s_cccd = dsc->handle;
        }
        return 0;
    }
    if (error->status != BLE_HS_EDONE) {
        end_session(false, "descriptor discovery failed");
        return 0;
    }
    if (s_cccd == 0) {
        s_cccd = (uint16_t)(s_rx_val + 1);  /* (where JBD modules keep it) */
    }
    static const uint8_t on[2] = {0x01, 0x00};
    if (ble_gattc_write_flat(conn, s_cccd, on, sizeof on, on_cccd_written, NULL) != 0) {
        end_session(false, "notify enable failed");
    }
    return 0;
}

/* a 16-bit UUID, also when the battery declares it in its 128-bit form (the Bluetooth base UUID
 * 0000xxxx-0000-1000-8000-00805f9b34fb, as Eco-Worthy's 0001 may be); 0 for any other */
static uint16_t uuid16_of(const ble_uuid_any_t *u)
{
    static const uint8_t base[12] = {0xFB, 0x34, 0x9B, 0x5F, 0x80, 0x00, 0x00, 0x80, 0x00, 0x10, 0x00, 0x00};
    if (u->u.type == BLE_UUID_TYPE_16) {
        return u->u16.value;
    }
    if (u->u.type == BLE_UUID_TYPE_128 && memcmp(u->u128.value, base, sizeof base) == 0 &&
        u->u128.value[14] == 0 && u->u128.value[15] == 0) {
        return (uint16_t)(u->u128.value[12] | u->u128.value[13] << 8);
    }
    return 0;
}

static int on_chr(uint16_t conn, const struct ble_gatt_error *error, const struct ble_gatt_chr *chr, void *arg)
{
    (void)arg;
    if (error->status == 0 && chr) {
        uint16_t u = uuid16_of(&chr->uuid);
        if (u == BMS_UUIDS[s_variant].rx) {
            s_rx_val = chr->val_handle;
        } else if (u == BMS_UUIDS[s_variant].tx) {
            s_tx_val = chr->val_handle;
            s_tx_no_rsp = (chr->properties & BLE_GATT_CHR_PROP_WRITE_NO_RSP) != 0;
        }
        return 0;
    }
    if (error->status != BLE_HS_EDONE) {
        end_session(false, "characteristic discovery failed");
        return 0;
    }
    if (s_rx_val == 0 || s_tx_val == 0) {
        end_session(false, "no BMS characteristics");
        return 0;
    }
    s_cccd = 0;
    if (ble_gattc_disc_all_dscs(conn, s_rx_val, s_svc_end, on_dsc, NULL) != 0) {
        end_session(false, "descriptor discovery failed");
    }
    return 0;
}

/* every service, then the first of BMS_UUIDS the battery has */
static int on_svc(uint16_t conn, const struct ble_gatt_error *error, const struct ble_gatt_svc *svc, void *arg)
{
    (void)arg;
    if (error->status == 0 && svc) {
        uint16_t u = uuid16_of(&svc->uuid);
        for (int v = 0; v < N_VARIANTS; v++) {
            if (u == BMS_UUIDS[v].svc && s_svc_start[v] == 0) {
                s_svc_start[v] = svc->start_handle;
                s_svc_ends[v] = svc->end_handle;
            }
        }
        return 0;
    }
    if (error->status != BLE_HS_EDONE) {
        end_session(false, "service discovery failed");
        return 0;
    }
    for (s_variant = 0; s_variant < N_VARIANTS && s_svc_start[s_variant] == 0; s_variant++) {
    }
    if (s_variant == N_VARIANTS) {
        end_session(false, "no JBD or Eco-Worthy service");
        return 0;
    }
    s_svc_end = s_svc_ends[s_variant];
    s_rx_val = s_tx_val = 0;
    const char *kind = BMS_UUIDS[s_variant].proto == PROTO_ECO ? "Eco-Worthy BMC" : "JBD";
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_sess == SESS_PROBE) {
        int i = bms_disc_find(&s_disc, s_probe_addr.val);
        if (i >= 0) {
            snprintf(s_disc.e[i].kind, sizeof s_disc.e[i].kind, "%s", kind);
        }
    } else {
        snprintf(s_status.kind, sizeof s_status.kind, "%s", kind);
    }
    xSemaphoreGive(s_lock);
    if (ble_gattc_disc_all_chrs(conn, s_svc_start[s_variant], s_svc_end, on_chr, NULL) != 0) {
        end_session(false, "characteristic discovery failed");
    }
    return 0;
}

static void discover(uint16_t conn)
{
    memset(s_svc_start, 0, sizeof s_svc_start);
    memset(s_svc_ends, 0, sizeof s_svc_ends);
    if (ble_gattc_disc_all_svcs(conn, on_svc, NULL) != 0) {
        end_session(false, "service discovery failed");
    }
}

/* a bigger ATT MTU first, so an answer longer than 20 bytes comes whole (good or not, go on) */
static int on_mtu(uint16_t conn, const struct ble_gatt_error *error, uint16_t mtu, void *arg)
{
    (void)arg;
    if (error->status == 0) {
        ESP_LOGD(TAG, "Battery MTU %u", mtu);
    }
    if (s_sess != SESS_NONE && conn == s_conn) {
        discover(conn);
    }
    return 0;
}

static void on_notify_eco(const uint8_t *data, size_t len)
{
    uint8_t frame[BMS_ECO_FRAME_MAX];
    size_t n = bms_eco_framer_feed(&s_eco_framer, data, len, frame);
    while (n > 0 && s_sess != SESS_NONE) {
        switch (bms_eco_cmd(frame)) {
        case BMS_ECO_CMD_HELLO:
            send_eco(BMS_ECO_CMD_BATTERY);
            break;
        case BMS_ECO_CMD_BATTERY:
            if (bms_eco_parse_battery(frame, n, &s_reading)) {
                if (s_sess == SESS_PROBE) {
                    probe_commit(&s_reading);
                    return;
                }
                s_reading.fets = 3;         /* (until the status answer says otherwise) */
                commit(&s_reading, true);
                send_eco(BMS_ECO_CMD_STATUS);
            }
            break;
        case BMS_ECO_CMD_STATUS:
            if (s_got && bms_eco_parse_status(frame, n, &s_reading)) {
                commit(&s_reading, false);
                send_eco(BMS_ECO_CMD_CELLS);
            }
            break;
        case BMS_ECO_CMD_CELLS: {
            uint16_t mv[BLE_BMS_CELLS_MAX];
            size_t nc = bms_eco_parse_cells(frame, n, mv, BLE_BMS_CELLS_MAX);
            if (s_got && nc > 0) {
                keep_cells(mv, nc);
                end_session(true, "");
                return;
            }
            break;
        }
        default:
            break;
        }
        n = bms_eco_framer_feed(&s_eco_framer, NULL, 0, frame);
    }
}

static void on_notify(struct os_mbuf *om)
{
    uint8_t data[BMS_JBD_FRAME_MAX], frame[BMS_JBD_FRAME_MAX];
    uint16_t len = 0;
    if (ble_hs_mbuf_to_flat(om, data, sizeof data, &len) != 0 && len == 0) {
        return;
    }
    if (BMS_UUIDS[s_variant].proto == PROTO_ECO) {
        on_notify_eco(data, len);
        return;
    }
    size_t n = bms_jbd_framer_feed(&s_framer, data, len, frame);
    while (n > 0 && s_sess != SESS_NONE) {
        bms_jbd_basic_t b;
        uint16_t mv[BLE_BMS_CELLS_MAX];
        size_t nc;
        if (!s_got && bms_jbd_parse_basic(frame, n, &b)) {
            if (s_sess == SESS_PROBE) {
                probe_commit(&b);
                return;
            }
            commit(&b, true);
            uint8_t req[BMS_JBD_REQ_LEN];
            bms_jbd_request(BMS_JBD_CMD_CELLS, req);
            write_req(req, sizeof req);     /* then the cell voltages */
        } else if (s_got && (nc = bms_jbd_parse_cells(frame, n, mv, BLE_BMS_CELLS_MAX)) > 0) {
            keep_cells(mv, nc);
            end_session(true, "");
            return;
        }
        n = bms_jbd_framer_feed(&s_framer, NULL, 0, frame);
    }
}

static int bms_gap_cb(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        s_connecting = false;
        if (event->connect.status != 0) {
            ESP_LOGI(TAG, "Battery connect failed (status %d)", event->connect.status);
            end_session(false, "connect failed");
            break;
        }
        s_conn = event->connect.conn_handle;
        if (s_sess == SESS_NONE) {          /* (the guard ran out while connecting) */
            ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
            break;
        }
        s_variant = 0;
        s_svc_end = 0;
        s_got = false;
        if (ble_gattc_exchange_mtu(s_conn, on_mtu, NULL) != 0) {
            discover(s_conn);
        }
        break;

    case BLE_GAP_EVENT_NOTIFY_RX:
        if (event->notify_rx.conn_handle == s_conn && event->notify_rx.attr_handle == s_rx_val) {
            on_notify(event->notify_rx.om);
        }
        break;

    case BLE_GAP_EVENT_DISCONNECT:
        if (event->disconnect.conn.conn_handle != s_conn) {
            /* not the link of this read (an older one's late news, or one we never saw
             * come up): it must not end the read, or the connect still pending */
            ESP_LOGW(TAG, "A battery link we weren't using went down (reason %d)", event->disconnect.reason);
            ble_central_resume();
            break;
        }
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        if (s_sess != SESS_NONE) {
            ESP_LOGI(TAG, "Battery link dropped (reason %d)", event->disconnect.reason);
        }
        end_session(false, "link dropped"); /* (nothing when the read had finished) */
        ble_central_resume();
        break;

    default:
        break;
    }
    return 0;
}

int ble_bms_connect(uint8_t own_addr_type)
{
    const ble_addr_t *to;
    if (poll_ready()) {                     /* the watched battery's poll comes first */
        s_sess = SESS_POLL;
        to = &s_addr;
    } else if (probe_ready()) {
        s_sess = SESS_PROBE;
        to = &s_probe_addr;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        int i = bms_disc_find(&s_disc, s_probe_addr.val);
        if (i >= 0) {
            s_disc.e[i].read = BMS_DISC_READ_BUSY;
            s_disc.e[i].read_ms = now_ms();
        }
        xSemaphoreGive(s_lock);
        ble_npl_callout_reset(&s_probe_co, ble_npl_time_ms_to_ticks32(PROBE_MS));
    } else {
        return -1;
    }
    s_connecting = true;
    s_connect_us = esp_timer_get_time();
    int rc = ble_gap_connect(own_addr_type, to, 10000, NULL, bms_gap_cb, NULL);
    if (rc != 0) {
        s_connecting = false;
        char why[32];
        snprintf(why, sizeof why, "connect rc=%d", rc);
        end_session(false, why);
    }
    return rc;
}

#else /* !CONFIG_PIGALARM_BMS_ENABLE */

void ble_bms_start(void)
{
}

void ble_bms_discover(bool on, bool all_devices)
{
    s_disc_want = on;                       /* (nothing listens) */
    s_disc_all = all_devices;
}

void ble_bms_use(const uint8_t addr[6], uint8_t addr_type, const char *label)
{
    app_config_set_bms(addr, addr_type, label);
}

bool ble_bms_use_label(const char *label)
{
    (void)label;
    return false;
}

void ble_bms_describe(char *buf, size_t n)
{
    snprintf(buf, n, "no battery reading in this build");
}

size_t ble_bms_discover_get(bms_disc_entry_t *out, size_t max, uint32_t *now, int *watched)
{
    (void)out;
    (void)max;
    *now = now_ms();
    *watched = -1;
    return s_disc.n;                        /* (always 0) */
}

void ble_bms_on_adv(const struct ble_gap_disc_desc *disc, const struct ble_hs_adv_fields *fields)
{
    (void)disc;
    (void)fields;
}

bool ble_bms_wants_scan(void)
{
    return false;
}

bool ble_bms_wants_connect(void)
{
    return false;
}

int ble_bms_connect(uint8_t own_addr_type)
{
    (void)own_addr_type;
    return -1;
}

bool ble_bms_busy(void)
{
    return false;
}

#endif

#else /* no Bluetooth: the finder finds nothing, a pick is only saved */

void ble_bms_discover(bool on, bool all_devices)
{
    s_disc_want = on;                       /* (nothing listens) */
    s_disc_all = all_devices;
}

void ble_bms_use(const uint8_t addr[6], uint8_t addr_type, const char *label)
{
    app_config_set_bms(addr, addr_type, label);
}

bool ble_bms_use_label(const char *label)
{
    (void)label;
    return false;
}

void ble_bms_describe(char *buf, size_t n)
{
    snprintf(buf, n, "no battery reading in this build");
}

size_t ble_bms_discover_get(bms_disc_entry_t *out, size_t max, uint32_t *now, int *watched)
{
    (void)out;
    (void)max;
    *now = now_ms();
    *watched = -1;
    return s_disc.n;                        /* (always 0) */
}

#endif
