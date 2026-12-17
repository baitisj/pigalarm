/* The screen mirror's wire format, kept free of ESP-IDF and LVGL so the PC can test it
   (test/host/mirror_codec_test.c) and the web page (mirror_page.html) can decode it.

   GET /fb?boot=B&since=S answers one binary frame, little-endian:
     "PGM1"                       magic
     u32 boot                     changes on every reboot: a client with another boot starts over
     u32 seq                      the newest change in this frame; send it back as since=
     u16 width, u16 height        the screen, in pixels (720 x 1280)
     u16 tile_w, u16 tile_h       the tile grid (40 x 40)
     then for each tile that changed after since:
       u16 tile index             row-major: index = ty * tiles_across + tx
       u32 length                 bytes of RLE data that follow
       RLE data                   the tile's RGB565 pixels, row by row
     u16 0xFFFF                   end of frame

   RLE: a stream of u16 tokens. A token with the top bit set is a run: (token & 0x7FFF) + 1
   copies of the u16 pixel after it. A token without it is a literal: token + 1 pixels follow. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MIRROR_MAGIC "PGM1"
#define MIRROR_HDR_BYTES 20
#define MIRROR_TILE_HDR_BYTES 6
#define MIRROR_END_TILE 0xFFFFu

/* Worst case RLE size of n pixels (all literals): one token per 32768 pixels plus the pixels */
#define MIRROR_RLE_MAX_BYTES(n) ((((n) + 32767u) / 32768u) * 2u + (n) * 2u)

/* RLE-encode n RGB565 pixels into out (cap bytes). Returns the bytes written, or 0 if out is too
   small (n == 0 also returns 0). */
size_t mirror_rle_encode(const uint16_t *px, size_t n, uint8_t *out, size_t cap);

/* Decode RLE data of len bytes into at most n pixels. Returns the pixels written, or (size_t)-1
   on malformed data (a token running past the data or past n pixels). */
size_t mirror_rle_decode(const uint8_t *in, size_t len, uint16_t *px, size_t n);

/* The tile grid over a w x h screen */
typedef struct {
    uint16_t w, h;              /* screen */
    uint16_t tw, th;            /* tile */
    uint16_t cols, rows;        /* tiles across, down */
} mirror_grid_t;

void mirror_grid_init(mirror_grid_t *g, uint16_t w, uint16_t h, uint16_t tw, uint16_t th);

static inline unsigned mirror_grid_count(const mirror_grid_t *g)
{
    return (unsigned)g->cols * g->rows;
}

/* Stamp seq into every tile that the area x1..x2, y1..y2 (inclusive, screen pixels) touches,
   clipped to the screen. Returns the number of tiles stamped. */
unsigned mirror_grid_mark(const mirror_grid_t *g, uint32_t *tile_seq, int32_t x1, int32_t y1,
                          int32_t x2, int32_t y2, uint32_t seq);

/* The pixel rectangle of tile t: origin and size (the last column or row may be narrower) */
void mirror_grid_tile_rect(const mirror_grid_t *g, unsigned t, uint16_t *x, uint16_t *y,
                           uint16_t *w, uint16_t *h);

/* Write the frame header (MIRROR_HDR_BYTES) into out */
void mirror_put_header(uint8_t *out, uint32_t boot, uint32_t seq, const mirror_grid_t *g);

/* Write a tile header (MIRROR_TILE_HDR_BYTES) into out */
void mirror_put_tile_header(uint8_t *out, uint16_t index, uint32_t len);

/* Copy the rectangle x1..x2, y1..y2 (inclusive, already clipped to the screen) of a rendered
   RGB565 buffer into the w-pixel-wide shadow frame. src points at the buffer's first pixel and
   src_stride is its row pitch in bytes; area_local is nonzero when the buffer holds only this
   rectangle (LVGL partial mode) and zero when it is a whole screen (full or direct mode). */
void mirror_copy_area(uint16_t *shadow, uint16_t w, const uint8_t *src, uint32_t src_stride,
                      int area_local, int32_t x1, int32_t y1, int32_t x2, int32_t y2);

/* As mirror_copy_area, but tile by tile: only a tile whose pixels in the area differ from the
   shadow is copied and stamped with seq. LVGL redraws whatever was invalidated, and the
   dashboard re-sets its labels and chart every second with the same text, so most flushes
   repeat the pixels already sent. Returns the number of tiles that changed. */
unsigned mirror_copy_area_diff(uint16_t *shadow, const mirror_grid_t *g, uint32_t *tile_seq, uint32_t seq,
                               const uint8_t *src, uint32_t src_stride, int area_local, int32_t x1,
                               int32_t y1, int32_t x2, int32_t y2);

/* Parse one line of input events from the page: "d X Y", "m X Y" or "u X Y" (down, move, up).
   Returns 1 with *pressed, *x, *y set, or 0 for anything else. Coordinates are clamped to the
   screen. */
int mirror_parse_input(const char *line, uint16_t w, uint16_t h, int *pressed, int32_t *x, int32_t *y);

#ifdef __cplusplus
}
#endif
