/* The screen mirror: see screen_mirror.h.

   How the screen gets out: LVGL sends LV_EVENT_FLUSH_START before each rendered area goes to the
   panel; the area's pixels are then in the display's active draw buffer. A display event callback
   copies them into a shadow frame in PSRAM (720 x 1280 RGB565, 1.8 MB) and stamps the 40 x 40
   tiles whose pixels actually changed with a sequence number (LVGL redraws everything invalidated,
   and the dashboard re-sets its labels every second, so most flushes change nothing). The page asks for the tiles newer than the last
   sequence it saw, so an unchanged screen costs a 22-byte answer.

   Cost when nobody watches: nothing is copied. Capture starts on the first request (the whole
   screen is invalidated once so the shadow fills) and stops 30 s after the last one.

   Touches: the page posts "d|m|u X Y" lines; they queue for a second LVGL pointer input device,
   so a remote tap is an ordinary touch (it wakes the screen saver like a finger would).

   The web server runs below the alarm's tasks (priority 3, alert dispatch is 5) and never takes
   the display lock: everything that touches LVGL objects runs in an LVGL timer. */
#include "screen_mirror.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bsp/esp-bsp.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "lvgl.h"
#include "mbedtls/base64.h"
#include "mirror_codec.h"
#include "nvs.h"
#include "sdkconfig.h"

static const char *TAG = "screen_mirror";

#define NVS_NS "mirror"
#define TILE 40
#define IDLE_STOP_US (30LL * 1000 * 1000)
#define STUCK_PRESS_US (3LL * 1000 * 1000)
#define CHUNK_BYTES (16 * 1024)
#define INPUT_BODY_MAX 1024

typedef struct {
    int16_t x, y;
    uint8_t pressed;
} touch_ev_t;

static SemaphoreHandle_t s_lock;          /* shadow frame, tile stamps, password */
static bool s_enabled;
static char s_pass[SCREEN_MIRROR_PASS_MAX + 1];

static mirror_grid_t s_grid;
static uint16_t *s_shadow;                /* PSRAM, w * h pixels */
static uint32_t *s_tile_seq;
static uint32_t s_seq = 1;
static uint32_t s_boot;

static lv_display_t *s_disp;
static bool s_capturing;                  /* LVGL task only */
static volatile bool s_want_capture;      /* set by the server: a viewer arrived */
static volatile int64_t s_last_req_us;
static volatile uint32_t s_requests;

static QueueHandle_t s_touch_q;
static lv_indev_t *s_indev;
static touch_ev_t s_touch_last;
static int64_t s_touch_last_us;

static httpd_handle_t s_httpd;
static uint8_t *s_chunk;                  /* the server's own: it serves one request at a time */
static uint16_t s_tilebuf[TILE * TILE];

extern const char mirror_page_start[] asm("_binary_mirror_page_html_start");
extern const char mirror_page_end[] asm("_binary_mirror_page_html_end");

/* ---------------------------------------------------------------- settings */

static void load_settings(void)
{
    s_enabled = CONFIG_PIGALARM_MIRROR_DEFAULT_ON;
    s_pass[0] = '\0';
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return;                           /* never saved: the defaults */
    }
    uint8_t on;
    if (nvs_get_u8(h, "on", &on) == ESP_OK) {
        s_enabled = on != 0;
    }
    size_t len = sizeof s_pass;
    if (nvs_get_str(h, "pass", s_pass, &len) != ESP_OK) {
        s_pass[0] = '\0';
    }
    nvs_close(h);
}

static esp_err_t save_u8(const char *key, uint8_t v)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, key, v);
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    return err;
}

static esp_err_t save_str(const char *key, const char *v)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_str(h, key, v);
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    return err;
}

bool screen_mirror_enabled(void)
{
    return s_enabled;
}

bool screen_mirror_has_password(void)
{
    return s_pass[0] != '\0';
}

