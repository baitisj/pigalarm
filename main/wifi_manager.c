#include "wifi_manager.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "sdkconfig.h"

static const char *TAG = "wifi_mgr";

#define NVS_NS "wifi_mgr"
#define KEY_ON "on"
#define KEY_SAVED "saved"
#define KEY_SEEDED "seeded"

#define BIT_CONNECTED BIT0

#define ATTEMPTS_PER_NETWORK 2
#define CONNECT_TIMEOUT_US (30LL * 1000000LL)
#define SWITCH_TIMEOUT_US (3LL * 1000000LL)
#define SCAN_RETRY_US (5LL * 1000000LL)
#define SCAN_RECORDS_MAX 40

/* the pause before looking again when no saved network could be joined */
static const uint16_t BACKOFF_S[] = {
    15,
    30,
    60,
    120,
    300,
};

/* one saved network, as kept in NVS (the blob is an array of these, most recent first) */
typedef struct {
    char ssid[33];
    char pass[65];
    uint8_t hidden;
    uint8_t rsv[3];
} saved_rec_t;

typedef enum {
    M_ENABLE,
    M_DISABLE,
    M_SCAN,
    M_CONNECT,
    M_FORGET,
    M_STA_START,
    M_SCAN_DONE,
    M_DISCONNECTED,
    M_GOT_IP,
    M_LOST_IP,
} msg_type_t;

typedef struct {
    uint8_t type;
    uint8_t hidden;
    uint8_t has_pass;
    uint16_t reason;
    char ssid[33];
    char pass[65];
} msg_t;

/* shared with readers (under s_lock) */
static SemaphoreHandle_t s_lock;
static EventGroupHandle_t s_eg;
static QueueHandle_t s_q;
static wifi_mgr_status_t s_status;
static wifi_mgr_ap_t s_scan[WIFI_MGR_SCAN_MAX];
static size_t s_n_scan;
static saved_rec_t s_saved[WIFI_MGR_SAVED_MAX];
static size_t s_n_saved;

/* the manager task's own */
static esp_netif_t *s_netif;
static bool s_started;              /* esp_wifi_start() done */
static saved_rec_t s_target;        /* the network joined or being joined */
static bool s_target_new;           /* asked for by a person: saved only once it connects */
static int s_attempts;
static saved_rec_t s_pending;       /* a join waiting for the old network to be left */
static bool s_pending_valid;
static int64_t s_pending_deadline_us;
static char s_cand[WIFI_MGR_SAVED_MAX][33];
static size_t s_n_cand, s_cand_i;
static bool s_scan_running, s_scan_for_auto, s_scan_pending;
static int64_t s_retry_at_us;       /* 0: no retry due */
static size_t s_backoff_i;
static int64_t s_connect_deadline_us;
static int64_t s_connected_at_us;

