/* The screen mirror's wire format: see mirror_codec.h */
#include "mirror_codec.h"

#include <stdlib.h>
#include <string.h>

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

/* Runs shorter than this go into the literal around them: a run token costs 4 bytes, so a run
   of 2 saves nothing and splits a literal */
#define MIN_RUN 3u
#define MAX_COUNT 32768u

size_t mirror_rle_encode(const uint16_t *px, size_t n, uint8_t *out, size_t cap)
{
    size_t o = 0;
    size_t i = 0;
    size_t lit_start = 0;          /* first pixel of the pending literal */

    while (i <= n) {
        size_t run = 0;
        if (i < n) {
            run = 1;
            while (i + run < n && px[i + run] == px[i] && run < MAX_COUNT) {
                run++;
            }
        }
        if (i == n || run >= MIN_RUN) {
            /* flush the literal before this run (or before the end) */
            while (lit_start < i) {
                size_t cnt = i - lit_start;
                if (cnt > MAX_COUNT) {
                    cnt = MAX_COUNT;
                }
                if (o + 2 + cnt * 2 > cap) {
                    return 0;
                }
                put16(out + o, (uint16_t)(cnt - 1));
                o += 2;
                for (size_t k = 0; k < cnt; k++) {
                    put16(out + o, px[lit_start + k]);
                    o += 2;
                }
                lit_start += cnt;
            }
            if (i == n) {
                break;
            }
            if (o + 4 > cap) {
                return 0;
            }
            put16(out + o, (uint16_t)(0x8000u | (run - 1)));
            put16(out + o + 2, px[i]);
            o += 4;
            i += run;
            lit_start = i;
        } else {
            i += run;              /* short run: stays in the literal */
        }
    }
    return o;
}

size_t mirror_rle_decode(const uint8_t *in, size_t len, uint16_t *px, size_t n)
{
    size_t i = 0;
    size_t o = 0;
    while (i < len) {
        if (i + 2 > len) {
            return (size_t)-1;
        }
        uint16_t tok = get16(in + i);
        i += 2;
        size_t cnt = (size_t)(tok & 0x7FFFu) + 1u;
        if (o + cnt > n) {
            return (size_t)-1;
        }
        if (tok & 0x8000u) {
            if (i + 2 > len) {
                return (size_t)-1;
            }
            uint16_t v = get16(in + i);
            i += 2;
            for (size_t k = 0; k < cnt; k++) {
                px[o++] = v;
            }
        } else {
            if (i + cnt * 2 > len) {
                return (size_t)-1;
            }
            for (size_t k = 0; k < cnt; k++) {
                px[o++] = get16(in + i);
                i += 2;
            }
        }
    }
    return o;
}

void mirror_grid_init(mirror_grid_t *g, uint16_t w, uint16_t h, uint16_t tw, uint16_t th)
{
    g->w = w;
    g->h = h;
    g->tw = tw;
    g->th = th;
    g->cols = (uint16_t)((w + tw - 1) / tw);
    g->rows = (uint16_t)((h + th - 1) / th);
}

unsigned mirror_grid_mark(const mirror_grid_t *g, uint32_t *tile_seq, int32_t x1, int32_t y1,
                          int32_t x2, int32_t y2, uint32_t seq)
{
    if (x1 < 0) {
        x1 = 0;
    }
    if (y1 < 0) {
        y1 = 0;
    }
    if (x2 >= g->w) {
        x2 = g->w - 1;
    }
    if (y2 >= g->h) {
        y2 = g->h - 1;
    }
    if (x1 > x2 || y1 > y2) {
        return 0;
    }
    unsigned n = 0;
    for (int32_t ty = y1 / g->th; ty <= y2 / g->th; ty++) {
        for (int32_t tx = x1 / g->tw; tx <= x2 / g->tw; tx++) {
            tile_seq[ty * g->cols + tx] = seq;
            n++;
        }
    }
    return n;
}