static esp_err_t ensure_shadow(void)
{
    if (s_shadow) {
        return ESP_OK;
    }
    uint16_t *fb = heap_caps_calloc((size_t)s_grid.w * s_grid.h, sizeof(uint16_t),
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint32_t *ts = heap_caps_calloc(mirror_grid_count(&s_grid), sizeof(uint32_t), MALLOC_CAP_SPIRAM);
    uint8_t *chunk = heap_caps_malloc(CHUNK_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!fb || !ts || !chunk) {
        heap_caps_free(fb);
        heap_caps_free(ts);
        heap_caps_free(chunk);
        ESP_LOGE(TAG, "no PSRAM for the shadow frame (%u bytes)", (unsigned)(s_grid.w * s_grid.h * 2u));
        return ESP_ERR_NO_MEM;
    }
    for (unsigned t = 0; t < mirror_grid_count(&s_grid); t++) {
        ts[t] = 1;                        /* a first viewer (since=0) gets every tile */
    }
    s_tile_seq = ts;
    s_chunk = chunk;
    s_shadow = fb;                        /* last: the flush hook checks it */
    return ESP_OK;
}

static esp_err_t start_server(void);

esp_err_t screen_mirror_set_enabled(bool on)
{
    esp_err_t err = ESP_OK;
    if (on) {
        if (s_grid.w == 0) {
            return ESP_ERR_INVALID_STATE; /* before screen_mirror_start */
        }
        err = ensure_shadow();
        if (err == ESP_OK) {
            err = start_server();
        }
        if (err != ESP_OK) {
            return err;
        }
    }
    s_enabled = on;
    err = save_u8("on", on ? 1 : 0);
    ESP_LOGI(TAG, "mirror %s (saved: %s)", on ? "on" : "off", esp_err_to_name(err));
    return err;
}

esp_err_t screen_mirror_set_password(const char *pass)
{
    size_t n = strlen(pass);
    if (n > SCREEN_MIRROR_PASS_MAX) {
        return ESP_ERR_INVALID_SIZE;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(s_pass, pass, n + 1);
    xSemaphoreGive(s_lock);
    esp_err_t err = save_str("pass", pass);
    ESP_LOGI(TAG, "password %s (saved: %s)", n ? "set" : "cleared", esp_err_to_name(err));
    return err;
}

void screen_mirror_url(char *buf, size_t n)
{
    buf[0] = '\0';
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip;
    if (sta && esp_netif_get_ip_info(sta, &ip) == ESP_OK && ip.ip.addr != 0) {
        if (CONFIG_PIGALARM_MIRROR_PORT == 80) {
            snprintf(buf, n, "http://" IPSTR "/", IP2STR(&ip.ip));
        } else {
            snprintf(buf, n, "http://" IPSTR ":%d/", IP2STR(&ip.ip), CONFIG_PIGALARM_MIRROR_PORT);
        }
    }
}

void screen_mirror_log_status(void)
{
    char url[40];
    screen_mirror_url(url, sizeof url);
    int64_t ago = s_last_req_us ? (esp_timer_get_time() - s_last_req_us) / 1000000 : -1;
    ESP_LOGI(TAG, "mirror: %s, password %s, %s, capture %s, requests=%lu, last %s%llds ago",
             s_enabled ? "on" : "off", s_pass[0] ? "set" : "none", url[0] ? url : "no Wi-Fi address",
             s_capturing ? "running" : "idle", (unsigned long)s_requests, ago < 0 ? "never, " : "",
             (long long)(ago < 0 ? 0 : ago));
}

void screen_mirror_console(const char *args)
{
    while (*args == ' ') {
        args++;
    }
    if (strcmp(args, "on") == 0) {
        screen_mirror_set_enabled(true);
    } else if (strcmp(args, "off") == 0) {
        screen_mirror_set_enabled(false);
    } else if (strncmp(args, "pass ", 5) == 0 && args[5]) {
        if (screen_mirror_set_password(args + 5) != ESP_OK) {
            ESP_LOGW(TAG, "pig mirror pass: at most %d characters", SCREEN_MIRROR_PASS_MAX);
        }
    } else if (strcmp(args, "nopass") == 0) {
        screen_mirror_set_password("");
    } else if (args[0]) {
        ESP_LOGW(TAG, "pig mirror [on|off|pass WORD|nopass]");
        return;
    }
    screen_mirror_log_status();
}

/* ---------------------------------------------------------------- capture (LVGL task) */

static void on_flush_start(lv_event_t *e)
{
    if (!s_capturing || !s_shadow) {
        return;
    }
    const lv_area_t *a = lv_event_get_param(e);
    lv_display_t *d = lv_event_get_target(e);
    lv_draw_buf_t *buf = lv_display_get_buf_active(d);
    if (!a || !buf || !buf->data || lv_display_get_color_format(d) != LV_COLOR_FORMAT_RGB565) {
        return;
    }
    int area_local = lv_display_get_render_mode(d) == LV_DISPLAY_RENDER_MODE_PARTIAL;
    int32_t x1 = a->x1, y1 = a->y1, x2 = a->x2, y2 = a->y2;
    /* the buffer holds the area as given; clip only what lands outside the shadow */
    int32_t cx1 = x1 < 0 ? 0 : x1, cy1 = y1 < 0 ? 0 : y1;
    int32_t cx2 = x2 >= s_grid.w ? s_grid.w - 1 : x2, cy2 = y2 >= s_grid.h ? s_grid.h - 1 : y2;
    if (cx1 > cx2 || cy1 > cy2) {
        return;
    }
    const uint8_t *src = buf->data;
    if (area_local) {
        src += (size_t)(cy1 - y1) * buf->header.stride + (size_t)(cx1 - x1) * 2u;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    /* only tiles whose pixels changed: most flushes repeat what's there (labels re-set each second) */
    if (mirror_copy_area_diff(s_shadow, &s_grid, s_tile_seq, s_seq + 1, src, buf->header.stride, area_local,
                              cx1, cy1, cx2, cy2)) {
        s_seq++;
    }
    xSemaphoreGive(s_lock);
}

/* every 200 ms in the LVGL task: start or stop capture, release a press the page lost */
static void mirror_tick(lv_timer_t *t)
{
    (void)t;
    int64_t now = esp_timer_get_time();
    if (s_want_capture && s_enabled && s_shadow) {
        s_want_capture = false;
        if (!s_capturing) {
            s_capturing = true;
            lv_obj_invalidate(lv_display_get_screen_active(s_disp));   /* fill the shadow */
            ESP_LOGI(TAG, "viewer connected: capture on");
        }
    }
    if (s_capturing && (!s_enabled || now - s_last_req_us > IDLE_STOP_US)) {
        s_capturing = false;
        ESP_LOGI(TAG, "no viewer for 30 s: capture off");
    }
}

static void touch_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    touch_ev_t ev;
    int64_t now = esp_timer_get_time();
    if (s_touch_q && xQueueReceive(s_touch_q, &ev, 0) == pdTRUE) {
        s_touch_last = ev;
        s_touch_last_us = now;
    } else if (s_touch_last.pressed && now - s_touch_last_us > STUCK_PRESS_US) {
        s_touch_last.pressed = 0;         /* the page went away mid-drag */
    }
    data->point.x = s_touch_last.x;
    data->point.y = s_touch_last.y;
    data->state = s_touch_last.pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    data->continue_reading = s_touch_q && uxQueueMessagesWaiting(s_touch_q) > 0;
}

/* ---------------------------------------------------------------- web server */

static bool authorized(httpd_req_t *req)
{
    char want[SCREEN_MIRROR_PASS_MAX + 1];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(want, s_pass, sizeof want);
    xSemaphoreGive(s_lock);
    if (!want[0]) {
        return true;
    }
    char hdr[160];
    if (httpd_req_get_hdr_value_str(req, "Authorization", hdr, sizeof hdr) != ESP_OK ||
        strncmp(hdr, "Basic ", 6) != 0) {
        return false;
    }
    unsigned char dec[120];
    size_t olen = 0;
    if (mbedtls_base64_decode(dec, sizeof dec - 1, &olen, (const unsigned char *)hdr + 6, strlen(hdr + 6)) != 0) {
        return false;
    }
    dec[olen] = '\0';
    const char *colon = strchr((const char *)dec, ':');
    if (!colon) {
        return false;
    }
    const char *got = colon + 1;
    size_t gl = strlen(got), wl = strlen(want);
    unsigned diff = (unsigned)(gl ^ wl);
    for (size_t i = 0; i < wl; i++) {
        diff |= (unsigned)(want[i] ^ (i < gl ? got[i] : 0));
    }
    return diff == 0;
}

static esp_err_t deny(httpd_req_t *req)
{
    httpd_resp_set_status(req, "401 Unauthorized");
    httpd_resp_set_hdr(req, "WWW-Authenticate", "Basic realm=\"PigAlarm\"");
    return httpd_resp_sendstr(req, "PigAlarm: password needed");
}

static esp_err_t off(httpd_req_t *req)
{
    httpd_resp_set_status(req, "503 Service Unavailable");
    return httpd_resp_sendstr(req, "PigAlarm: the screen mirror is off (Settings)");
}

static esp_err_t page_get(httpd_req_t *req)
{
    if (!authorized(req)) {
        return deny(req);
    }
    httpd_resp_set_type(req, "text/html");
    /* EMBED_TXTFILES adds a NUL at the end */
    return httpd_resp_send(req, mirror_page_start, mirror_page_end - mirror_page_start - 1);
}

static uint32_t query_u32(const char *q, const char *key)
{
    char v[16];
    if (httpd_query_key_value(q, key, v, sizeof v) != ESP_OK) {
        return 0;
    }
    return (uint32_t)strtoul(v, NULL, 10);
}

static esp_err_t fb_get(httpd_req_t *req)
{
    if (!authorized(req)) {
        return deny(req);
    }
    if (!s_enabled || !s_shadow) {
        return off(req);
    }
    s_requests++;
    s_last_req_us = esp_timer_get_time();
    if (!s_capturing) {
        s_want_capture = true;
    }

    char q[64];
    uint32_t boot = 0, since = 0;
    if (httpd_req_get_url_query_str(req, q, sizeof q) == ESP_OK) {
        boot = query_u32(q, "boot");
        since = query_u32(q, "since");
    }
    if (boot != s_boot) {
        since = 0;                        /* another boot, or a new page: everything */
    }

    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint32_t seq = s_seq;
    xSemaphoreGive(s_lock);
    mirror_put_header(s_chunk, s_boot, seq, &s_grid);
    size_t used = MIRROR_HDR_BYTES;

    const size_t tile_max = MIRROR_TILE_HDR_BYTES + MIRROR_RLE_MAX_BYTES(TILE * TILE);
    for (unsigned t = 0; t < mirror_grid_count(&s_grid); t++) {
        uint16_t x, y, w, h;
        mirror_grid_tile_rect(&s_grid, t, &x, &y, &w, &h);
        bool send = false;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (s_tile_seq[t] > since) {
            send = true;
            for (uint16_t r = 0; r < h; r++) {
                memcpy(s_tilebuf + (size_t)r * w, s_shadow + (size_t)(y + r) * s_grid.w + x, (size_t)w * 2u);
            }
        }
        xSemaphoreGive(s_lock);
        if (!send) {
            continue;
        }
        if (used + tile_max > CHUNK_BYTES) {
            if (httpd_resp_send_chunk(req, (const char *)s_chunk, used) != ESP_OK) {
                return ESP_FAIL;          /* the viewer went away */
            }
            used = 0;
        }
        size_t len = mirror_rle_encode(s_tilebuf, (size_t)w * h, s_chunk + used + MIRROR_TILE_HDR_BYTES,
                                       CHUNK_BYTES - used - MIRROR_TILE_HDR_BYTES);
        mirror_put_tile_header(s_chunk + used, (uint16_t)t, (uint32_t)len);
        used += MIRROR_TILE_HDR_BYTES + len;
    }
    s_chunk[used++] = 0xFF;
    s_chunk[used++] = 0xFF;
    if (httpd_resp_send_chunk(req, (const char *)s_chunk, used) != ESP_OK) {
        return ESP_FAIL;
    }
    return httpd_resp_send_chunk(req, NULL, 0);
}

static esp_err_t input_post(httpd_req_t *req)
{
    if (!authorized(req)) {
        return deny(req);
    }
    if (!s_enabled) {
        return off(req);
    }
    char body[INPUT_BODY_MAX + 1];
    int len = 0;
    while (len < (int)req->content_len && len < INPUT_BODY_MAX) {
        int r = httpd_req_recv(req, body + len, INPUT_BODY_MAX - len);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) {
                continue;
            }
            return ESP_FAIL;
        }
        len += r;
    }
    body[len] = '\0';
    s_last_req_us = esp_timer_get_time();
    char *save = NULL;
    for (char *ln = strtok_r(body, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save)) {
        int pressed;
        int32_t x, y;
        if (mirror_parse_input(ln, s_grid.w, s_grid.h, &pressed, &x, &y)) {
            touch_ev_t ev = {.x = (int16_t)x, .y = (int16_t)y, .pressed = (uint8_t)pressed};
            if (xQueueSend(s_touch_q, &ev, 0) != pdTRUE && !pressed) {
                /* full: an up must not be lost, or the press sticks until STUCK_PRESS_US */
                touch_ev_t drop;
                xQueueReceive(s_touch_q, &drop, 0);
                xQueueSend(s_touch_q, &ev, 0);
            }
        }
    }
    httpd_resp_set_status(req, "204 No Content");
    return httpd_resp_send(req, NULL, 0);
}