static void lock(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void unlock(void)
{
    xSemaphoreGive(s_lock);
}

static void set_msg(const char *fmt, ...)
{
    char buf[sizeof(s_status.message)];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    lock();
    memcpy(s_status.message, buf, sizeof buf);
    unlock();
    if (buf[0]) {
        ESP_LOGI(TAG, "%s", buf);
    }
}

static void set_state(wifi_mgr_state_t st, const char *ssid)
{
    lock();
    s_status.state = st;
    snprintf(s_status.ssid, sizeof s_status.ssid, "%s", ssid ? ssid : "");
    if (st != WIFI_MGR_CONNECTED) {
        s_status.ip[0] = s_status.netmask[0] = s_status.gateway[0] = s_status.dns[0] = '\0';
        s_status.rssi = 0;
        s_status.channel = 0;
        s_status.security[0] = '\0';
    }
    unlock();
    if (st != WIFI_MGR_CONNECTED) {
        xEventGroupClearBits(s_eg, BIT_CONNECTED);
    }
}

const char *wifi_manager_state_name(wifi_mgr_state_t state)
{
    switch (state) {
    case WIFI_MGR_OFF:
        return "Off";
    case WIFI_MGR_IDLE:
        return "Not connected";
    case WIFI_MGR_CONNECTING:
        return "Connecting";
    case WIFI_MGR_CONNECTED:
        return "Connected";
    }
    return "?";
}

static const char *reason_text(uint16_t reason)
{
    switch (reason) {
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_MIC_FAILURE:
        return "wrong password?";
    case WIFI_REASON_NO_AP_FOUND:
    case 210:   /* no AP with compatible security */
    case 211:   /* none at or above the auth threshold */
    case 212:   /* none above the RSSI threshold */
        return "not found";
    case WIFI_REASON_BEACON_TIMEOUT:
        return "signal lost";
    case WIFI_REASON_ASSOC_FAIL:
    case WIFI_REASON_CONNECTION_FAIL:
        return "couldn't connect";
    case WIFI_REASON_ASSOC_LEAVE:
        return "left";
    default:
        return NULL;
    }
}

static bool reason_is_auth(uint16_t reason)
{
    return reason == WIFI_REASON_AUTH_FAIL || reason == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
           reason == WIFI_REASON_HANDSHAKE_TIMEOUT || reason == WIFI_REASON_MIC_FAILURE;
}

static const char *auth_name(wifi_auth_mode_t m)
{
    switch (m) {
    case WIFI_AUTH_OPEN:
        return "Open";
    case WIFI_AUTH_WEP:
        return "WEP";
    case WIFI_AUTH_WPA_PSK:
        return "WPA";
    case WIFI_AUTH_WPA2_PSK:
        return "WPA2";
    case WIFI_AUTH_WPA_WPA2_PSK:
        return "WPA/WPA2";
    case WIFI_AUTH_WPA3_PSK:
        return "WPA3";
    case WIFI_AUTH_WPA2_WPA3_PSK:
        return "WPA2/WPA3";
    case WIFI_AUTH_OWE:
        return "OWE";
    default:
        return "Secured";
    }
}

/* ---- the saved list (NVS) ---- */

static void saved_persist(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        lock();
        if (s_n_saved == 0) {
            err = nvs_erase_key(h, KEY_SAVED);
            if (err == ESP_ERR_NVS_NOT_FOUND) {
                err = ESP_OK;
            }
        } else {
            err = nvs_set_blob(h, KEY_SAVED, s_saved, s_n_saved * sizeof(saved_rec_t));
        }
        s_status.saved_gen++;
        unlock();
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Saving the network list: %s", esp_err_to_name(err));
    }
}

static int saved_find(const char *ssid)
{
    for (size_t i = 0; i < s_n_saved; i++) {
        if (strcmp(s_saved[i].ssid, ssid) == 0) {
            return (int)i;
        }
    }
    return -1;
}

/* rec to the front of the list (the most recently used), keeping WIFI_MGR_SAVED_MAX */
static void saved_promote(const saved_rec_t *rec)
{
    lock();
    int at = saved_find(rec->ssid);
    size_t n = s_n_saved;
    if (at >= 0) {
        memmove(&s_saved[1], &s_saved[0], (size_t)at * sizeof(saved_rec_t));
    } else {
        size_t keep = n < WIFI_MGR_SAVED_MAX ? n : WIFI_MGR_SAVED_MAX - 1;
        memmove(&s_saved[1], &s_saved[0], keep * sizeof(saved_rec_t));
        s_n_saved = keep + 1;
    }
    s_saved[0] = *rec;
    unlock();
    saved_persist();
}

static bool saved_remove(const char *ssid)
{
    lock();
    int at = saved_find(ssid);
    if (at >= 0) {
        memmove(&s_saved[at], &s_saved[at + 1], (s_n_saved - (size_t)at - 1) * sizeof(saved_rec_t));
        s_n_saved--;
        memset(&s_saved[s_n_saved], 0, sizeof(saved_rec_t));
    }
    unlock();
    if (at >= 0) {
        saved_persist();
    }
    return at >= 0;
}

static void nvs_load(bool *enabled)
{
#ifdef CONFIG_PIGALARM_WIFI_DEFAULT_ON
    *enabled = true;
#else
    *enabled = false;
#endif
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    uint8_t v;
    if (nvs_get_u8(h, KEY_ON, &v) == ESP_OK) {
        *enabled = v != 0;
    }
    size_t len = sizeof s_saved;
    if (nvs_get_blob(h, KEY_SAVED, s_saved, &len) == ESP_OK && len % sizeof(saved_rec_t) == 0) {
        s_n_saved = len / sizeof(saved_rec_t);
        for (size_t i = 0; i < s_n_saved; i++) {
            s_saved[i].ssid[32] = '\0';
            s_saved[i].pass[64] = '\0';
        }
    } else {
        s_n_saved = 0;
    }
    /* a network named at build time (menuconfig) is added once, the first time */
    uint8_t seeded = 0;
    nvs_get_u8(h, KEY_SEEDED, &seeded);
    if (!seeded && CONFIG_PIGALARM_WIFI_SSID[0] != '\0') {
        if (s_n_saved == 0) {
            snprintf(s_saved[0].ssid, sizeof s_saved[0].ssid, "%s", CONFIG_PIGALARM_WIFI_SSID);
            snprintf(s_saved[0].pass, sizeof s_saved[0].pass, "%s", CONFIG_PIGALARM_WIFI_PASSWORD);
            s_saved[0].hidden = 1;
            s_n_saved = 1;
            nvs_set_blob(h, KEY_SAVED, s_saved, sizeof(saved_rec_t));
        }
        nvs_set_u8(h, KEY_SEEDED, 1);
        nvs_commit(h);
    }
    nvs_close(h);
}

