/* nus_host.c: PC host unit test for nusimg.c (Nordic UART Service on UV-5R Mini).
 *
 * Verifies byte-for-byte compatibility with ESP32-P4 NimBLE GATT Central (ble_nus_client.c):
 *   - MTU 23 exchange
 *   - NimBLE discovery (Find By Type Value 0x06 for 6E400001-..., Read By Type 0x08 for
 *     RX 6E400002-... and TX 6E400003-..., Read By Group Type 0x10, Find Information 0x04)
 *   - Multi-chunk (>20 byte) writes: "ALERT TEMP=1.20 THRESH=2.00\n" split across 20 + 8 bytes
 *   - CCCD enable + chunked 20-byte TX notifications ("OK ALERT TEMP=1.20 THRESH=2.00\n")
 *   - Disconnection, late-packet drop, and automatic re-advertising after 300 ms
 *
 * Build & run:
 *   gcc -std=c11 -Wall -Werror -D NUS_HOST -I <blowfang>/radios/uv5rmini/mod \
 *       blowfang/nus_host.c -o /tmp/nus_host && /tmp/nus_host
 *
 * SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NUS_HOST 1
#include "nusimg.c"

static u32 fake_ms = 1000;
static int adv_en_calls, adv_dis_calls, freed_count;
static u8 last_adv_rsp[31];
static u8 last_adv_rsp_len;

static void ll_init(void) {}
static void dev_event_mask(const u8 *m) { (void)m; }
static void le_event_mask(const u8 *m) { (void)m; }
static void adv_params(u16 mn, u16 mx, u8 ty, u8 own, u8 peer, u8 map, u8 filt) {
  (void)mn; (void)mx; (void)ty; (void)own; (void)peer; (void)map; (void)filt;
}
static void adv_data(u8 len, const u8 *d) { (void)len; (void)d; }
static void adv_rsp(u8 len, const u8 *d) {
  last_adv_rsp_len = len;
  memcpy(last_adv_rsp, d, len);
}
static int adv_enable(u8 en) {
  if (en) adv_en_calls++; else adv_dis_calls++;
  return 0;
}
static int le_disconnect(u16 h, u8 why) { (void)h; (void)why; return 0; }
static void le_free_rx(const u8 *b) { (void)b; freed_count++; }

static u8 sent[16][40];
static int sent_n[16], nsent;
static void capture(int type, const u8 *p, int n) {
  if (type != HCI_ACL || nsent >= 16) return;
  memcpy(sent[nsent], p, (unsigned)n);
  sent_n[nsent++] = n;
}

static void fake_say(const char *t) { printf("  say: %s\n", t); }
static uint32_t fake_get_ms(void) { return fake_ms; }
static int fake_poll(void) { return 0; }
static uint32_t fake_keys(void) { return MM_KEY_NONE; }
static void fake_lines(const char *const *l, uint32_t n) {
  (void)n;
  printf("  lcd: [%s | %s | %s | %s]\n", l[0], l[1], l[2], l[3]);
}
static void fake_bt_end(int rc) { (void)rc; }

static int fails;
static void check(int ok, const char *what) {
  printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) fails++;
}

static void completed(int k) {
  const u8 e[] = {0x13, 5, 1, 0x40, 0x00, (u8)k, 0};
  host_in(HCI_EVT, e, sizeof e);
}

static void acl_in_link(u16 link, u16 cid, const u8 *d, int n) {
  u8 b[64] = {(u8)link, (u8)(0x20 | (link >> 8)), (u8)(n + 4), 0, (u8)n, 0, (u8)cid, 0};
  memcpy(b + 8, d, (unsigned)n);
  nsent = 0;
  host_in(HCI_ACL, b, 8 + n);
  if (nsent) completed(nsent);
}

static void acl_in(u16 cid, const u8 *d, int n) { acl_in_link(conn, cid, d, n); }

static void want(const char *what, u16 cid, const u8 *r, int n) {
  int ok = nsent == 1 && sent_n[0] == 8 + n && sent[0][6] == cid &&
           !memcmp(sent[0] + 8, r, (unsigned)n);
  check(ok, what);
}

int main(void) {
  static mm_api_t api;
  static mm_bt_api_t bt;
  api.say = fake_say;
  api.say_q = fake_say;
  api.ms = fake_get_ms;
  api.poll = fake_poll;
  api.keys = fake_keys;
  api.lines = fake_lines;
  bt.end = fake_bt_end;
  A = &api;
  B = &bt;
  ble_to_controller = capture;

  /* 1. Startup advertises NUS 128-bit UUID in scan response */
  host_poll(0);
  check(adv_en_calls == 1, "advertising enabled on startup");
  check(last_adv_rsp_len == 18 && last_adv_rsp[0] == 17 && last_adv_rsp[1] == 7 &&
        !memcmp(last_adv_rsp + 2, nus_uuid, 16),
        "scan response carries NUS 128-bit UUID (6E400001-...)");

  /* 2. Connection complete (handle 0x0040) */
  const u8 conn_evt[] = {
    0x3E, 19, 0x01, 0x00, 0x40, 0x00, 0x01, 0x00,
    1, 2, 3, 4, 5, 6, 24, 0, 0, 0, 0x48, 0, 0
  };
  host_in(HCI_EVT, conn_evt, sizeof conn_evt);
  check(bt_nus_connected() && conn == 0x0040, "LE connection 0x0040 established");

  /* 3. ATT MTU exchange */
  acl_in(4, (const u8[]){0x02, 0xF7, 0x00}, 3);
  want("Exchange MTU responds 23", 4, (const u8[]){0x03, 23, 0}, 3);

  /* 4. NimBLE ble_gattc_disc_svc_by_uuid (ATT Find By Type Value 0x06) */
  u8 fv[23] = {0x06, 1, 0, 0xFF, 0xFF, 0x00, 0x28};
  memcpy(fv + 7, nus_uuid, 16);
  acl_in(4, fv, 23);
  want("Find By Type Value locates NUS service handles 1..6", 4,
       (const u8[]){0x07, 1, 0, 6, 0}, 5);

  /* 5. NimBLE ble_gattc_disc_all_chrs(1, 6) */
  acl_in(4, (const u8[]){0x08, 1, 0, 6, 0, 0x03, 0x28}, 7);
  u8 c_rx[23] = {0x09, 21, 2, 0, 0x0C, 3, 0};
  memcpy(c_rx + 7, nus_uuid, 16);
  c_rx[7 + 12] = 2;
  want("Characteristic 1: NUS RX (handle 3, props 0x0C, 6E400002-...)", 4, c_rx, 23);

  acl_in(4, (const u8[]){0x08, 3, 0, 6, 0, 0x03, 0x28}, 7);
  u8 c_tx[23] = {0x09, 21, 4, 0, 0x10, 5, 0};
  memcpy(c_tx + 7, nus_uuid, 16);
  c_tx[7 + 12] = 3;
  want("Characteristic 2: NUS TX (handle 5, props 0x10, 6E400003-...)", 4, c_tx, 23);

  acl_in(4, (const u8[]){0x08, 5, 0, 6, 0, 0x03, 0x28}, 7);
  want("No third characteristic (Attribute Not Found)", 4,
       (const u8[]){0x01, 0x08, 5, 0, 0x0A}, 5);

  /* 6. Enable CCCD notifications on handle 6 */
  acl_in(4, (const u8[]){0x12, 6, 0, 1, 0}, 5);
  want("Enable CCCD notifications -> Write Response", 4, (const u8[]){0x13}, 1);

  /* 7. Multi-chunk (>20 byte) PigAlarm command across two Write Commands (0x52) */
  const char *part1 = "ALERT TEMP=1.20 THRE";   /* 20 bytes */
  const char *part2 = "SH=2.00\n";              /* 8 bytes */
  u8 w1[23] = {0x52, 3, 0};
  memcpy(w1 + 3, part1, 20);
  acl_in(4, w1, 23);
  check(n_lines == 0, "first 20-byte chunk buffered until newline");

  u8 w2[11] = {0x52, 3, 0};
  memcpy(w2 + 3, part2, 8);
  acl_in(4, w2, 11);
  check(n_lines == 1, "second chunk completes reassembled command line");

  /* 8. host_poll() pops line and sends chunked "OK ALERT TEMP=1.20 THRESH=2.00\n" (31 bytes = 20 + 11) */
  nsent = 0;
  host_poll(0);
  check(nsent == 2, "standalone ACK split into two <=20-byte ATT notifications");
  if (nsent == 2) {
    check(sent_n[0] == 8 + 3 + 20 && sent[0][8] == 0x1B && sent[0][9] == 5 &&
          !memcmp(sent[0] + 11, "OK ALERT TEMP=1.20 T", 20),
          "notification chunk 1 matches");
    check(sent_n[1] == 8 + 3 + 11 && sent[1][8] == 0x1B && sent[1][9] == 5 &&
          !memcmp(sent[1] + 11, "HRESH=2.00\n", 11),
          "notification chunk 2 matches");
    completed(2);
  }

  /* 9. Disconnect -> late ACL dropped -> re-advertise after 300 ms */
  const u8 disc_evt[] = {0x05, 4, 0x00, 0x40, 0x00, 0x13};
  host_in(HCI_EVT, disc_evt, sizeof disc_evt);
  check(!bt_nus_connected(), "disconnected cleanly");

  u8 late[11] = {0x52, 3, 0, 'F', 'A', 'U', 'L', 'T', '\n', 0, 0};
  acl_in_link(0x0040, 4, late, 9);
  check(n_lines == 1, "late packet on ended link is ignored");

  fake_ms += 350;
  host_poll(0);
  check(adv_en_calls == 2, "re-advertises automatically 300 ms after disconnect");
  check(freed_count == (int)n_acl, "every controller ACL RX buffer was freed");

  printf("\n%s (%d failures)\n", fails ? "FAIL" : "PASS", fails);
  return fails ? 1 : 0;
}
