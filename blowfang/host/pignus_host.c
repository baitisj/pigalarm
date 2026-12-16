/* pignus_host.c: PC host test for mini/pignus.c, the UV-5R Mini's PigAlarm relay, against a
 * small model of the image (ms clock, tune, tx_on/tx_off, battery) and of the BK4829's FSK
 * transmitter (the FIFO words between a clear and a send), with the P4's NUS writes coming in
 * through nusimg.c as nus_host.c drives it:
 *
 *   - an ALERT line written over NUS goes out as one over at 1200 baud: the channel checked first, tx_on at
 *     pa 0 (the amplifier off), the packet twice, "PIG ALERT TEMP=1.20 THRESH=2.00", read back
 *     by minilink.h's ml_open, then AG7EW in Morse, tx_off; the P4 gets "TX q=01 ..." and
 *     "TX OK q=01" as notifications;
 *   - a line that is not an alert is answered "ERR NOT RELAYED" and never keys;
 *   - two alerts in a row go out as two overs, in order, sequence 1 and 2;
 *   - a busy channel holds the over and ends it "TX ERR q=.. r=-2" after 15 s; a refused key-up
 *     gives r=-3;
 *   - the heartbeat: "HB ..." lines stay off the air and get no answer; two minutes with no line
 *     from the P4 sends "PIG LOST BT TEMP=.. U=F" (its last values), again 15 minutes on and not
 *     before; the P4's next line sends "PIG LINK OK" first and then its own over.
 *
 * Built again with -D PIG_SELF=2 -D PIG_PA=104 (the bench's transmitter test, no P4): with nobody
 * connected, the module sends its own TEST and then ALERT line, one over each, in order, at pa 104,
 * and no more.
 *
 * Built again with -D PIG_BEAT_TEST=1: the heartbeat on the air (Jeff, 2026-12-15). With the P4
 * linked and writing HB lines every minute, "PIG BEAT TEMP=.. U=F" (its last values) goes out 15 s
 * after the start and then every 5 minutes, an alert in between going out as usual. (The other
 * builds run with PIG_BEAT_MS 0, as they count overs.)
 *
 * Build & run (blowfang checked out beside pigalarm, or give its path):
 *   B=../blowfang/radios/uv5rmini/mod
 *   gcc -std=c11 -Wall -Werror -D_DEFAULT_SOURCE -D NUS_HOST -D MM_NEED_LEVEL=5 -I blowfang -I $B \
 *       blowfang/host/pignus_host.c -o /tmp/pignus_host && /tmp/pignus_host
 * SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#define NUS_HOST 1
#ifndef PIG_BEAT_TEST
#define PIG_BEAT_TEST 0
#endif
#if !PIG_BEAT_TEST && !defined(PIG_BEAT_MS)
#define PIG_BEAT_MS 0u                  /* the other tests count overs: no beats among them */
#endif
#include "../mini/pignus.c"

/* ---- nusimg.c's controller hooks (as nus_host.c) ---- */
static void ll_init(void) {}
static void dev_event_mask(const u8 *m) { (void)m; }
static void le_event_mask(const u8 *m) { (void)m; }
static void adv_params(u16 mn, u16 mx, u8 ty, u8 own, u8 peer, u8 map, u8 filt) {
  (void)mn, (void)mx, (void)ty, (void)own, (void)peer, (void)map, (void)filt;
}
static void adv_data(u8 len, const u8 *d) { (void)len, (void)d; }
static void adv_rsp(u8 len, const u8 *d) { (void)len, (void)d; }
static int adv_enable(u8 en) { (void)en; return 0; }
static int le_disconnect(u16 h, u8 why) { (void)h, (void)why; return 0; }
static void le_free_rx(const u8 *b) { (void)b; }

/* ---- the P4's side: notifications the Mini sends ---- */
static char notes[4096];
static void capture(int type, const u8 *p, int n) {
  if (type != HCI_ACL || n < 11 || p[8] != 0x1B) return;   /* ATT Handle Value Notification */
  size_t k = strlen(notes);
  if (k + (size_t)(n - 11) + 1 < sizeof notes) memcpy(notes + k, p + 11, (size_t)(n - 11)), notes[k + n - 11] = 0;
  const u8 e[] = {0x13, 5, 1, 0x40, 0x00, 1, 0};         /* Number of Completed Packets */
  host_in(HCI_EVT, e, sizeof e);
}

