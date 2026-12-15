/* afsk_host.c: PC host test for mini/afsk_tx.h through mini/pignus.c built -D PIG_AFSK=1
 * -D PIG_SELF=2 (its own TEST and ALERT lines, no P4), against a model of the image whose clock
 * runs in microseconds: delay_us moves it, each BK4829 register write takes FD_US, the ticks are
 * its 100 us. Every write while keyed goes to a log (us, register, value) for afsk_check.py, which
 * makes the audio of it (tone 1's word and gain, the CTCSS tone) and decodes it with blowfang's
 * APRS decoder (modem/aprs.py), flat and through a 300-3000 Hz voice band.
 *
 * Here: two overs at PIG_PA; each keys once, puts the CTCSS on (REG_07 2065 = 100.0 Hz, REG_51
 * 0x904A) before the first tone and back as it was at the end; only tone, CTCSS and modem
 * registers while keyed; the bit clock's edges stay within 60 us of 833.3 us steps.
 *
 *   gcc -std=c11 -Wall -Werror -D_DEFAULT_SOURCE -D NUS_HOST -D MM_NEED_LEVEL=5 -D PIG_AFSK=1 \
 *       -D PIG_SELF=2 -D PIG_PA=104u -I blowfang -I $B blowfang/host/afsk_host.c -o /tmp/afsk_host
 *   /tmp/afsk_host /tmp/afsk.log && python3 blowfang/host/afsk_check.py BLOWFANG_DIR /tmp/afsk.log
 * SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#define NUS_HOST 1
#include "../mini/pignus.c"

#if !PIG_AFSK || !PIG_SELF
#error "build afsk_host.c with -D PIG_AFSK=1 -D PIG_SELF=2"
#endif

#define FD_US 23u                       /* a register write on the Mini's bus, about */

static uint64_t t_us = 1000000u;
static int keyed, tx_on_calls, bad_writes, ctcss_late, fails;
static uint32_t last_pa = 99;
static uint16_t regs[256];
static FILE *logf;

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
static void capture(int type, const u8 *p, int n) { (void)type, (void)p, (void)n; }

static void say(const char *t) { printf("  say: %s\n", t); }
static uint32_t ms(void) { return (uint32_t)(t_us / 1000u); }
static int poll_(void) { return 0; }
static uint32_t keys(void) { return MM_KEY_NONE; }
static void lines(const char *const *l, uint32_t n) { (void)l, (void)n; }
static void bt_end(int rc) { (void)rc; }
static void tune(uint32_t hz, int wide) { (void)hz, (void)wide; }
static uint32_t rx_hz(void) { return 440850000u; }
static uint32_t batt(void) { return 731; }
static uint32_t ticks(void) { t_us += 1u; return (uint32_t)(t_us / 100u); }   /* a read takes 1 us */
uint16_t afsk_host_t2(void) {                  /* the image's timer 2: 46,875 Hz, 16 bits */
  t_us += 1u;
  return (uint16_t)(t_us * 46875u / 1000000u);
}
static void delay_us(uint32_t us) { t_us += us; }

static uint16_t fd_read(uint8_t r) {
  if (r == 0x67) return (uint16_t)((-121 + 174) << 1);   /* a quiet channel */
  if (r == 0x51) return 0x0000;
  return regs[r];
}

static int fd_write(uint8_t r, uint16_t v) {
  t_us += FD_US;
  if (keyed) {
    if (!((r >= 0x58 && r <= 0x5F) || r == 0x70 || r == 0x71 || r == 0x72 || r == 0x02 || r == 0x3F ||
          r == 0x51 || r == 0x07))
      bad_writes++;
    if (r == 0x70 && (v & 0x8080u) && regs[0x51] != 0x904A) ctcss_late++;
    fprintf(logf, "%llu %02x %04x\n", (unsigned long long)t_us, r, v);
  }
  regs[r] = v;
  return 0;
}

static int tx_on(uint32_t max_ms, uint32_t pa) {
  (void)max_ms;
  tx_on_calls++;
  last_pa = pa;
  keyed = 1;
  fprintf(logf, "%llu on 0000\n", (unsigned long long)t_us);
  return 0;
}
static void tx_off(void) {
  keyed = 0;
  fprintf(logf, "%llu off 0000\n", (unsigned long long)t_us);
}

static void check(int ok, const char *what) {
  printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) fails++;
}

int main(int argc, char **argv) {
  static mm_api_t api;
  static mm_bt_api_t bt;
  if (argc != 2 || !(logf = fopen(argv[1], "w"))) {
    fprintf(stderr, "usage: afsk_host LOG\n");
    return 2;
  }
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
  (void)host_in;                         /* (no central here: nothing comes in) */
  host_poll(ms());
  while (ms() < 1000u + 60000u) {
    t_us += 1000u;
    host_poll(ms());
  }
  fclose(logf);
  check(tx_on_calls == PIG_SELF && last_pa == PIG_PA, "one over for each of its own lines, at PIG_PA");
  check(!keyed && !bad_writes, "keyed down; only tone, CTCSS and modem registers while keyed");
  check(!ctcss_late, "the CTCSS tone on before any AFSK or Morse tone");
  check(regs[0x51] == 0 && regs[0x07] == 0, "REG_51 and REG_07 put back");
  printf("\n%s (%d failures)\n", fails ? "FAIL" : "PASS", fails);
  return fails != 0;
}