static void save_enabled(bool on)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, KEY_ON, on ? 1 : 0);
        nvs_commit(h);
        nvs_close(h);
    }
    lock();
    s_status.enabled = on;
    unlock();
}

/* ---- the manager's steps (manager task only) ---- */

static void retry_later(int64_t us)
{
    s_retry_at_us = esp_timer_get_time() + us;
}

static void retry_backoff(void)
{
    size_t n = sizeof(BACKOFF_S) / sizeof(BACKOFF_S[0]);
    uint16_t s = BACKOFF_S[s_backoff_i < n ? s_backoff_i : n - 1];
    if (s_backoff_i < n) {
        s_backoff_i++;
    }
    retry_later((int64_t)s * 1000000LL);
}

static bool do_scan(bool for_auto)
{
    wifi_scan_config_t sc = {
        .show_hidden = false,
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
    };
    esp_err_t err = esp_wifi_scan_start(&sc, false);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Scan: %s", esp_err_to_name(err));
        if (for_auto) {
            retry_later(SCAN_RETRY_US);
        }
        return false;
    }
    s_scan_running = true;
    s_scan_for_auto = s_scan_for_auto || for_auto;
    lock();
    s_status.scanning = true;
    unlock();
    return true;
}

static void start_connect(const saved_rec_t *rec)
{
    s_target = *rec;
    s_retry_at_us = 0;
    if (s_scan_running) {
        esp_wifi_scan_stop();
        s_scan_running = false;
        s_scan_for_auto = false;
        lock();
        s_status.scanning = false;
        unlock();
    }
    wifi_config_t cfg = {0};
    memcpy(cfg.sta.ssid, rec->ssid, strnlen(rec->ssid, 32));
    memcpy(cfg.sta.password, rec->pass, strnlen(rec->pass, 64));
    size_t plen = strlen(rec->pass);
    cfg.sta.threshold.authmode = plen == 0 ? WIFI_AUTH_OPEN : (plen < 8 ? WIFI_AUTH_WEP : WIFI_AUTH_WPA_PSK);
    cfg.sta.pmf_cfg.capable = true;
    cfg.sta.pmf_cfg.required = false;
    cfg.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    cfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    set_state(WIFI_MGR_CONNECTING, rec->ssid);
    set_msg("Joining %s...", rec->ssid);
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    if (err == ESP_OK) {
        err = esp_wifi_connect();
    }
    memset(&cfg, 0, sizeof cfg);
    if (err != ESP_OK) {
        set_state(WIFI_MGR_IDLE, NULL);
        set_msg("Couldn't start joining %s (%s)", rec->ssid, esp_err_to_name(err));
        retry_backoff();
        return;
    }
    s_connect_deadline_us = esp_timer_get_time() + CONNECT_TIMEOUT_US;
}

static void next_candidate(const char *why)
{
    while (s_cand_i < s_n_cand) {
        const char *ssid = s_cand[s_cand_i++];
        int at = saved_find(ssid);
        if (at >= 0) {
            saved_rec_t rec = s_saved[at];
            s_target_new = false;
            s_attempts = 0;
            start_connect(&rec);
            return;
        }
    }
    set_state(WIFI_MGR_IDLE, NULL);
    if (why) {
        set_msg("%s", why);
    }
    retry_backoff();
}

