#include "ble_bms.h"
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

#if CONFIG_PIGALARM_BLE_ENABLE && CONFIG_BT_NIMBLE_ENABLED

#include "ble_nus_client.h"
#include "host/ble_hs.h"
#include "host/ble_uuid.h"
#include "nimble/nimble_port.h"
#include "mbedtls/sha256.h"

#if CONFIG_PIGALARM_BMS_ENABLE

#define SESSION_MS 45000            /* a poll's whole time: scan (when needed), connect, read */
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

static struct ble_npl_callout s_poll_co, s_guard_co;
static bool s_enabled, s_due, s_connecting, s_have_addr, s_cfg_addr_ok;
static ble_addr_t s_addr, s_cfg_addr;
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
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
    }
    ble_npl_callout_reset(&s_poll_co, ble_npl_time_ms_to_ticks32(CONFIG_PIGALARM_BMS_POLL_SEC * 1000u));
    if (s_cb) {
        ble_bms_status_t st;
        ble_bms_get_status(&st);
        s_cb(&st);
    }
    ble_central_resume();
}

static void poll_cb(struct ble_npl_event *ev)
{
    (void)ev;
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
    if (s_connecting) {
        ble_gap_conn_cancel();              /* (its CONNECT event then comes with an error) */
        s_connecting = false;
    }
    if (s_got) {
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

void ble_bms_start(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    s_cfg_addr_ok = parse_addr(CONFIG_PIGALARM_BMS_ADDR, &s_cfg_addr);
    s_enabled = s_cfg_addr_ok || CONFIG_PIGALARM_BMS_NAME[0] != '\0' ||
                strlen(CONFIG_PIGALARM_BMS_ADDR_SHA256) == 64;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.enabled = s_enabled;
    snprintf(s_status.label, sizeof s_status.label, "%s", CONFIG_PIGALARM_BMS_LABEL);
    xSemaphoreGive(s_lock);
    if (!s_enabled) {
        ESP_LOGI(TAG, "No battery configured (CONFIG_PIGALARM_BMS_NAME / _ADDR)");
        return;
    }
    static bool inited;
    if (!inited) {
        ble_npl_callout_init(&s_poll_co, nimble_port_get_dflt_eventq(), poll_cb, NULL);
        ble_npl_callout_init(&s_guard_co, nimble_port_get_dflt_eventq(), guard_cb, NULL);
        inited = true;
    }
    if (s_cfg_addr_ok) {
        s_addr = s_cfg_addr;
        s_have_addr = true;
    }
    ESP_LOGI(TAG, "Battery '%s'%s: first poll in 20 s, then every %d s", CONFIG_PIGALARM_BMS_NAME,
             s_cfg_addr_ok ? " (address set)" : "", CONFIG_PIGALARM_BMS_POLL_SEC);
    ble_npl_callout_reset(&s_poll_co, ble_npl_time_ms_to_ticks32(20000));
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

void ble_bms_on_adv(const struct ble_gap_disc_desc *disc, const struct ble_hs_adv_fields *fields)
{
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
    return s_enabled && s_due && !s_have_addr && !s_connecting && s_conn == BLE_HS_CONN_HANDLE_NONE;
}

bool ble_bms_wants_connect(void)
{
    return s_enabled && s_due && s_have_addr && !s_connecting && s_conn == BLE_HS_CONN_HANDLE_NONE;
}

static int on_write_req(uint16_t conn, const struct ble_gatt_error *error, struct ble_gatt_attr *attr, void *arg)
{
    (void)conn;
    (void)attr;
    (void)arg;
    if (error->status != 0) {
        finish(false, "request write failed");
    }
    return 0;
}

static void write_req(const uint8_t *req, size_t len)
{
    int rc = s_tx_no_rsp ? ble_gattc_write_no_rsp_flat(s_conn, s_tx_val, req, (uint16_t)len)
                         : ble_gattc_write_flat(s_conn, s_tx_val, req, (uint16_t)len, on_write_req, NULL);
    if (rc != 0) {
        finish(false, "request write failed");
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
        finish(false, "notify enable failed");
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
        finish(false, "descriptor discovery failed");
        return 0;
    }
    if (s_cccd == 0) {
        s_cccd = (uint16_t)(s_rx_val + 1);  /* (where JBD modules keep it) */
    }
    static const uint8_t on[2] = {0x01, 0x00};
    if (ble_gattc_write_flat(conn, s_cccd, on, sizeof on, on_cccd_written, NULL) != 0) {
        finish(false, "notify enable failed");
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
        finish(false, "characteristic discovery failed");
        return 0;
    }
    if (s_rx_val == 0 || s_tx_val == 0) {
        finish(false, "no BMS characteristics");
        return 0;
    }
    s_cccd = 0;
    if (ble_gattc_disc_all_dscs(conn, s_rx_val, s_svc_end, on_dsc, NULL) != 0) {
        finish(false, "descriptor discovery failed");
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
        finish(false, "service discovery failed");
        return 0;
    }
    for (s_variant = 0; s_variant < N_VARIANTS && s_svc_start[s_variant] == 0; s_variant++) {
    }
    if (s_variant == N_VARIANTS) {
        finish(false, "no JBD or Eco-Worthy service");
        return 0;
    }
    s_svc_end = s_svc_ends[s_variant];
    s_rx_val = s_tx_val = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(s_status.kind, sizeof s_status.kind, "%s",
             BMS_UUIDS[s_variant].proto == PROTO_ECO ? "Eco-Worthy BMC" : "JBD");
    xSemaphoreGive(s_lock);
    if (ble_gattc_disc_all_chrs(conn, s_svc_start[s_variant], s_svc_end, on_chr, NULL) != 0) {
        finish(false, "characteristic discovery failed");
    }
    return 0;
}

static void discover(uint16_t conn)
{
    memset(s_svc_start, 0, sizeof s_svc_start);
    memset(s_svc_ends, 0, sizeof s_svc_ends);
    if (ble_gattc_disc_all_svcs(conn, on_svc, NULL) != 0) {
        finish(false, "service discovery failed");
    }
}

/* a bigger ATT MTU first, so an answer longer than 20 bytes comes whole (good or not, go on) */
static int on_mtu(uint16_t conn, const struct ble_gatt_error *error, uint16_t mtu, void *arg)
{
    (void)arg;
    if (error->status == 0) {
        ESP_LOGD(TAG, "Battery MTU %u", mtu);
    }
    if (s_due && conn == s_conn) {
        discover(conn);
    }
    return 0;
}

static void on_notify_eco(const uint8_t *data, size_t len)
{
    uint8_t frame[BMS_ECO_FRAME_MAX];
    size_t n = bms_eco_framer_feed(&s_eco_framer, data, len, frame);
    while (n > 0 && s_due) {
        switch (bms_eco_cmd(frame)) {
        case BMS_ECO_CMD_HELLO:
            send_eco(BMS_ECO_CMD_BATTERY);
            break;
        case BMS_ECO_CMD_BATTERY:
            if (bms_eco_parse_battery(frame, n, &s_reading)) {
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
                finish(true, "");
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
    while (n > 0 && s_due) {
        bms_jbd_basic_t b;
        uint16_t mv[BLE_BMS_CELLS_MAX];
        size_t nc;
        if (!s_got && bms_jbd_parse_basic(frame, n, &b)) {
            commit(&b, true);
            uint8_t req[BMS_JBD_REQ_LEN];
            bms_jbd_request(BMS_JBD_CMD_CELLS, req);
            write_req(req, sizeof req);     /* then the cell voltages */
        } else if (s_got && (nc = bms_jbd_parse_cells(frame, n, mv, BLE_BMS_CELLS_MAX)) > 0) {
            keep_cells(mv, nc);
            finish(true, "");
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
            finish(false, "connect failed");
            break;
        }
        s_conn = event->connect.conn_handle;
        if (!s_due) {                       /* (the guard ran out while connecting) */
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
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        finish(false, "link dropped");      /* (nothing when the poll had finished) */
        ble_central_resume();
        break;

    default:
        break;
    }
    return 0;
}

int ble_bms_connect(uint8_t own_addr_type)
{
    s_connecting = true;
    int rc = ble_gap_connect(own_addr_type, &s_addr, 10000, NULL, bms_gap_cb, NULL);
    if (rc != 0) {
        s_connecting = false;
        char why[32];
        snprintf(why, sizeof why, "connect rc=%d", rc);
        finish(false, why);
    }
    return rc;
}

#else /* !CONFIG_PIGALARM_BMS_ENABLE */

void ble_bms_start(void)
{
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

#endif
#endif