void mirror_grid_tile_rect(const mirror_grid_t *g, unsigned t, uint16_t *x, uint16_t *y,
                           uint16_t *w, uint16_t *h)
{
    uint16_t tx = (uint16_t)(t % g->cols);
    uint16_t ty = (uint16_t)(t / g->cols);
    *x = (uint16_t)(tx * g->tw);
    *y = (uint16_t)(ty * g->th);
    *w = (uint16_t)((*x + g->tw <= g->w) ? g->tw : g->w - *x);
    *h = (uint16_t)((*y + g->th <= g->h) ? g->th : g->h - *y);
}

void mirror_put_header(uint8_t *out, uint32_t boot, uint32_t seq, const mirror_grid_t *g)
{
    memcpy(out, MIRROR_MAGIC, 4);
    put32(out + 4, boot);
    put32(out + 8, seq);
    put16(out + 12, g->w);
    put16(out + 14, g->h);
    put16(out + 16, g->tw);
    put16(out + 18, g->th);
}

void mirror_put_tile_header(uint8_t *out, uint16_t index, uint32_t len)
{
    put16(out, index);
    put32(out + 2, len);
}

void mirror_copy_area(uint16_t *shadow, uint16_t w, const uint8_t *src, uint32_t src_stride,
                      int area_local, int32_t x1, int32_t y1, int32_t x2, int32_t y2)
{
    size_t row_bytes = (size_t)(x2 - x1 + 1) * 2u;
    for (int32_t y = y1; y <= y2; y++) {
        const uint8_t *s = area_local
            ? src + (size_t)(y - y1) * src_stride
            : src + (size_t)y * src_stride + (size_t)x1 * 2u;
        memcpy(shadow + (size_t)y * w + x1, s, row_bytes);
    }
}

unsigned mirror_copy_area_diff(uint16_t *shadow, const mirror_grid_t *g, uint32_t *tile_seq, uint32_t seq,
                               const uint8_t *src, uint32_t src_stride, int area_local, int32_t x1,
                               int32_t y1, int32_t x2, int32_t y2)
{
    unsigned changed = 0;
    for (int32_t ty = y1 / g->th; ty <= y2 / g->th; ty++) {
        int32_t ry1 = ty * g->th > y1 ? ty * g->th : y1;
        int32_t ry2 = (ty + 1) * g->th - 1 < y2 ? (ty + 1) * g->th - 1 : y2;
        for (int32_t tx = x1 / g->tw; tx <= x2 / g->tw; tx++) {
            int32_t rx1 = tx * g->tw > x1 ? tx * g->tw : x1;
            int32_t rx2 = (tx + 1) * g->tw - 1 < x2 ? (tx + 1) * g->tw - 1 : x2;
            size_t row_bytes = (size_t)(rx2 - rx1 + 1) * 2u;
            int diff = 0;
            for (int32_t y = ry1; y <= ry2; y++) {
                const uint8_t *s = area_local
                    ? src + (size_t)(y - y1) * src_stride + (size_t)(rx1 - x1) * 2u
                    : src + (size_t)y * src_stride + (size_t)rx1 * 2u;
                uint16_t *d = shadow + (size_t)y * g->w + rx1;
                if (diff || memcmp(d, s, row_bytes) != 0) {
                    diff = 1;
                    memcpy(d, s, row_bytes);
                }
            }
            if (diff) {
                tile_seq[ty * g->cols + tx] = seq;
                changed++;
            }
        }
    }
    return changed;
}

int mirror_parse_input(const char *line, uint16_t w, uint16_t h, int *pressed, int32_t *x, int32_t *y)
{
    char kind = line[0];
    if ((kind != 'd' && kind != 'm' && kind != 'u') || line[1] != ' ') {
        return 0;
    }
    char *end;
    long xv = strtol(line + 2, &end, 10);
    if (end == line + 2 || *end != ' ') {
        return 0;
    }
    const char *ys = end + 1;
    long yv = strtol(ys, &end, 10);
    if (end == ys || (*end != '\0' && *end != '\r' && *end != '\n')) {
        return 0;
    }
    if (xv < 0) {
        xv = 0;
    }
    if (yv < 0) {
        yv = 0;
    }
    if (xv >= w) {
        xv = w - 1;
    }
    if (yv >= h) {
        yv = h - 1;
    }
    *pressed = kind != 'u';
    *x = (int32_t)xv;
    *y = (int32_t)yv;
    return 1;
}