/* the saved networks the last scan found, most recently used first; then hidden ones */
static void pick_candidates(void)
{
    s_n_cand = 0;
    s_cand_i = 0;
    for (size_t i = 0; i < s_n_saved; i++) {
        bool seen = s_saved[i].hidden != 0;
        for (size_t j = 0; j < s_n_scan && !seen; j++) {
            seen = strcmp(s_scan[j].ssid, s_saved[i].ssid) == 0;
        }
        if (seen) {
            memcpy(s_cand[s_n_cand++], s_saved[i].ssid, 33);
        }
    }
    if (s_n_cand == 0) {
        set_state(WIFI_MGR_IDLE, NULL);
        set_msg("No saved network in range");
        retry_backoff();
        return;
    }
    next_candidate(NULL);
}

/* look for the saved networks and join the best one */
static void auto_begin(void)
{
    if (!s_status.enabled || !s_started) {
        return;
    }
    if (s_n_saved == 0) {
        set_state(WIFI_MGR_IDLE, NULL);
        set_msg("No saved networks: pick one below");
        s_retry_at_us = 0;
        return;
    }
    set_state(WIFI_MGR_IDLE, NULL);
    set_msg("Looking for saved networks...");
    if (!s_scan_running) {
        do_scan(true);
    } else {
        s_scan_for_auto = true;
    }
}

static void on_scan_done(void)
{
    s_scan_running = false;
    bool for_auto = s_scan_for_auto;
    s_scan_for_auto = false;

    uint16_t n = SCAN_RECORDS_MAX;
    wifi_ap_record_t *recs = calloc(SCAN_RECORDS_MAX, sizeof(wifi_ap_record_t));
    if (recs == NULL) {
        esp_wifi_clear_ap_list();
        n = 0;
    } else if (esp_wifi_scan_get_ap_records(&n, recs) != ESP_OK) {
        n = 0;
    }
    esp_wifi_clear_ap_list();

    wifi_mgr_ap_t list[WIFI_MGR_SCAN_MAX];
    size_t m = 0;
    for (uint16_t i = 0; i < n; i++) {
        const char *ssid = (const char *)recs[i].ssid;
        if (ssid[0] == '\0') {
            continue;                       /* a hidden network: joined by name only */
        }
        size_t k = 0;
        while (k < m && strcmp(list[k].ssid, ssid) != 0) {
            k++;
        }
        if (k < m) {
            if (recs[i].rssi > list[k].rssi) {
                list[k].rssi = recs[i].rssi;
                list[k].channel = recs[i].primary;
            }
            continue;
        }
        if (m == WIFI_MGR_SCAN_MAX) {
            continue;
        }
        snprintf(list[m].ssid, sizeof list[m].ssid, "%s", ssid);
        list[m].rssi = recs[i].rssi;
        list[m].channel = recs[i].primary;
        list[m].secure = recs[i].authmode != WIFI_AUTH_OPEN;
        list[m].saved = false;
        m++;
    }
    free(recs);
    /* strongest first */
    for (size_t i = 1; i < m; i++) {
        wifi_mgr_ap_t t = list[i];
        size_t j = i;
        while (j > 0 && list[j - 1].rssi < t.rssi) {
            list[j] = list[j - 1];
            j--;
        }
        list[j] = t;
    }
    lock();
    for (size_t i = 0; i < m; i++) {
        list[i].saved = saved_find(list[i].ssid) >= 0;
    }
    memcpy(s_scan, list, m * sizeof(wifi_mgr_ap_t));
    s_n_scan = m;
    s_status.scanning = false;
    s_status.scan_gen++;
    unlock();
    ESP_LOGI(TAG, "Scan: %u networks", (unsigned)m);

    if (s_status.enabled && s_status.state == WIFI_MGR_IDLE && s_n_saved > 0 && !s_pending_valid &&
        (for_auto || s_retry_at_us != 0)) {
        pick_candidates();
    }
}

