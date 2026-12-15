/* afskrx_host.c: PC host test for k6/afskrx.h against a model of the FD6818's plain FSK receiver
 * (blowfang tests/test_k6_aprsclk.py's modem_chip, simplified): the chip's own samples at 4800
 * baud, each taken at a given time (afskrx_check.py writes them, from modem/aprs.py's dfsk_like
 * and follow_times); armed, it looks for its 16-bit sync word (REG_5A) in them, then packs the
 * samples after it into FIFO words (the first on the air in the low byte, its top bit first) in a
 * ring of eight, and a read of the empty FIFO gives the word of eight reads before. Register
 * reads and writes take a few us, delay_us moves the clock, ticks are its 100 us.
 *
 * It runs afr_start, then afr_poll every ms as pigrx.c's idle loop, and prints each frame afskrx
 * hands over (hex), then "end ok=.. bad=.. over=..": afskrx_check.py checks them.
 *   afskrx_host SAMPLES.txt   (a line per sample: its time in us and 0 or 1)
 * SPDX-License-Identifier: MIT */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct k6_api {
  uint32_t (*ms)(void);
  uint32_t (*ticks)(void);
  void (*delay_us)(uint32_t us);
  uint16_t (*fd_read)(uint8_t r);
  int (*fd_write)(uint8_t r, uint16_t v);
} k6_api_t;
#include "../k6/afskrx.h"

static uint64_t t_us;
static uint16_t regs[256];
static uint32_t *st, nst;              /* the samples' times */
static uint8_t *sb;                    /* and values */
/* the chip */
static int armed, searching, nfill;
static uint32_t pos, sr16, wfill;       /* the next sample to take; the search's shift register */
static uint16_t ring[8];
static uint32_t nmade, nread, over;

static void chip_run(void) {           /* the samples up to now */
  while (pos < nst && st[pos] <= t_us) {
    uint32_t b = sb[pos++];
    if (!armed) continue;
    if (searching) {
      sr16 = (sr16 << 1 | b) & 0xFFFF;
      if (sr16 == regs[0x5A]) searching = 0, nfill = 0, wfill = 0;
      continue;
    }
    wfill = wfill << 1 | b;
    if (++nfill == 16) {               /* the first byte on the air in the low half */
      uint16_t w = (uint16_t)((wfill >> 8 & 0xFF) | (wfill & 0xFF) << 8);
      if (nmade - nread >= 8) over++, nread++;
      ring[nmade++ & 7] = w;
      nfill = 0, wfill = 0;
    }
  }
}

static uint32_t ms(void) { return (uint32_t)(t_us / 1000u); }
static uint32_t ticks(void) { t_us += 1; return (uint32_t)(t_us / 100u); }
static void delay_us(uint32_t us) { t_us += us; }

static uint16_t fd_read(uint8_t r) {
  t_us += 4;
  chip_run();
  if (r == 0x5F) {
    if (nread < nmade) return ring[nread++ & 7];
    return ring[(nread - 8) & 7];      /* empty: the word of eight reads before, nothing taken */
  }
  return regs[r];
}

static int fd_write(uint8_t r, uint16_t v) {
  t_us += 4;
  chip_run();
  regs[r] = v;
  if (r == 0x58 || (r == 0x59 && !(v & 0x1000))) armed = 0;
  if (r == 0x59 && (v & 0x1000) && regs[0x58] == AFR_CFG && !armed) {
    armed = 1, searching = 1, sr16 = 0, nmade = nread = 0;
  }
  return 0;
}

int main(int argc, char **argv) {
  static k6_api_t api = {ms, ticks, delay_us, fd_read, fd_write};
  static afr_t s;
  FILE *f;
  uint32_t cap = 1u << 20, t;
  int b;
  if (argc != 2 || !(f = fopen(argv[1], "r"))) {
    fprintf(stderr, "usage: afskrx_host SAMPLES.txt\n");
    return 2;
  }
  st = malloc(cap * sizeof *st), sb = malloc(cap);
  while (nst < cap && fscanf(f, "%u %d", &t, &b) == 2) st[nst] = t, sb[nst++] = (uint8_t)b;
  fclose(f);
  afr_start(&api, &s);
  while (pos < nst) {
    if (afr_poll(&api, &s)) {
      printf("frame ");
      for (int i = 0; i < s.len; i++) printf("%02x", s.fr[i]);
      printf("\n");
      s.ready = 0;
    }
    delay_us(1000);
  }
  afr_stop(&api, &s);
  printf("end ok=%u bad=%u over=%u regs58=%04x\n", s.ok, s.bad, over, regs[0x58]);
  return 0;
}
