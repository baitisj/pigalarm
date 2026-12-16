/* pig_host.c: PC host test for pigmsg.h (the alert on the 70 cm link) and wheek.h (the K6's
 * guinea pig), and a preview of the wheek: with a file name it writes the K6's ALERT ring,
 * "WW_L|WW_L|WW_L", as a 16 kHz mono WAV, sample for sample what pigrx.c puts on the speaker's
 * PWM (before its RC filter and the speaker).
 *
 *   gcc -std=c11 -Wall -Werror -I blowfang blowfang/host/pig_host.c -o /tmp/pig_host -lm
 *   /tmp/pig_host [wheek.wav [ping.wav [purr.wav]]]
 * SPDX-License-Identifier: MIT */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "pigmsg.h"
#include "wheek.h"

static int fails;
static void check(int ok, const char *what) {
  printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) fails++;
}

static int from_line_is(const char *line, const char *want) {
  uint8_t d[PIG_DATA_MAX + 1];
  int n = pig_from_line(line, d);
  if (!want) return n == 0;
  return n == (int)strlen(want) && !memcmp(d, want, (size_t)n);
}

static void test_pigmsg(void) {
  check(from_line_is("ALERT TEMP=1.20 THRESH=2.00", "PIG ALERT TEMP=1.20 THRESH=2.00"), "ALERT line relayed");
  check(from_line_is("FAULT BME280_LOST", "PIG FAULT BME280_LOST"), "FAULT line relayed");
  check(from_line_is("CLEAR TEMP=3.40", "PIG CLEAR TEMP=3.40"), "CLEAR line relayed");
  check(from_line_is("TEST TEMP=21.50", "PIG TEST TEMP=21.50"), "TEST line relayed");
  check(from_line_is("TEST", "PIG TEST"), "a bare word is enough");
  check(from_line_is("  alert temp=-12.34 thresh=-10.00  ", "PIG ALERT TEMP=-12.34 THRESH=-10.00"),
        "spaces trimmed, folded to upper case");
  check(from_line_is("ALERTED", 0), "a longer word is not ALERT");
  check(from_line_is("HELLO", 0) && from_line_is("", 0) && from_line_is(0, 0), "other lines stay off the air");
  check(from_line_is("TEST \x01\x7f", "PIG TEST ??"), "unprintable bytes become ?");
  {
    uint8_t d[PIG_DATA_MAX + 8];
    int n = pig_from_line("ALERT TEMP=-123.456789 THRESH=-100.000000 EXTRA", d);
    check(n == PIG_DATA_MAX && pig_parse(d, n) == PIG_ALERT, "cut at the link's 40 bytes, still an ALERT");
  }
  check(from_line_is("HB TEMP=21.50 U=F", 0), "the heartbeat stays off the air");
  check(from_line_is("HB TEMP=-12.50 U=F R=1200 B=100", 0), "a heartbeat with the battery stays off the air");
  check(from_line_is("BATT LOW SOC=9 MIN=10 V=12.85", "PIG BATT LOW SOC=9 MIN=10 V=12.85") &&
            from_line_is("BATT OK SOC=16 MIN=10 V=13.20", "PIG BATT OK SOC=16 MIN=10 V=13.20"),
        "BATT LOW and BATT OK relayed");
  {
    /* the longest BATT the P4 writes (main/alert_manager.c): 35 characters at most, the K6 sees all */
    uint8_t d[PIG_DATA_MAX];
    const char *l = "BATT LOW SOC=100 MIN=90 V=-99.99";
    int n = pig_from_line(l, d);
    char w[8];
    check((int)strlen(l) <= 35 && n == PIG_TAG_LEN + (int)strlen(l) && pig_parse(d, n) == PIG_BATT &&
              pig_field(d + PIG_TAG_LEN, n - PIG_TAG_LEN, "V=", w, 8) == 6 && !strcmp(w, "-99.99"),
          "the longest BATT fits the packet whole");
    n = pig_pack("BEAT TEMP=-12.50 U=F B=100", d);
    check(n == 30 && pig_parse(d, n) == PIG_BEAT && pig_field(d + PIG_TAG_LEN, n - PIG_TAG_LEN, "B=", w, 8) == 3 &&
              !strcmp(w, "100"),
          "the longest BEAT (30 bytes) carries B=100");
  }
  check(from_line_is("BATTERY LOW", 0), "a longer word is not BATT");
  check(from_line_is("LOST BT", 0) && from_line_is("LINK OK", 0), "the P4 can't send the Mini's own words");
  {
    uint8_t d[PIG_DATA_MAX];
    int n = pig_pack("LOST BT TEMP=-3.50 U=F", d), m;
    check(n == 26 && !memcmp(d, "PIG LOST BT TEMP=-3.50 U=F", 26) && pig_parse(d, n) == PIG_LOST,
          "the Mini's LOST packs and parses");
    m = pig_pack("LINK OK", d);
    check(m == 11 && pig_parse(d, m) == PIG_LINK, "and its LINK OK");
    m = pig_pack("HB TEMP=1.00", d);
    check(m && pig_parse(d, m) == PIG_NONE, "a heartbeat on the air is not an alert");
  }
  {
    const uint8_t a[] = "ALERT TEMP=-12.34 THRESH=-10.00 U=F";
    char v[8];
    int32_t c = 0;
    check(pig_field(a, sizeof a - 1, "TEMP=", v, 8) == 6 && !strcmp(v, "-12.34"), "field TEMP");
    check(pig_field(a, sizeof a - 1, "THRESH=", v, 8) == 6 && !strcmp(v, "-10.00"), "field THRESH");
    check(pig_field(a, sizeof a - 1, "U=", v, 8) == 1 && !strcmp(v, "F"), "field U");
    check(pig_field(a, sizeof a - 1, "H=", v, 8) == -1 && pig_field(a, 3, "TEMP=", v, 8) == -1, "no such field");
    check(pig_centi("-12.34", &c) && c == -1234 && pig_centi("3.4", &c) && c == 340 && pig_centi("21", &c) &&
              c == 2100 && pig_centi("1.239", &c) && c == 123,
          "temperatures in hundredths");
    check(!pig_centi("NA", &c) && !pig_centi("", &c) && !pig_centi("-", &c) && !pig_centi("1.2.3", &c) &&
              !pig_centi("123456", &c),
          "NA and junk are not temperatures");
  }
  {
    static const struct { int32_t c; char u; const char *want; } tt[] = {
        {120, 'F', "34.2*F"}, {-350, 'F', "25.7*F"}, {-2000, 'F', "-4.0*F"}, {-1778, 'F', "0.0*F"},
        {1830, 'F', "64.9*F"}, {120, 'C', "1.2*C"}, {-1234, 'C', "-12.3*C"}, {-4, 'C', "0.0*C"},
        {2150, 0, "21.5*C"}, {-4000, 'F', "-40.0*F"}};
    int ok = 1;
    for (unsigned i = 0; i < sizeof tt / sizeof tt[0]; i++) {
      char b[16];
      *pig_temp_text(b, tt[i].c, tt[i].u, '*') = 0;
      if (strcmp(b, tt[i].want)) printf("     %d %c -> %s, want %s\n", (int)tt[i].c, tt[i].u, b, tt[i].want), ok = 0;
    }
    check(ok, "temperatures for the screen, in F or C");
  }
  {
    const uint8_t a[] = "PIG ALERT TEMP=1.20", b[] = "PIG CLEAR", c[] = "K6 BEACON 00", e[] = "E:PIG ALERT",
                  f[] = "PIG HELLO";
    check(pig_parse(a, sizeof a - 1) == PIG_ALERT && pig_parse(b, sizeof b - 1) == PIG_CLEAR,
          "K6 side: kinds parsed");
    check(!pig_parse(c, sizeof c - 1) && !pig_parse(e, sizeof e - 1) && !pig_parse(f, sizeof f - 1) &&
              !pig_parse(a, 3),
          "K6 side: other packets are not alerts");
  }
}