static void on_disconnected(const msg_t *m)
{
    if (s_status.state == WIFI_MGR_OFF) {
        return;
    }
    if (s_pending_valid) {
        s_pending_valid = false;
        saved_rec_t p = s_pending;
        memset(&s_pending, 0, sizeof s_pending);
        s_attempts = 0;
        start_connect(&p);
        return;
    }
    const char *why = reason_text(m->reason);
    char reason[24];
    if (why == NULL) {
        snprintf(reason, sizeof reason, "reason %u", (unsigned)m->reason);
        why = reason;
    }
    if (s_status.state == WIFI_MGR_CONNECTED) {
        ESP_LOGW(TAG, "Lost %s (%s, reason %u); joining again", s_target.ssid, why, (unsigned)m->reason);
        s_attempts = 0;
        saved_rec_t t = s_target;
        start_connect(&t);
        return;
    }
    if (s_status.state != WIFI_MGR_CONNECTING) {
        return;
    }
    if (m->ssid[0] && strcmp(m->ssid, s_target.ssid) != 0) {
        return;                             /* the network left before this one */
    }
    s_attempts++;
    ESP_LOGW(TAG, "Joining %s failed: %s (reason %u), attempt %d", s_target.ssid, why, (unsigned)m->reason,
             s_attempts);
    if (s_target_new) {
        /* a network someone picked: not saved, back to the saved ones */
        if (!reason_is_auth(m->reason) && s_attempts < ATTEMPTS_PER_NETWORK) {
            esp_wifi_connect();
            s_connect_deadline_us = esp_timer_get_time() + CONNECT_TIMEOUT_US;
            return;
        }
        s_target_new = false;
        char msg[96];
        snprintf(msg, sizeof msg, "Couldn't join %.30s: %s", s_target.ssid, why);
        set_state(WIFI_MGR_IDLE, NULL);
        s_backoff_i = 0;
        auto_begin();
        set_msg("%s", msg);
        return;
    }
    if (!reason_is_auth(m->reason) && s_attempts < ATTEMPTS_PER_NETWORK) {
        esp_wifi_connect();
        s_connect_deadline_us = esp_timer_get_time() + CONNECT_TIMEOUT_US;
        return;
    }
    char msg[96];
    snprintf(msg, sizeof msg, "Couldn't join %.30s: %s", s_target.ssid, why);
    if (s_scan_pending) {
        s_scan_pending = false;
        set_state(WIFI_MGR_IDLE, NULL);
        set_msg("%s", msg);
        do_scan(true);
        return;
    }
    next_candidate(msg);
}

static void on_got_ip(void)
{
    if (s_status.state == WIFI_MGR_OFF) {
        return;
    }
    esp_netif_ip_info_t ip = {0};
    esp_netif_get_ip_info(s_netif, &ip);
    esp_netif_dns_info_t dns = {0};
    esp_netif_get_dns_info(s_netif, ESP_NETIF_DNS_MAIN, &dns);
    wifi_ap_record_t ap = {0};
    bool have_ap = esp_wifi_sta_get_ap_info(&ap) == ESP_OK;

    s_connected_at_us = esp_timer_get_time();
    s_attempts = 0;
    s_backoff_i = 0;
    s_retry_at_us = 0;
    set_state(WIFI_MGR_CONNECTED, s_target.ssid);
    lock();
    snprintf(s_status.ip, sizeof s_status.ip, IPSTR, IP2STR(&ip.ip));
    snprintf(s_status.netmask, sizeof s_status.netmask, IPSTR, IP2STR(&ip.netmask));
    snprintf(s_status.gateway, sizeof s_status.gateway, IPSTR, IP2STR(&ip.gw));
    snprintf(s_status.dns, sizeof s_status.dns, IPSTR, IP2STR(&dns.ip.u_addr.ip4));
    if (have_ap) {
        s_status.rssi = ap.rssi;
        s_status.channel = ap.primary;
        snprintf(s_status.security, sizeof s_status.security, "%s", auth_name(ap.authmode));
    }
    unlock();
    set_msg("");
    ESP_LOGI(TAG, "Connected to %s, IP " IPSTR ", RSSI %d", s_target.ssid, IP2STR(&ip.ip), have_ap ? ap.rssi : 0);
    xEventGroupSetBits(s_eg, BIT_CONNECTED);

    /* worked: it goes to the front of the saved list (with the password that worked) */
    int at = saved_find(s_target.ssid);
    if (at != 0 || s_target_new || strcmp(s_saved[0].pass, s_target.pass) != 0 ||
        s_saved[0].hidden != s_target.hidden) {
        saved_promote(&s_target);
    }
    s_target_new = false;
    if (s_scan_pending) {
        s_scan_pending = false;
        do_scan(false);
    }
}