static void att_write(const u8 *d, int n) {
  u8 b[64] = {0x40, 0x20, (u8)(n + 4), 0, (u8)n, 0, 4, 0};
  memcpy(b + 8, d, (unsigned)n);
  host_in(HCI_ACL, b, 8 + n);
}

static void nus_write(const char *s) {                   /* 20-byte chunks to handle 3, as the P4 */
  int n = (int)strlen(s);
  for (int off = 0; off < n; off += 20) {
    u8 w[23] = {0x52, 3, 0};
    int m = n - off > 20 ? 20 : n - off;
    memcpy(w + 3, s + off, (unsigned)m);
    att_write(w, 3 + m);
  }
}

/* ---- the image and the chip ---- */
static uint32_t now_ms_v = 1000;
static int keyed, tx_on_calls, tx_off_calls, tx_on_ret, busy_dbm = -121;
static uint32_t last_pa = 99, tuned_hz;
static uint16_t regs[256];
static uint16_t fifo[64];
static int fifo_n, sending;
static uint8_t pkts[16][ML_LEN];
static int n_pkts, keyed_bad_writes, keyed_rate_bad;
/* Morse: the tone's on and off spans while keyed (ms) */
static int tone_on, n_spans;
static uint32_t tone_t, spans[256][2];

static void say(const char *t) { printf("  say: %s\n", t); }
static uint32_t ms(void) { return now_ms_v; }
static int poll_(void) { return 0; }
static uint32_t keys(void) { return MM_KEY_NONE; }
static void lines(const char *const *l, uint32_t n) { (void)l, (void)n; }
static void bt_end(int rc) { (void)rc; }
static void tune(uint32_t hz, int wide) { (void)wide; tuned_hz = hz; }
static uint32_t rx_hz(void) { return 440850000u; }
static uint32_t batt(void) { return 731; }
static uint32_t ticks(void) { return now_ms_v * 10u; }
static void delay_us(uint32_t us) { (void)us; }

static uint16_t fd_read(uint8_t r) {
  if (r == 0x67) return (uint16_t)((busy_dbm + 174) << 1);
  if (r == 0x0C) return (uint16_t)(sending ? 1 : 0);      /* a send ends at once */
  return regs[r];
}

static int fd_write(uint8_t r, uint16_t v) {
  if (keyed && !((r >= 0x58 && r <= 0x5F) || r == 0x70 || r == 0x71 || r == 0x72 || r == 0x02 || r == 0x3F))
    keyed_bad_writes++;
  regs[r] = v;
  if (r == 0x5F && fifo_n < 64) fifo[fifo_n++] = v;
  if (r == 0x59) {
    if (v & 0x8000) fifo_n = 0;
    if ((v & 0x0800) && keyed && n_pkts < 16) {
      uint8_t raw[128];
      for (int i = 0; i < fifo_n; i++) raw[2 * i] = (uint8_t)fifo[i], raw[2 * i + 1] = (uint8_t)(fifo[i] >> 8);
      if (regs[0x72] != 0x3065 || regs[0x70] != 0x00C0) keyed_rate_bad++;   /* 1200 baud, gain 0x40 (~3 kHz) */
      if (fifo_n == ML_AIR / 2) memcpy(pkts[n_pkts++], raw + ML_PRE + 4, ML_LEN);
      else n_pkts += 100;                                  /* a wrong length: fails below */
      sending = 1;
    } else if (!(v & 0x0800)) {
      sending = 0;
    }
  }
  if (r == 0x70 && keyed) {
    int on = (v & 0x8000) != 0;
    if (on != tone_on && n_spans < 256 && regs[0x58] == 0) {   /* the tone, not the modem's gain */
      if (tone_t) spans[n_spans][0] = (uint32_t)tone_on, spans[n_spans][1] = now_ms_v - tone_t, n_spans++;
      tone_t = now_ms_v;
    }
    tone_on = on;
  }
  return 0;
}

