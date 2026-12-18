#include "ble_nus_client.h"

#include <string.h>
#include "ble_bms.h"
#include "esp_log.h"
#include "sdkconfig.h"

static const char *TAG = "ble_nus";

#if CONFIG_PIGALARM_BLE_ENABLE && CONFIG_BT_NIMBLE_ENABLED

#include "host/ble_hs.h"
#include "host/ble_uuid.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"

/* Nordic UART Service (NUS) 128-bit UUIDs in little-endian byte order */
static const ble_uuid128_t NUS_SVC_UUID = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0,
    0x93, 0xf3, 0xa3, 0xb5, 0x01, 0x00, 0x40, 0x6e
);

/* NUS RX characteristic (Central -> Peripheral write): 6E400002-... */
static const ble_uuid128_t NUS_RX_CHR_UUID = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0,
    0x93, 0xf3, 0xa3, 0xb5, 0x02, 0x00, 0x40, 0x6e
);

static uint8_t s_own_addr_type = 0;
static volatile uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static volatile uint16_t s_nus_rx_val_handle = 0;
static volatile uint8_t s_nus_rx_props = 0;

static ble_nus_ready_cb_t s_ready_cb = NULL;
static volatile bool s_nus_connecting = false;  /* our connect procedure to the Mini is pending */
static bool s_synced = false;

static void ble_nus_start_scan(void);