static esp_err_t start_server(void)
{
    if (s_httpd) {
        return ESP_OK;
    }
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = CONFIG_PIGALARM_MIRROR_PORT;
    cfg.ctrl_port = 32769;
    cfg.task_priority = 3;                /* below the alarm's dispatch (5) */
    cfg.stack_size = 6144;
    cfg.max_open_sockets = 4;
    cfg.lru_purge_enable = true;
    cfg.max_uri_handlers = 4;
    esp_err_t err = httpd_start(&s_httpd, &cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "web server: %s", esp_err_to_name(err));
        s_httpd = NULL;
        return err;
    }
    const httpd_uri_t uris[] = {
        {.uri = "/", .method = HTTP_GET, .handler = page_get},
        {.uri = "/fb", .method = HTTP_GET, .handler = fb_get},
        {.uri = "/input", .method = HTTP_POST, .handler = input_post},
    };
    for (size_t i = 0; i < sizeof uris / sizeof uris[0]; i++) {
        httpd_register_uri_handler(s_httpd, &uris[i]);
    }
    ESP_LOGI(TAG, "web server on port %d", CONFIG_PIGALARM_MIRROR_PORT);
    return ESP_OK;
}

static void on_got_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    const ip_event_got_ip_t *ev = data;
    ESP_LOGI(TAG, "screen mirror %s at http://" IPSTR "/%s", s_enabled ? "on" : "off (Settings)",
             IP2STR(&ev->ip_info.ip), s_pass[0] ? " (password set)" : "");
}