static int tx_on(uint32_t max_ms, uint32_t pa) {
  (void)max_ms;
  tx_on_calls++;
  last_pa = pa;
  if (tx_on_ret) return tx_on_ret;
  keyed = 1, tone_on = 0, tone_t = 0, n_spans = 0;
  return 0;
}
static void tx_off(void) {
  if (tone_on && n_spans < 256) spans[n_spans][0] = 1, spans[n_spans][1] = now_ms_v - tone_t, n_spans++;
  keyed = 0, tone_on = 0;
  tx_off_calls++;
}

/* the Morse that the spans spell (48 ms units) */
static void morse(char *out) {
  static const char *const code[] = {".-", "--.", "--...", ".", ".--"};
  static const char *const letters = "AG7EW";
  char cur[8];
  int k = 0, o = 0;
  for (int i = 0; i < n_spans; i++) {
    uint32_t u = (spans[i][1] + 24) / 48;
    if (spans[i][0]) cur[k++] = u >= 3 ? '-' : '.';
    if ((!spans[i][0] && u >= 3) || i == n_spans - 1) {
      cur[k] = 0;
      for (int j = 0; j < 5; j++)
        if (!strcmp(cur, code[j])) out[o++] = letters[j];
      k = 0;
    }
  }
  out[o] = 0;
}

static int fails;
static void check(int ok, const char *what) {
  printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) fails++;
}

/* run the module's loop for ms milliseconds of model time */
static void run_ms(uint32_t n) {
  for (uint32_t i = 0; i < n; i++) {
    now_ms_v++;
    host_poll(now_ms_v);
  }
}

static int opened_is(int i, int type, int seq, const char *data) {
  uint8_t out[ML_LEN];
  if (!ml_open(pkts[i], out)) return 0;
  return out[1] == type && out[2] == seq && out[3] == strlen(data) && !memcmp(out + 4, data, out[3]) &&
         !memcmp(out + 46, "AG7EW", 5);
}