static int nus_chr_disc_cb(uint16_t conn_handle,
                           const struct ble_gatt_error *error,
                           const struct ble_gatt_chr *chr,
                           void *arg)
{
    (void)arg;
    if (error->status == 0 && chr != NULL) {
        if (ble_uuid_cmp(&chr->uuid.u, &NUS_RX_CHR_UUID.u) == 0) {
            s_nus_rx_val_handle = chr->val_handle;
            s_nus_rx_props = chr->properties;
            ESP_LOGI(TAG, "Discovered NUS RX char (handle=%u, props=0x%02X)",
                     s_nus_rx_val_handle, s_nus_rx_props);
        }
    } else if (error->status == BLE_HS_EDONE) {
        if (s_nus_rx_val_handle == 0) {
            ESP_LOGW(TAG, "NUS RX characteristic not found on peer; disconnecting");
            ble_gap_terminate(conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        } else {
            ESP_LOGI(TAG, "NUS link ready");
            if (s_ready_cb) {
                s_ready_cb();
            }
        }
    }
    return 0;
}

static int nus_svc_disc_cb(uint16_t conn_handle,
                           const struct ble_gatt_error *error,
                           const struct ble_gatt_svc *service,
                           void *arg)
{
    (void)arg;
    if (error->status == 0 && service != NULL) {
        ESP_LOGI(TAG, "Found NUS service (handles %u..%u), discovering chars...",
                 service->start_handle, service->end_handle);
        ble_gattc_disc_all_chrs(conn_handle, service->start_handle,
                                service->end_handle, nus_chr_disc_cb, NULL);
    } else if (error->status != BLE_HS_EDONE) {
        ESP_LOGW(TAG, "NUS service discovery error: %d", error->status);
    }
    return 0;
}

static bool adv_matches_target(const struct ble_hs_adv_fields *fields)
{
    /* Match 1: explicit NUS 128-bit UUID in advertisement */
    for (int i = 0; i < fields->num_uuids128; i++) {
        if (ble_uuid_cmp(&fields->uuids128[i].u, &NUS_SVC_UUID.u) == 0) {
            return true;
        }
    }

    /* Match 2: case-insensitive device name prefix matches CONFIG_PIGALARM_BLE_TARGET_NAME */
    const char *target = CONFIG_PIGALARM_BLE_TARGET_NAME;
    size_t target_len = strlen(target);
    if (target_len > 0 && fields->name != NULL && fields->name_len >= target_len) {
        bool match = true;
        for (size_t i = 0; i < target_len; i++) {
            char a = (char)fields->name[i];
            char b = target[i];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            if (a != b) {
                match = false;
                break;
            }
        }
        if (match) {
            return true;
        }
    }
    return false;
}

static int ble_gap_event_cb(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_DISC: {
        struct ble_hs_adv_fields fields;
        if (ble_hs_adv_parse_fields(&fields, event->disc.data, event->disc.length_data) != 0) {
            return 0;
        }
        ble_bms_on_adv(&event->disc, &fields);
        if (s_conn_handle == BLE_HS_CONN_HANDLE_NONE && !s_nus_connecting && adv_matches_target(&fields)) {
            ESP_LOGI(TAG, "Matched Blowfang peer, stopping scan and connecting...");
            ble_gap_disc_cancel();
            s_nus_connecting = true;
            int rc = ble_gap_connect(s_own_addr_type, &event->disc.addr, 30000,
                                     NULL, ble_gap_event_cb, NULL);
            if (rc != 0) {
                ESP_LOGW(TAG, "ble_gap_connect failed (%d), restarting scan", rc);
                s_nus_connecting = false;
                ble_central_resume();
            }
        } else if (ble_bms_wants_connect() && !s_nus_connecting) {
            ble_central_resume();           /* the battery just showed up: go get its reading */
        }
        break;
    }

    case BLE_GAP_EVENT_CONNECT:
        s_nus_connecting = false;
        if (event->connect.status == 0) {
            s_conn_handle = event->connect.conn_handle;
            s_nus_rx_val_handle = 0;
            ESP_LOGI(TAG, "Connected (conn_handle=%u), discovering NUS service...", s_conn_handle);
            ble_gattc_disc_svc_by_uuid(s_conn_handle, &NUS_SVC_UUID.u, nus_svc_disc_cb, NULL);
        } else {
            ESP_LOGW(TAG, "Connection failed (status=%d), resuming scan", event->connect.status);
            s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
            s_nus_rx_val_handle = 0;
        }
        ble_central_resume();
        break;

    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGW(TAG, "Disconnected from Blowfang (reason=%d), resuming scan",
                 event->disconnect.reason);
        /* A connect that fails to be established (reason 574, HCI 0x3E) comes only as this
           event, with no BLE_GAP_EVENT_CONNECT. Left set, s_nus_connecting kept every later
           scan and match off, so the P4 never found the Mini again until a reboot (road test
           2026-12-18: the K6 showed BT LINK LOST with the Mini at home) */
        s_nus_connecting = false;
        s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
        s_nus_rx_val_handle = 0;
        ble_central_resume();
        break;

    case BLE_GAP_EVENT_DISC_COMPLETE:
        ble_central_resume();
        break;

    default:
        break;
    }
    return 0;
}

static void ble_nus_start_scan(void)
{
    struct ble_gap_disc_params params = {0};
    /* the battery finder wants every advertisement (signal and last-heard keep updating) */
    params.filter_duplicates = ble_bms_discovering() ? 0 : 1;
    params.passive = 0;
    params.itvl = BLE_GAP_SCAN_ITVL_MS(100);
    params.window = BLE_GAP_SCAN_WIN_MS(50);

    int rc = ble_gap_disc(s_own_addr_type, BLE_HS_FOREVER, &params, ble_gap_event_cb, NULL);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGW(TAG, "ble_gap_disc failed: %d", rc);
    }
}

/*
 * One scan and one connect procedure at a time serve two links: the Mini (kept up) and the
 * repeater battery's BMS (ble_bms.c: connect, read, hang up every few minutes; while the battery
 * finder is open, also a scan all the time and a quick read of each battery it finds). Called
 * from the host task after anything that changes what is wanted.
 */