/* the ring as pigrx.c plays it, into buf (PWM counts round 0); returns samples */
static int ring(const char *s, int16_t *buf, int max) {
  int n = 0;
  for (; *s; s++) {
    if (*s == '_' || *s == '|') {
      int ms = *s == '_' ? 100 : 500;
      for (int i = 0; i < ms * WK_BLK && n < max; i++) buf[n++] = 0;
      continue;
    }
    wk_t w;
    w.noise = 0;
    wk_begin(&w, *s == 'L' ? WK_LONG : *s == 'C' ? WK_CHUT : *s == 'P' ? WK_PING : *s == 'R' ? WK_PURR : WK_WHEEK);
    while (!wk_done(&w) && n < max) buf[n++] = (int16_t)wk_sample(&w);
  }
  return n;
}

/* the strongest frequency in seg (Hz), by a plain DFT over 200..4000 Hz in 10 Hz steps */
static double peak_hz(const int16_t *seg, int n) {
  double best = 0, best_f = 0;
  for (double f = 200; f <= 4000; f += 10) {
    double re = 0, im = 0;
    for (int i = 0; i < n; i++) {
      double w = 0.5 - 0.5 * cos(2 * M_PI * i / (n - 1));
      re += seg[i] * w * cos(2 * M_PI * f * i / WK_RATE);
      im += seg[i] * w * sin(2 * M_PI * f * i / WK_RATE);
    }
    if (re * re + im * im > best) best = re * re + im * im, best_f = f;
  }
  return best_f;
}

static void put32(FILE *f, uint32_t v) { fputc(v & 255, f), fputc(v >> 8 & 255, f), fputc(v >> 16 & 255, f), fputc(v >> 24, f); }
static void put16(FILE *f, uint32_t v) { fputc(v & 255, f), fputc(v >> 8 & 255, f); }

