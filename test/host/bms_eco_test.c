/* bms_eco_test.c: main/bms_eco.c on the PC, against the repeater battery's own answers (hamlet,
 * job bms46-2, 2026-12-15 8:11 PM PT, BMC-04S001) and a 150 Ah pack recorded in aiobmsble's tests.
 *   cc -std=c11 -Wall -Wextra -Werror -I main test/host/bms_eco_test.c main/bms_eco.c
 * SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <string.h>

#include "bms_eco.h"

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
    uint8_t req[BMS_ECO_REQ_LEN], frame[BMS_ECO_FRAME_MAX], raw[128], st[64];
    static const uint8_t want21[] = {0xAA, 0x21, 0x00, 0x21, 0x00};
    static const uint8_t want00[] = {0xAA, 0x00, 0x00, 0x00, 0x00};
    bms_eco_request(BMS_ECO_CMD_BATTERY, req);
    check(!memcmp(req, want21, sizeof want21), "battery request is AA 21 00 21 00");
    bms_eco_request(BMS_ECO_CMD_HELLO, req);
    check(!memcmp(req, want00, sizeof want00), "handshake is AA 00 00 00 00");

    /* 13.130 V, -1.150 A, 42 %, 63.460 of 150.000 Ah, 3 cycles, 35/26/26/26 C */
    size_t n = unhex("aa211a4a33000082fbffff2a64e4f70000f04902000300231a1a1a2c1a9108", raw);
    size_t ns = unhex("aa200f0000000080008000000000000000002f01", st);
    bms_eco_framer_t f;
    bms_eco_framer_reset(&f);
    uint8_t noise[] = {0x01, 0x77, 0xAA};
    check(bms_eco_framer_feed(&f, noise, sizeof noise, frame) == 0, "noise: no answer");
    check(bms_eco_framer_feed(&f, raw, 20, frame) == 0, "first 20 bytes: not yet");
    size_t got = bms_eco_framer_feed(&f, raw + 20, n - 20, frame);
    check(got == n && !memcmp(frame, raw, n), "the rest: the whole answer, the noise skipped");

    bms_jbd_basic_t b;
    memset(&b, 0, sizeof b);
    check(bms_eco_parse_battery(frame, got, &b), "battery answer parses");
    check(b.voltage_cv == 1313 && b.current_ca == -115 && b.remaining_cah == 6346 && b.full_cah == 15000,
          "13.13 V, -1.15 A, 63.46 of 150.00 Ah");
    check(b.soc_pct == 42 && b.cycles == 3 && b.n_temps == 4 && b.temps_dc[0] == 350 && b.temps_dc[1] == 260,
          "42 %, 3 cycles, 35.0 and 26.0 C");
    check(!bms_eco_parse_status(frame, got, &b), "a battery answer is not a status one");

    bms_eco_framer_reset(&f);
    uint8_t two[128];
    memcpy(two, st, ns);
    memcpy(two + ns, raw, n);
    got = bms_eco_framer_feed(&f, two, ns + n, frame);
    check(got == ns && bms_eco_parse_status(frame, got, &b) && b.fets == 3 && b.protection == 0,
          "two answers in one: the status first, both MOSFETs on, no alarms");
    got = bms_eco_framer_feed(&f, NULL, 0, frame);
    check(got == n && bms_eco_cmd(frame) == BMS_ECO_CMD_BATTERY, "then the battery one");

    {
        /* the repeater battery itself: 79 %, 13.270 V, 0 A, 116.12 of 147.43 Ah, 1 cycle, 9 C */
        uint8_t d[26] = {0};
        uint32_t mv = 13270, rem = 116120, full = 147430;
        for (int k = 0; k < 4; k++) {
            d[k] = (uint8_t)(mv >> (8 * k));
            d[10 + k] = (uint8_t)(rem >> (8 * k));
            d[14 + k] = (uint8_t)(full >> (8 * k));
        }
        d[8] = 79;
        d[9] = 98;
        d[18] = 1;
        d[20] = 9;
        d[21] = d[22] = d[23] = d[25] = 26;
        d[24] = 12;
        uint8_t fr[40] = {0xAA, 0x21, 26};
        memcpy(fr + 3, d, 26);
        uint32_t sum = 0x21 + 26;
        for (int k = 0; k < 26; k++) {
            sum += d[k];
        }
        fr[29] = (uint8_t)sum;
        fr[30] = (uint8_t)(sum >> 8);
        bms_eco_framer_reset(&f);
        got = bms_eco_framer_feed(&f, fr, 31, frame);
        check(got == 31 && bms_eco_parse_battery(frame, got, &b) && b.soc_pct == 79 && b.voltage_cv == 1327 &&
                  b.current_ca == 0 && b.remaining_cah == 11612 && b.full_cah == 14743 && b.temps_dc[0] == 90,
              "the repeater battery: 79 %, 13.27 V, 0 A, 116.12 of 147.43 Ah, 9.0 C");
    }

    {
        /* a low pack: cell undervoltage (bit 19) and discharge stopped, discharge MOSFET off */
        uint8_t s2[20];
        memcpy(s2, st, ns);
        s2[3 + 4] = 0x80;                       /* charge MOSFET on */
        s2[3 + 5] = 0x00;
        s2[3 + 6] = 0x08 | 0x40;                /* bits 19 and 22 */
        uint32_t sum = 0;
        for (size_t k = 1; k < ns - 2; k++) {
            sum += s2[k];
        }
        s2[ns - 2] = (uint8_t)sum;
        s2[ns - 1] = (uint8_t)(sum >> 8);
        bms_eco_framer_reset(&f);
        got = bms_eco_framer_feed(&f, s2, ns, frame);
        check(got == ns && bms_eco_parse_status(frame, got, &b) && b.fets == 1 &&
                  b.protection == BMS_ECO_PROT_CELL_UV,
              "cell undervoltage, discharge MOSFET off");
    }

    {
        /* the 150 Ah pack's cells answer (aiobmsble): 3.281 3.291 3.284 3.280 V, 20 empty slots */
        uint8_t c[64];
        uint16_t mv[8];
        size_t cn = unhex("aa2230d10cdb0cd40cd00c00000000000000000000000000000000000000000000000000000000000000000000000000000000d203", c);
        bms_eco_framer_reset(&f);
        got = bms_eco_framer_feed(&f, c, cn, frame);
        check(got == cn && bms_eco_parse_cells(frame, got, mv, 8) == 4 && mv[0] == 3281 && mv[1] == 3291 &&
                  mv[2] == 3284 && mv[3] == 3280,
              "cells answer: 4 cells, 3.281 to 3.291 V");
    }

    raw[10] ^= 1;
    bms_eco_framer_reset(&f);
    check(bms_eco_framer_feed(&f, raw, n, frame) == 0, "a bad checksum is dropped");

    printf("\n%s (%d failures)\n", fails ? "FAIL" : "PASS", fails);
    return fails != 0;
}