static void handle(msg_t *m)
{
    switch ((msg_type_t)m->type) {
    case M_ENABLE:
        if (s_status.enabled && s_started) {
            break;
        }
        save_enabled(true);
        set_state(WIFI_MGR_IDLE, NULL);
        s_backoff_i = 0;
        if (!s_started) {
            set_msg("Turning Wi-Fi on...");
            esp_err_t err = esp_wifi_start();
            if (err != ESP_OK) {
                set_msg("Wi-Fi didn't start (%s)", esp_err_to_name(err));
            }
        } else {
            auto_begin();
        }
        break;
    case M_DISABLE:
        save_enabled(false);
        s_pending_valid = false;
        s_scan_pending = false;
        s_retry_at_us = 0;
        set_state(WIFI_MGR_OFF, NULL);
        if (s_started) {
            esp_wifi_disconnect();
            esp_wifi_stop();
            s_started = false;
        }
        s_scan_running = false;
        lock();
        s_status.scanning = false;
        s_n_scan = 0;
        s_status.scan_gen++;
        unlock();
        set_msg("Wi-Fi is off");
        break;
    case M_SCAN:
        if (!s_status.enabled || !s_started) {
            break;
        }
        if (s_scan_running) {
            break;
        }
        if (s_status.state == WIFI_MGR_CONNECTING) {
            s_scan_pending = true;          /* after this join, win or lose */
        } else {
            do_scan(false);
        }
        break;
    case M_CONNECT: {
        saved_rec_t rec = {0};
        memcpy(rec.ssid, m->ssid, sizeof rec.ssid);
        rec.hidden = m->hidden;
        int at = saved_find(rec.ssid);
        if (m->has_pass) {
            memcpy(rec.pass, m->pass, sizeof rec.pass);
        } else if (at >= 0) {
            memcpy(rec.pass, s_saved[at].pass, sizeof rec.pass);
            rec.hidden = rec.hidden || s_saved[at].hidden;
        }
        s_target_new = true;
        s_n_cand = s_cand_i = 0;
        s_backoff_i = 0;
        if (!s_status.enabled || !s_started) {
            s_pending = rec;
            s_pending_valid = true;
            s_pending_deadline_us = 0;
            if (!s_status.enabled) {
                save_enabled(true);
            }
            if (!s_started) {
                esp_wifi_start();
            }
        } else if (s_status.state == WIFI_MGR_CONNECTED || s_status.state == WIFI_MGR_CONNECTING) {
            s_pending = rec;
            s_pending_valid = true;
            s_pending_deadline_us = esp_timer_get_time() + SWITCH_TIMEOUT_US;
            set_msg("Joining %s...", rec.ssid);
            esp_wifi_disconnect();
        } else {
            s_attempts = 0;
            start_connect(&rec);
        }
        memset(&rec, 0, sizeof rec);
        break;
    }
    case M_FORGET: {
        bool current = strcmp(m->ssid, s_target.ssid) == 0 &&
                       (s_status.state == WIFI_MGR_CONNECTED || s_status.state == WIFI_MGR_CONNECTING);
        if (saved_remove(m->ssid)) {
            ESP_LOGI(TAG, "Forgot %s", m->ssid);
            lock();
            for (size_t i = 0; i < s_n_scan; i++) {
                if (strcmp(s_scan[i].ssid, m->ssid) == 0) {
                    s_scan[i].saved = false;
                }
            }
            s_status.scan_gen++;
            unlock();
        }
        if (current) {
            set_state(WIFI_MGR_IDLE, NULL);
            memset(&s_target, 0, sizeof s_target);
            esp_wifi_disconnect();
            s_backoff_i = 0;
            retry_later(SCAN_RETRY_US / 5);
            if (s_n_saved == 0) {
                set_msg("No saved networks: pick one below");
            } else {
                set_msg("Forgot %s", m->ssid);
            }
        }
        break;
    }
    case M_STA_START:
        s_started = true;
        {
            uint8_t mac[6] = {0};
            if (esp_wifi_get_mac(WIFI_IF_STA, mac) == ESP_OK) {
                lock();
                snprintf(s_status.mac, sizeof s_status.mac, "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1],
                         mac[2], mac[3], mac[4], mac[5]);
                unlock();
            }
        }
        if (!s_status.enabled) {
            break;
        }
        if (s_pending_valid) {
            s_pending_valid = false;
            saved_rec_t p = s_pending;
            memset(&s_pending, 0, sizeof s_pending);
            s_attempts = 0;
            start_connect(&p);
        } else {
            auto_begin();
        }
        break;
    case M_SCAN_DONE:
        on_scan_done();
        break;
    case M_DISCONNECTED:
        on_disconnected(m);
        break;
    case M_GOT_IP:
        on_got_ip();
        break;
    case M_LOST_IP:
        xEventGroupClearBits(s_eg, BIT_CONNECTED);
        lock();
        s_status.ip[0] = '\0';
        unlock();
        break;
    }
    memset(m->pass, 0, sizeof m->pass);
}

