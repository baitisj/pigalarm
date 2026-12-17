/* mirror_codec_test.c: main/mirror_codec.c (the screen mirror's wire format) on the PC.
 *   cc -std=c11 -Wall -Wextra -Werror -I main test/host/mirror_codec_test.c main/mirror_codec.c
 * SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mirror_codec.h"

static int fails;

static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    fails += !ok;
}

static unsigned rnd_state = 12345;
static unsigned rnd(void)
{
    rnd_state = rnd_state * 1103515245u + 12345u;
    return (rnd_state >> 16) & 0x7FFF;
}

/* encode, decode, compare; returns the encoded size or 0 on a mismatch */
static size_t roundtrip(const uint16_t *px, size_t n)
{
    size_t cap = MIRROR_RLE_MAX_BYTES(n);
    uint8_t *buf = malloc(cap);
    uint16_t *back = malloc((n ? n : 1) * sizeof(uint16_t));
    size_t len = mirror_rle_encode(px, n, buf, cap);
    size_t got = mirror_rle_decode(buf, len, back, n);
    int ok = got == n && memcmp(px, back, n * sizeof(uint16_t)) == 0;
    free(buf);
    free(back);
    return ok ? (len ? len : 1) : 0;
}

int main(void)
{
    enum { N = 1600 };
    static uint16_t px[70000];

    /* a flat tile: one run */
    for (int i = 0; i < N; i++) {
        px[i] = 0x1234;
    }
    check(roundtrip(px, N) == 4, "flat 40x40 tile: one run token, 4 bytes");

    /* noise: all literal, at most the worst case */
    for (int i = 0; i < N; i++) {
        px[i] = (uint16_t)(rnd() * 2 + (i & 1));
    }
    size_t len = roundtrip(px, N);
    check(len > 0 && len <= MIRROR_RLE_MAX_BYTES(N), "noise tile round-trips within the worst case");

    /* text-like: short runs, pairs and singles mixed */
    for (int i = 0; i < N; i++) {
        int r = rnd() % 10;
        px[i] = r < 6 ? 0x0000 : (uint16_t)(0x1000 + r);
    }
    check(roundtrip(px, N) > 0, "mixed short runs round-trip");

    /* pairs (shorter than a run) stay in the literal */
    for (int i = 0; i < 8; i++) {
        px[i] = (uint16_t)(i / 2);
    }
    check(roundtrip(px, 8) == 2 + 16, "pairs: one literal of 8");

    /* runs and literals longer than one token (32768 pixels) */
    for (int i = 0; i < 70000; i++) {
        px[i] = 7;
    }
    check(roundtrip(px, 70000) == 12, "a 70000-pixel run: three run tokens");
    for (int i = 0; i < 70000; i++) {
        px[i] = (uint16_t)i;
    }
    check(roundtrip(px, 70000) == MIRROR_RLE_MAX_BYTES(70000), "a 70000-pixel literal: three literal tokens");

    /* run at the very end and the very start, one pixel, empty */
    px[0] = 1;
    px[1] = 2;
    px[2] = 3;
    px[3] = 3;
    px[4] = 3;
    check(roundtrip(px, 5) == 2 + 4 + 4, "literal then a closing run");
    check(roundtrip(px + 2, 1) == 4, "one pixel: a literal of one");
    {
        uint8_t b[4];
        check(mirror_rle_encode(px, 0, b, sizeof b) == 0, "no pixels: nothing written");
    }

    /* too small an output buffer */
    {
        uint8_t small[10];
        for (int i = 0; i < 20; i++) {
            px[i] = (uint16_t)i;
        }
        check(mirror_rle_encode(px, 20, small, sizeof small) == 0, "output too small: 0");
    }

    /* malformed input is refused */
    {
        uint16_t out[4];
        const uint8_t run_past_end[] = {0x07, 0x80, 0x11, 0x00};        /* run of 8 into 4 */
        const uint8_t literal_short[] = {0x02, 0x00, 0x11, 0x00};       /* literal of 3, 1 given */
        const uint8_t odd[] = {0x00};
        check(mirror_rle_decode(run_past_end, sizeof run_past_end, out, 4) == (size_t)-1, "run past n: refused");
        check(mirror_rle_decode(literal_short, sizeof literal_short, out, 4) == (size_t)-1, "short literal: refused");
        check(mirror_rle_decode(odd, sizeof odd, out, 4) == (size_t)-1, "odd byte: refused");
    }

    /* the grid over the P4's 720 x 1280 screen */
    mirror_grid_t g;
    mirror_grid_init(&g, 720, 1280, 40, 40);
    check(g.cols == 18 && g.rows == 32 && mirror_grid_count(&g) == 576, "720x1280 / 40: 18 x 32 tiles");
    static uint32_t seq[576];
    memset(seq, 0, sizeof seq);
    check(mirror_grid_mark(&g, seq, 0, 0, 719, 1279, 1) == 576, "whole screen: every tile");
    check(mirror_grid_mark(&g, seq, 39, 39, 40, 40, 2) == 4, "a 2x2 area on a tile corner: 4 tiles");
    check(seq[0] == 2 && seq[1] == 2 && seq[18] == 2 && seq[19] == 2 && seq[2] == 1, "the right 4 tiles");
    check(mirror_grid_mark(&g, seq, -50, -50, 10, 10, 3) == 1 && seq[0] == 3, "clipped at the top left");
    check(mirror_grid_mark(&g, seq, 700, 1270, 900, 1400, 4) == 1 && seq[575] == 4, "clipped at the bottom right");
    check(mirror_grid_mark(&g, seq, 800, 0, 900, 10, 5) == 0, "off the screen: nothing");
    {
        uint16_t x, y, w, h;
        mirror_grid_tile_rect(&g, 19, &x, &y, &w, &h);
        check(x == 40 && y == 40 && w == 40 && h == 40, "tile 19 at 40,40");
        mirror_grid_t g2;
        mirror_grid_init(&g2, 100, 50, 40, 40);
        mirror_grid_tile_rect(&g2, 5, &x, &y, &w, &h);
        check(g2.cols == 3 && g2.rows == 2 && x == 80 && y == 40 && w == 20 && h == 10,
              "a ragged grid: the last tile is the remainder");
    }

    /* headers */
    {
        uint8_t h[MIRROR_HDR_BYTES];
        mirror_put_header(h, 0xA1B2C3D4u, 0x01020304u, &g);
        const uint8_t want[MIRROR_HDR_BYTES] = {'P', 'G', 'M', '1', 0xD4, 0xC3, 0xB2, 0xA1, 4, 3, 2, 1,
                                                0xD0, 0x02, 0x00, 0x05, 40, 0, 40, 0};
        check(memcmp(h, want, sizeof want) == 0, "frame header: magic, boot, seq, 720, 1280, 40, 40");
        uint8_t t[MIRROR_TILE_HDR_BYTES];
        mirror_put_tile_header(t, 575, 70000);
        const uint8_t want_t[] = {0x3F, 0x02, 0x70, 0x11, 0x01, 0x00};
        check(memcmp(t, want_t, sizeof want_t) == 0, "tile header: index 575, 70000 bytes");
    }

    /* copying a flushed area into the shadow frame */
    {
        static uint16_t shadow[100 * 50];
        static uint16_t full[100 * 50];
        uint16_t part[3 * 2];
        memset(shadow, 0, sizeof shadow);
        for (int i = 0; i < 6; i++) {
            part[i] = (uint16_t)(100 + i);
        }
        mirror_copy_area(shadow, 100, (const uint8_t *)part, 3 * 2, 1, 10, 20, 12, 21);
        check(shadow[20 * 100 + 10] == 100 && shadow[20 * 100 + 12] == 102 && shadow[21 * 100 + 10] == 103 &&
              shadow[21 * 100 + 13] == 0 && shadow[19 * 100 + 10] == 0, "partial buffer: area-local rows");
        for (int i = 0; i < 100 * 50; i++) {
            full[i] = (uint16_t)i;
        }
        memset(shadow, 0, sizeof shadow);
        mirror_copy_area(shadow, 100, (const uint8_t *)full, 100 * 2, 0, 5, 7, 6, 8);
        check(shadow[7 * 100 + 5] == 705 && shadow[8 * 100 + 6] == 806 && shadow[7 * 100 + 7] == 0,
              "whole-screen buffer: only the area, at screen coordinates");
    }

    /* copying only the tiles that changed */
    {
        static uint16_t shadow[100 * 50];
        static uint16_t frame[100 * 50];
        static uint32_t ts[6];
        mirror_grid_t g3;
        mirror_grid_init(&g3, 100, 50, 40, 40);            /* 3 x 2 tiles, ragged */
        memset(shadow, 0, sizeof shadow);
        memset(ts, 0, sizeof ts);
        for (int i = 0; i < 100 * 50; i++) {
            frame[i] = 0;
        }
        check(mirror_copy_area_diff(shadow, &g3, ts, 1, (const uint8_t *)frame, 200, 0, 0, 0, 99, 49) == 0 &&
                  ts[0] == 0 && ts[5] == 0,
              "a whole-screen flush of the same pixels: no tile changes");
        frame[45 * 100 + 95] = 0xBEEF;                     /* in the last, ragged tile */
        frame[2 * 100 + 41] = 0x1234;                      /* in tile 1 */
        check(mirror_copy_area_diff(shadow, &g3, ts, 2, (const uint8_t *)frame, 200, 0, 0, 0, 99, 49) == 2 &&
                  ts[1] == 2 && ts[5] == 2 && ts[0] == 0 && ts[4] == 0,
              "two pixels in two tiles: only those tiles stamped");
        check(shadow[45 * 100 + 95] == 0xBEEF && shadow[2 * 100 + 41] == 0x1234, "and their pixels copied");
        /* a partial buffer straddling tiles 0 and 1: changed only on the tile 0 side */
        uint16_t part[4 * 3];
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 4; c++) {
                part[r * 4 + c] = shadow[(10 + r) * 100 + 38 + c];
            }
        }
        part[1 * 4 + 1] = 0x7777;                          /* (39, 11): tile 0 */
        check(mirror_copy_area_diff(shadow, &g3, ts, 3, (const uint8_t *)part, 8, 1, 38, 10, 41, 12) == 1 &&
                  ts[0] == 3 && ts[1] == 2 && shadow[11 * 100 + 39] == 0x7777,
              "partial buffer across two tiles: only the tile that differs");
        check(mirror_copy_area_diff(shadow, &g3, ts, 4, (const uint8_t *)part, 8, 1, 38, 10, 41, 12) == 0,
              "the same partial buffer again: nothing");
    }

    /* input lines from the page */
    {
        int p;
        int32_t x, y;
        check(mirror_parse_input("d 100 200", 720, 1280, &p, &x, &y) == 1 && p == 1 && x == 100 && y == 200, "down");
        check(mirror_parse_input("m 5 6\r", 720, 1280, &p, &x, &y) == 1 && p == 1 && x == 5 && y == 6, "move");
        check(mirror_parse_input("u 9999 -4", 720, 1280, &p, &x, &y) == 1 && p == 0 && x == 719 && y == 0,
              "up, clamped to the screen");
        check(mirror_parse_input("x 1 2", 720, 1280, &p, &x, &y) == 0, "unknown kind: refused");
        check(mirror_parse_input("d 1", 720, 1280, &p, &x, &y) == 0, "missing y: refused");
        check(mirror_parse_input("d 1 2z", 720, 1280, &p, &x, &y) == 0, "trailing junk: refused");
        check(mirror_parse_input("", 720, 1280, &p, &x, &y) == 0, "empty: refused");
    }

    printf("%s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
