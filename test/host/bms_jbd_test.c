/* bms_jbd_test.c: main/bms_jbd.c on the PC. The sample answer is the one blowfang's
 * tools/bench_bms.py builds (sample_basic(80)): 13.32 V, -1.50 A, 120.00 of 150.00 Ah, 12 cycles,
 * 80 %, both MOSFETs on, 4 cells, two sensors at 21.5 and 20.0 C.
 *   cc -std=c11 -Wall -Wextra -Werror -I main test/host/bms_jbd_test.c main/bms_jbd.c
 * SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <string.h>

#include "bms_jbd.h"

static int fails;

static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    fails += !ok;
}

static size_t unhex(const char *h, uint8_t *out)
{
    size_t n = 0;
    unsigned v;
    while (h[0] && h[1] && sscanf(h, "%2x", &v) == 1) {
        out[n++] = (uint8_t)v;
        h += 2;
    }
    return n;
}

int main(void)
{
    uint8_t req[BMS_JBD_REQ_LEN], frame[BMS_JBD_FRAME_MAX], raw[128], cells[32];
    static const uint8_t want03[] = {0xDD, 0xA5, 0x03, 0x00, 0xFF, 0xFD, 0x77};
    static const uint8_t want04[] = {0xDD, 0xA5, 0x04, 0x00, 0xFF, 0xFC, 0x77};
    bms_jbd_request(BMS_JBD_CMD_BASIC, req);
    check(!memcmp(req, want03, sizeof want03), "basic request is DD A5 03 00 FF FD 77");
    bms_jbd_request(BMS_JBD_CMD_CELLS, req);
    check(!memcmp(req, want04, sizeof want04), "cells request is DD A5 04 00 FF FC 77");

    size_t n = unhex("dd03001b0534ff6a2ee03a98000c32c100000000000010500304020b820b73f9f077", raw);
    size_t nc = unhex("dd0400040d050d07ffd677", cells);
    bms_jbd_framer_t f;
    bms_jbd_framer_reset(&f);
    uint8_t noise[] = {0x01, 0x77, 0xDD};
    check(bms_jbd_framer_feed(&f, noise, sizeof noise, frame) == 0, "noise: no answer");
    check(bms_jbd_framer_feed(&f, raw, 20, frame) == 0, "first 20 bytes: not yet");
    size_t got = bms_jbd_framer_feed(&f, raw + 20, n - 20, frame);
    check(got == n && !memcmp(frame, raw, n), "the rest: the whole answer, the noise skipped");

    bms_jbd_basic_t b;
    check(bms_jbd_parse_basic(frame, got, &b), "basic answer parses");
    check(b.voltage_cv == 1332 && b.current_ca == -150 && b.remaining_cah == 12000 && b.full_cah == 15000,
          "13.32 V, -1.50 A, 120.00 of 150.00 Ah");
    check(b.soc_pct == 80 && b.cycles == 12 && b.fets == 3 && b.cells == 4, "80 %, 12 cycles, FETs on, 4 cells");
    check(b.n_temps == 2 && b.temps_dc[0] == 215 && b.temps_dc[1] == 200, "21.5 and 20.0 C");

    uint8_t two[128];
    memcpy(two, cells, nc);
    memcpy(two + nc, raw, n);
    bms_jbd_framer_reset(&f);
    got = bms_jbd_framer_feed(&f, two, nc + n, frame);
    check(got == nc && !bms_jbd_parse_basic(frame, got, &b), "two answers in one: the cells first, not basic");
    got = bms_jbd_framer_feed(&f, NULL, 0, frame);
    check(got == n && bms_jbd_parse_basic(frame, got, &b) && b.soc_pct == 80, "then the basic one");

    {
        /* the repeater battery itself (hamlet, job bms-scan-4, 2026-12-15): DP04S007L4S120A */
        uint8_t real[64];
        size_t rn = unhex("dd0300220488000037cf3a9800003138000000000000665f0304010b230000003a9837cf0000fa3e77", real);
        bms_jbd_framer_reset(&f);
        got = bms_jbd_framer_feed(&f, real, 20, frame);
        got = got ? got : bms_jbd_framer_feed(&f, real + 20, rn - 20, frame);
        check(got == rn && bms_jbd_parse_basic(frame, got, &b), "the real battery's answer (34 data bytes) parses");
        check(b.soc_pct == 95 && b.voltage_cv == 1160 && b.current_ca == 0 && b.remaining_cah == 14287 &&
                  b.full_cah == 15000 && b.cells == 4 && b.n_temps == 1 && b.temps_dc[0] == 120 && b.fets == 3,
              "95 %, 11.60 V, 0 A, 142.87 of 150.00 Ah, 4 cells, 12.0 C, FETs on");
    }

    {
        uint16_t mv[8];
        check(bms_jbd_parse_cells(cells, nc, mv, 8) == 2 && mv[0] == 3333 && mv[1] == 3335,
              "cells answer: 3.333 and 3.335 V");
        check(bms_jbd_parse_cells(raw, n, mv, 8) == 0, "a basic answer is not a cells one");
    }

    raw[10] ^= 1;
    bms_jbd_framer_reset(&f);
    check(bms_jbd_framer_feed(&f, raw, n, frame) == 0, "a bad checksum is dropped");

    uint8_t big[300];
    memset(big, 0x55, sizeof big);
    raw[10] ^= 1;
    memcpy(big + sizeof big - n, raw, n);
    bms_jbd_framer_reset(&f);
    got = bms_jbd_framer_feed(&f, big, sizeof big, frame);
    check(got == n, "an answer at the end of a long run of noise is found");

    printf("\n%s (%d failures)\n", fails ? "FAIL" : "PASS", fails);
    return fails != 0;
}