/* timers: a join that hangs, a switch whose "left" never came, a retry that is due */
static void tick(void)
{
    int64_t now = esp_timer_get_time();
    if (s_pending_valid && s_pending_deadline_us && now > s_pending_deadline_us) {
        s_pending_valid = false;
        saved_rec_t p = s_pending;
        memset(&s_pending, 0, sizeof s_pending);
        s_attempts = 0;
        start_connect(&p);
        return;
    }
    if (s_status.state == WIFI_MGR_CONNECTING && now > s_connect_deadline_us) {
        ESP_LOGW(TAG, "Joining %s: no answer in %lld s", s_target.ssid, CONNECT_TIMEOUT_US / 1000000LL);
        esp_wifi_disconnect();
        msg_t m = {.type = M_DISCONNECTED, .reason = WIFI_REASON_CONNECTION_FAIL};
        memcpy(m.ssid, s_target.ssid, sizeof m.ssid);
        s_attempts = ATTEMPTS_PER_NETWORK;          /* no second try on this one */
        on_disconnected(&m);
        return;
    }
    if (s_retry_at_us && now >= s_retry_at_us && s_status.state == WIFI_MGR_IDLE && s_status.enabled) {
        s_retry_at_us = 0;
        if (s_n_saved > 0) {
            set_msg("Looking for saved networks...");
            if (!s_scan_running) {
                do_scan(true);
            } else {
                s_scan_for_auto = true;
            }
        }
    }
    lock();
    s_status.connected_s = s_status.state == WIFI_MGR_CONNECTED
                               ? (uint32_t)((now - s_connected_at_us) / 1000000LL)
                               : 0;
    unlock();
    if (s_status.state == WIFI_MGR_CONNECTED) {
        static int64_t last_rssi_us;
        if (now - last_rssi_us > 5000000LL) {
            last_rssi_us = now;
            wifi_ap_record_t ap;
            if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
                lock();
                s_status.rssi = ap.rssi;
                unlock();
            }
        }
    }
}

static void manager_task(void *arg)
{
    (void)arg;
    msg_t m;
    while (1) {
        if (xQueueReceive(s_q, &m, pdMS_TO_TICKS(1000)) == pdTRUE) {
            handle(&m);
        }
        tick();
    }
}

static void post(const msg_t *m)
{
    if (s_q == NULL || xQueueSend(s_q, m, pdMS_TO_TICKS(100)) != pdTRUE) {
        ESP_LOGW(TAG, "Request %u dropped", (unsigned)m->type);
    }
}

static void event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    msg_t m = {0};
    if (base == WIFI_EVENT) {
        switch (id) {
        case WIFI_EVENT_STA_START:
            m.type = M_STA_START;
            break;
        case WIFI_EVENT_SCAN_DONE:
            m.type = M_SCAN_DONE;
            break;
        case WIFI_EVENT_STA_DISCONNECTED: {
            const wifi_event_sta_disconnected_t *d = data;
            m.type = M_DISCONNECTED;
            m.reason = d->reason;
            size_t len = d->ssid_len < 32 ? d->ssid_len : 32;
            memcpy(m.ssid, d->ssid, len);
            break;
        }
        default:
            return;
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        m.type = M_GOT_IP;
    } else if (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP) {
        m.type = M_LOST_IP;
    } else {
        return;
    }
    post(&m);
}

/* ---- the API ---- */