static int16_t buf[WK_RATE * 8];

static void write_wav(const char *wav, const int16_t *b, int n) {
  FILE *f = fopen(wav, "wb");
  if (!f) {
    check(0, "open the WAV");
    return;
  }
  fwrite("RIFF", 1, 4, f), put32(f, 36 + 2 * (uint32_t)n), fwrite("WAVEfmt ", 1, 8, f);
  put32(f, 16), put16(f, 1), put16(f, 1), put32(f, WK_RATE), put32(f, WK_RATE * 2), put16(f, 2), put16(f, 16);
  fwrite("data", 1, 4, f), put32(f, 2 * (uint32_t)n);
  for (int i = 0; i < n; i++) put16(f, (uint16_t)(int16_t)(b[i] * 32)); /* +-900 counts: +-28800 */
  fclose(f);
  printf("     wrote %s\n", wav);
}

static void test_wheek(const char *wav) {
  int n = ring("W", buf, WK_RATE), peak = 0;
  check(n == 18 * 16 * 16, "a wheek is 288 ms");
  for (int i = 0; i < n; i++) peak = buf[i] > peak ? buf[i] : -buf[i] > peak ? -buf[i] : peak;
  check(peak <= WK_PEAK && peak > WK_PEAK * 8 / 10, "loud, and inside the PWM's swing");
  {
    double f0 = peak_hz(buf + 16 * 16, 16 * 32), f1 = peak_hz(buf + 16 * 16 * 9, 16 * 32);
    printf("     pitch %.0f Hz at 16 ms, %.0f Hz at 144 ms\n", f0, f1);
    check(f0 > 1000 && f0 < 1700 && f1 > 2400 && f1 < 3100, "the pitch sweeps up like a wheek");
  }
  check(buf[n - 1] > -40 && buf[n - 1] < 40, "it fades out (no click at the end)");
  n = ring("WW_L|WW_L|WW_L", buf, (int)(sizeof buf / sizeof buf[0]));
  printf("     ALERT ring %.2f s\n", (double)n / WK_RATE);
  check(n > WK_RATE * 4 && n < WK_RATE * 6, "the ALERT ring lasts 4 to 6 s");
  if (wav) write_wav(wav, buf, n);
}

/* the heartbeat's sounds (Jeff, 2026-12-15): the sonar ping (no heartbeat for 6 min, every 15 s)
   and the purr (HEARTBEAT OK) */
static void test_ping_purr(const char *ping_wav, const char *purr_wav) {
  int n = ring("P", buf, WK_RATE * 2), loud = 0, late = 0;
  printf("     ping %.2f s\n", (double)n / WK_RATE);
  check(n == 56 * 16 * 16, "a ping is 896 ms");
  {
    double f0 = peak_hz(buf + 16 * 16, 16 * 32), f1 = peak_hz(buf + 16 * 16 * 12, 16 * 32);
    printf("     ping pitch %.0f Hz at 16 ms, %.0f Hz at 192 ms\n", f0, f1);
    check(f0 > 1400 && f0 < 1600 && f1 > 1350 && f1 < f0, "the ping is a pure tone near 1.5 kHz, falling");
  }
  for (int i = 0; i < 16 * 16 * 4; i++) loud = buf[i] > loud ? buf[i] : loud;
  for (int i = 16 * 16 * 22; i < 16 * 16 * 30; i++) late = buf[i] > late ? buf[i] : late;
  printf("     ping peak %d, echo peak %d\n", loud, late);
  check(loud > WK_PEAK / 2 && late > loud / 10 && late < loud / 2, "an echo, softer, about 0.35 s on");
  check(buf[n - 1] > -40 && buf[n - 1] < 40, "the ping fades out");
  if (ping_wav) write_wav(ping_wav, buf, n);
  n = ring("R", buf, WK_RATE * 2);
  printf("     purr %.2f s\n", (double)n / WK_RATE);
  check(n == 40 * 16 * 16, "a purr is 640 ms");
  {
    double f0 = peak_hz(buf + 16 * 16 * 4, 16 * 64);
    printf("     purr pitch %.0f Hz\n", f0);
    check(f0 > 250 && f0 < 420, "the purr is a low hum (about 330 Hz)");
  }
  check(buf[n - 1] > -40 && buf[n - 1] < 40, "the purr fades out");
  if (purr_wav) write_wav(purr_wav, buf, n);
}

int main(int argc, char **argv) {
  test_pigmsg();
  test_wheek(argc > 1 ? argv[1] : 0);
  test_ping_purr(argc > 2 ? argv[2] : 0, argc > 3 ? argv[3] : 0);
  printf("\n%s (%d failures)\n", fails ? "FAIL" : "PASS", fails);
  return fails != 0;
}