int main(void) {
  static mm_api_t api;
  static mm_bt_api_t bt;
  char id[16];
  /* mod/batt.h reads the battery converter's registers straight (0x1E3100): a page for them */
  if (mmap((void *)0x1E3000, 4096, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) ==
      MAP_FAILED) {
    perror("mmap 0x1E3000");
    return 2;
  }
  api.level = 7;
  api.say = say, api.say_q = say, api.ms = ms, api.poll = poll_, api.keys = keys, api.lines = lines;
  api.fd_read = fd_read, api.fd_write = fd_write, api.tune = tune, api.rx_hz = rx_hz, api.ticks = ticks;
  api.delay_us = delay_us, api.tx_on = tx_on, api.tx_off = tx_off, api.batt = batt;
  bt.end = bt_end;
  api.bt = &bt;
  A = &api, B = &bt;
  ble_to_controller = capture;

  host_poll(now_ms_v);                                     /* starts: advertises, bt_app_start */
  check(tuned_hz == ML_HZ && regs[0x58] == ML_REG58 && regs[0x72] == 0x3065, "listens on 440.850, PHY D at 1200 baud");
#if PIG_SELF
  run_ms(4000);
  check(tx_on_calls == 0, "self: nothing before PIG_SELF_FIRST_MS");
  run_ms(60000);
  check(tx_on_calls == PIG_SELF && last_pa == PIG_PA, "self: one over for each of its own lines, at PIG_PA");
  check(n_pkts == 2 * PIG_SELF && opened_is(0, ML_DATA, 1, "PIG TEST TEMP=21.50") &&
            opened_is(2, ML_DATA, 2, "PIG ALERT TEMP=1.20 THRESH=2.00"),
        "self: TEST then ALERT, each packet twice, seq 1 and 2");
  check(!keyed && !keyed_bad_writes && !keyed_rate_bad, "self: keyed down, only modem and tone registers, 1200 baud");
  printf("\n%s (%d failures)\n", fails ? "FAIL" : "PASS", fails);
  return fails != 0;
#endif
  {
    const u8 conn_evt[] = {0x3E, 19, 0x01, 0x00, 0x40, 0x00, 0x01, 0x00, 1, 2, 3, 4, 5, 6, 24, 0, 0, 0, 0x48, 0, 0};
    const u8 cccd_on[] = {0x12, 6, 0, 1, 0};
    host_in(HCI_EVT, conn_evt, sizeof conn_evt);
    att_write(cccd_on, sizeof cccd_on);
  }
  check(bt_nus_connected(), "the P4 connects");
#if PIG_BEAT_TEST
  nus_write("HB TEMP=-3.50 U=F B=87\n");
  run_ms(14000);
  check(tx_on_calls == 0, "beat: nothing before PIG_BEAT_FIRST_MS");
  run_ms(10000);
  check(tx_on_calls == 1 && n_pkts == 2 && opened_is(0, ML_DATA, 1, "PIG BEAT TEMP=-3.50 U=F B=87"),
        "beat: the first one 15 s in, with the P4's last TEMP, U and battery");
  n_pkts = 0;
  for (int i = 0; i < 4; i++) {                              /* HB every minute: no LOST */
    run_ms(60000);
    nus_write("HB TEMP=-3.25 U=F\n");
  }
  nus_write("ALERT TEMP=1.20 THRESH=2.00 U=F\n");
  run_ms(20000);
  check(tx_on_calls == 2 && opened_is(0, ML_DATA, 2, "PIG ALERT TEMP=1.20 THRESH=2.00 U=F"), "beat: an alert goes as usual");
  n_pkts = 0;
  run_ms(30000);                                            /* 315 s on the clock: the next is due at 316 s */
  check(tx_on_calls == 2, "beat: not before 5 minutes");
  nus_write("HB TEMP=-3.00 U=F B=NA\n");
  run_ms(10000);
  check(tx_on_calls == 3 && opened_is(0, ML_DATA, 3, "PIG BEAT TEMP=-3.00 U=F B=NA"),
        "beat: again 5 minutes on, the battery's NA carried as sent");
  n_pkts = 0;
  nus_write("BATT LOW SOC=9 MIN=10 V=12.85\n");
  run_ms(20000);
  check(tx_on_calls == 4 && opened_is(0, ML_DATA, 4, "PIG BATT LOW SOC=9 MIN=10 V=12.85"), "beat: a BATT LOW is relayed");
  printf("\n%s (%d failures)\n", fails ? "FAIL" : "PASS", fails);
  return fails != 0;
#endif

  /* 1. an ALERT */
  notes[0] = 0;
  nus_write("ALERT TEMP=1.20 THRESH=2.00\n");
  run_ms(100);
  check(tx_on_calls == 0, "the channel is checked before keying");
  run_ms(9900);
  check(tx_on_calls == 1 && last_pa == 0, "one over, at pa 0 (the amplifier off)");
  check(n_pkts == 2 && opened_is(0, ML_DATA, 1, "PIG ALERT TEMP=1.20 THRESH=2.00") &&
            opened_is(1, ML_DATA, 1, "PIG ALERT TEMP=1.20 THRESH=2.00"),
        "the packet twice: PIG ALERT TEMP=1.20 THRESH=2.00, seq 1, AG7EW in it");
  morse(id);
  printf("     morse: %s\n", id);
  check(!strcmp(id, "AG7EW"), "the over ends in AG7EW in Morse");
  check(tx_off_calls == 1 && !keyed, "keyed down");
  check(!keyed_bad_writes, "only the modem and tone registers written while keyed");
  check(!keyed_rate_bad, "each packet sent at 1200 baud (REG_72 3065) with gain 0x40 (REG_70 00C0)");
  printf("     notes: %s", notes);
  check(strstr(notes, "TX q=01 PIG ALERT TEMP=1.20 THRESH=2.00\n") && strstr(notes, "TX OK q=01\n"),
        "the P4 hears TX q=01 ... and TX OK q=01");
  check(regs[0x58] == ML_REG58 && regs[0x5A] == 0x076B, "listening again behind the over");

  /* 2. not an alert */
  notes[0] = 0;
  nus_write("HELLO MINI\n");
  run_ms(2000);
  check(tx_on_calls == 1 && strstr(notes, "ERR NOT RELAYED\n"), "other lines answered ERR, never keyed");

  /* 3. two in a row */
  notes[0] = 0, n_pkts = 0;
  nus_write("FAULT BME280_LOST\nCLEAR TEMP=3.40\n");
  run_ms(20000);
  check(tx_on_calls == 3 && n_pkts == 4 && opened_is(0, ML_DATA, 2, "PIG FAULT BME280_LOST") &&
            opened_is(2, ML_DATA, 3, "PIG CLEAR TEMP=3.40"),
        "two lines, two overs in order (seq 2, 3)");
  check(strstr(notes, "TX OK q=02\n") && strstr(notes, "TX OK q=03\n"), "both reported");

  /* 4. a busy channel */
  notes[0] = 0, n_pkts = 0, busy_dbm = -60;
  nus_write("TEST TEMP=21.50\n");
  run_ms(16000);
  check(tx_on_calls == 3 && strstr(notes, "TX ERR q=04 r=-2\n"), "a busy channel: no key-up, TX ERR r=-2");
  busy_dbm = -121;

  /* 5. the image refuses */
  notes[0] = 0, tx_on_ret = -3;
  nus_write("TEST TEMP=21.50\n");
  run_ms(2000);
  check(tx_on_calls == 4 && strstr(notes, "TX ERR q=05 r=-3\n"), "a refused key-up: TX ERR r=-3");
  tx_on_ret = 0;

  /* 6. the heartbeat */
  notes[0] = 0, n_pkts = 0;
  nus_write("HB TEMP=18.20 U=F\n");
  run_ms(2000);
  check(tx_on_calls == 4 && !notes[0], "a heartbeat: off the air, no answer");
  for (int i = 0; i < 3; i++) {                            /* 3 more minutes of heartbeats */
    run_ms(58000);
    nus_write("HB TEMP=-3.50 U=F\n");
  }
  run_ms(2000);
  check(tx_on_calls == 4 && !n_pkts, "heartbeats every minute keep the link: nothing sent");
  run_ms(117000);
  check(tx_on_calls == 4, "nothing yet at 119 s of silence");
  run_ms(12000);
  check(tx_on_calls == 5 && n_pkts == 2 && opened_is(0, ML_DATA, 6, "PIG LOST BT TEMP=-3.50 U=F"),
        "over 120 s of silence: PIG LOST BT with the P4's last TEMP and U");
  n_pkts = 0;
  run_ms(14UL * 60000UL);
  check(tx_on_calls == 5, "not again inside 15 minutes");
  run_ms(70000);
  check(tx_on_calls == 6 && opened_is(0, ML_DATA, 7, "PIG LOST BT TEMP=-3.50 U=F"), "again 15 minutes on");
  n_pkts = 0, notes[0] = 0;
  nus_write("ALERT TEMP=1.20 THRESH=2.00 U=F\n");
  run_ms(25000);
  check(tx_on_calls == 8 && n_pkts == 4 && opened_is(0, ML_DATA, 8, "PIG LINK OK") &&
            opened_is(2, ML_DATA, 9, "PIG ALERT TEMP=1.20 THRESH=2.00 U=F"),
        "the P4 back: PIG LINK OK, then its ALERT");
  n_pkts = 0;
  nus_write("HB TEMP=1.10 U=F R=60\n");
  run_ms(60000);
  check(tx_on_calls == 8 && !n_pkts, "linked again: no LINK OK on the next heartbeat");

  /* 7. the P4's alarm repeat (R=, seconds) sets how often LOST repeats */
  run_ms(65000);
  check(tx_on_calls == 9, "silent again: LOST at 120 s");
  run_ms(55000);
  check(tx_on_calls == 9, "not again inside R=60 s");
  run_ms(10000);
  check(tx_on_calls == 10, "again R=60 s on, not 15 minutes");
  nus_write("HB TEMP=1.10 U=F R=5\n");                    /* 5 s: held to 30 s */
  run_ms(140000);
  check(tx_on_calls == 12, "back (LINK OK), then LOST 120 s on");
  {
    int c = tx_on_calls;
    run_ms(60000);
    check(tx_on_calls - c == 2, "R=5 held to 30 s: two more LOSTs a minute");
  }

  printf("\n%s (%d failures)\n", fails ? "FAIL" : "PASS", fails);
  return fails != 0;
}