esp_err_t wifi_manager_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_eg = xEventGroupCreate();
    s_q = xQueueCreate(12, sizeof(msg_t));
    if (!s_lock || !s_eg || !s_q) {
        return ESP_ERR_NO_MEM;
    }
    bool enabled;
    nvs_load(&enabled);
    s_status.enabled = enabled;
    s_status.state = enabled ? WIFI_MGR_IDLE : WIFI_MGR_OFF;
    snprintf(s_status.hostname, sizeof s_status.hostname, "%s", CONFIG_PIGALARM_WIFI_HOSTNAME);
    ESP_LOGI(TAG, "Wi-Fi %s, %u saved network%s", enabled ? "on" : "off", (unsigned)s_n_saved,
             s_n_saved == 1 ? "" : "s");

    esp_err_t err = esp_netif_init();
    if (err != ESP_OK) {
        return err;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    s_netif = esp_netif_create_default_wifi_sta();
    if (s_netif) {
        esp_netif_set_hostname(s_netif, CONFIG_PIGALARM_WIFI_HOSTNAME);
    }

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_init: %s (is the C6 co-processor up?)", esp_err_to_name(err));
        set_state(WIFI_MGR_IDLE, NULL);
        set_msg("Wi-Fi radio not responding (%s)", esp_err_to_name(err));
        return err;
    }
    esp_wifi_set_storage(WIFI_STORAGE_RAM);     /* our list lives in our NVS, not the driver's */
    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &event_handler, NULL, NULL);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &event_handler, NULL, NULL);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_LOST_IP, &event_handler, NULL, NULL);
    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_set_mode: %s", esp_err_to_name(err));
        return err;
    }

    if (xTaskCreate(manager_task, "wifi_mgr", 4096, NULL, 4, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    if (enabled) {
        msg_t m = {.type = M_ENABLE};
        post(&m);
    } else {
        set_msg("Wi-Fi is off");
    }
    return ESP_OK;
}

bool wifi_manager_is_connected(void)
{
    return s_eg != NULL && (xEventGroupGetBits(s_eg) & BIT_CONNECTED) != 0;
}

esp_err_t wifi_manager_wait_connected(uint32_t timeout_ms)
{
    if (s_eg == NULL) {
        vTaskDelay(pdMS_TO_TICKS(timeout_ms == UINT32_MAX ? 1000 : timeout_ms));
        return ESP_ERR_TIMEOUT;
    }
    TickType_t t = timeout_ms == UINT32_MAX ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms);
    EventBits_t b = xEventGroupWaitBits(s_eg, BIT_CONNECTED, pdFALSE, pdTRUE, t);
    return (b & BIT_CONNECTED) ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t wifi_manager_set_enabled(bool on)
{
    msg_t m = {.type = on ? M_ENABLE : M_DISABLE};
    post(&m);
    return s_q ? ESP_OK : ESP_ERR_INVALID_STATE;
}

bool wifi_manager_is_enabled(void)
{
    if (s_lock == NULL) {
        return false;
    }
    lock();
    bool on = s_status.enabled;
    unlock();
    return on;
}

esp_err_t wifi_manager_scan(void)
{
    msg_t m = {.type = M_SCAN};
    post(&m);
    return s_q ? ESP_OK : ESP_ERR_INVALID_STATE;
}

size_t wifi_manager_get_scan(wifi_mgr_ap_t *out, size_t max)
{
    if (s_lock == NULL) {
        return 0;
    }
    lock();
    size_t n = s_n_scan < max ? s_n_scan : max;
    memcpy(out, s_scan, n * sizeof(wifi_mgr_ap_t));
    unlock();
    return n;
}

size_t wifi_manager_get_saved(wifi_mgr_saved_t *out, size_t max)
{
    if (s_lock == NULL) {
        return 0;
    }
    lock();
    size_t n = s_n_saved < max ? s_n_saved : max;
    for (size_t i = 0; i < n; i++) {
        memcpy(out[i].ssid, s_saved[i].ssid, sizeof out[i].ssid);
        out[i].hidden = s_saved[i].hidden != 0;
        out[i].has_password = s_saved[i].pass[0] != '\0';
    }
    unlock();
    return n;
}

esp_err_t wifi_manager_connect(const char *ssid, const char *password, bool hidden)
{
    if (ssid == NULL || ssid[0] == '\0' || strlen(ssid) > 32 || (password && strlen(password) > 64)) {
        return ESP_ERR_INVALID_ARG;
    }
    msg_t m = {.type = M_CONNECT, .hidden = hidden, .has_pass = password != NULL};
    snprintf(m.ssid, sizeof m.ssid, "%s", ssid);
    if (password) {
        snprintf(m.pass, sizeof m.pass, "%s", password);
    }
    post(&m);
    memset(m.pass, 0, sizeof m.pass);
    return s_q ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t wifi_manager_forget(const char *ssid)
{
    if (ssid == NULL || ssid[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    msg_t m = {.type = M_FORGET};
    snprintf(m.ssid, sizeof m.ssid, "%s", ssid);
    post(&m);
    return s_q ? ESP_OK : ESP_ERR_INVALID_STATE;
}

void wifi_manager_get_status(wifi_mgr_status_t *out)
{
    if (s_lock == NULL) {
        memset(out, 0, sizeof *out);
        return;
    }
    lock();
    *out = s_status;
    unlock();
}