void ble_central_resume(void)
{
    if (!s_synced || s_nus_connecting) {
        return;
    }
    if (ble_bms_wants_connect()) {
        if (ble_gap_disc_active()) {
            ble_gap_disc_cancel();
        }
        if (ble_bms_connect(s_own_addr_type) == 0) {
            return;
        }
    }
    if (ble_bms_busy()) {
        /* no scan while a battery link is being made or is up: on the P4's hosted controller
         * a scan beside it starved the link (bench 12-17: polls and the finder's reads got no
         * answer, or the link dropped, while the finder or the Mini's search scanned) */
        if (ble_gap_disc_active()) {
            ble_gap_disc_cancel();
        }
        return;
    }
    bool want_scan = s_conn_handle == BLE_HS_CONN_HANDLE_NONE || ble_bms_wants_scan();
    if (want_scan) {
        ble_nus_start_scan();
    } else if (ble_gap_disc_active()) {
        ble_gap_disc_cancel();
    }
}

static void ble_on_sync(void)
{
    int rc = ble_hs_id_infer_auto(0, &s_own_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_hs_id_infer_auto failed: %d", rc);
        return;
    }
    ESP_LOGI(TAG, "NimBLE synced; scanning for Blowfang ('%s' / NUS UUID)",
             CONFIG_PIGALARM_BLE_TARGET_NAME);
    s_synced = true;
    ble_bms_start();
    ble_central_resume();
}

static void ble_on_reset(int reason)
{
    ESP_LOGW(TAG, "NimBLE host reset: reason=%d", reason);
    s_synced = false;
    s_nus_connecting = false;
    s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
    s_nus_rx_val_handle = 0;
}

static void nimble_host_task(void *param)
{
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

esp_err_t ble_nus_client_init(void)
{
    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init failed: %s", esp_err_to_name(err));
        return err;
    }

    ble_hs_cfg.reset_cb = ble_on_reset;
    ble_hs_cfg.sync_cb = ble_on_sync;

    nimble_port_freertos_init(nimble_host_task);
    return ESP_OK;
}

void ble_nus_client_set_ready_cb(ble_nus_ready_cb_t cb)
{
    s_ready_cb = cb;
}

bool ble_nus_client_is_ready(void)
{
    return (s_conn_handle != BLE_HS_CONN_HANDLE_NONE) && (s_nus_rx_val_handle != 0);
}

esp_err_t ble_nus_client_send(const char *text)
{
    if (!text) {
        return ESP_ERR_INVALID_ARG;
    }
    uint16_t conn = s_conn_handle;
    uint16_t handle = s_nus_rx_val_handle;
    if (conn == BLE_HS_CONN_HANDLE_NONE || handle == 0) {
        return ESP_ERR_INVALID_STATE;
    }

    /* Blowfang's ATT server uses MTU 23 (max 20-byte write payload per packet).
     * Chunk longer newline-terminated commands into <= 20-byte writes. */
    uint16_t mtu = ble_att_mtu(conn);
    size_t max_chunk = (mtu > 3) ? (size_t)(mtu - 3) : 20;
    if (max_chunk > 20) {
        max_chunk = 20;
    }

    size_t total = strlen(text);
    size_t off = 0;
    while (off < total) {
        size_t chunk = total - off;
        if (chunk > max_chunk) {
            chunk = max_chunk;
        }
        int rc;
        if (s_nus_rx_props & BLE_GATT_CHR_PROP_WRITE_NO_RSP) {
            rc = ble_gattc_write_no_rsp_flat(conn, handle, text + off, (uint16_t)chunk);
        } else {
            rc = ble_gattc_write_flat(conn, handle, text + off, (uint16_t)chunk, NULL, NULL);
        }
        if (rc != 0) {
            return ESP_FAIL;
        }
        off += chunk;
    }
    return ESP_OK;
}

#else

void ble_central_resume(void)
{
}

esp_err_t ble_nus_client_init(void)
{
    ESP_LOGW(TAG, "BLE NUS client disabled in Kconfig");
    return ESP_OK;
}

bool ble_nus_client_is_ready(void)
{
    return false;
}

void ble_nus_client_set_ready_cb(ble_nus_ready_cb_t cb)
{
    (void)cb;
}

esp_err_t ble_nus_client_send(const char *text)
{
    (void)text;
    return ESP_ERR_NOT_SUPPORTED;
}

#endif