esp_err_t screen_mirror_start(void)
{
    if (s_lock) {
        return ESP_OK;
    }
    s_lock = xSemaphoreCreateMutex();
    s_touch_q = xQueueCreate(32, sizeof(touch_ev_t));
    if (!s_lock || !s_touch_q) {
        return ESP_ERR_NO_MEM;
    }
    if (!esp_netif_get_handle_from_ifkey("WIFI_STA_DEF")) {
        return ESP_ERR_INVALID_STATE;     /* Wi-Fi never started: no network stack to serve on */
    }
    s_boot = esp_random() | 1u;
    load_settings();

    bsp_display_lock(-1);
    s_disp = lv_display_get_default();
    if (s_disp) {
        mirror_grid_init(&s_grid, (uint16_t)lv_display_get_horizontal_resolution(s_disp),
                         (uint16_t)lv_display_get_vertical_resolution(s_disp), TILE, TILE);
        lv_display_add_event_cb(s_disp, on_flush_start, LV_EVENT_FLUSH_START, NULL);
        s_indev = lv_indev_create();
        lv_indev_set_type(s_indev, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(s_indev, touch_read);
        lv_indev_set_display(s_indev, s_disp);
        lv_timer_create(mirror_tick, 200, NULL);
    }
    bsp_display_unlock();
    if (!s_disp) {
        ESP_LOGE(TAG, "no display");
        return ESP_ERR_INVALID_STATE;
    }

    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_got_ip, NULL, NULL);

    ESP_LOGI(TAG, "screen mirror %s, password %s (pig mirror on|off|pass WORD|nopass)",
             s_enabled ? "on" : "off", s_pass[0] ? "set" : "none");
    if (!s_enabled) {
        return ESP_OK;                    /* nothing allocated or served until it's turned on */
    }
    esp_err_t err = ensure_shadow();
    if (err == ESP_OK) {
        err = start_server();
    }
    return err;
}
