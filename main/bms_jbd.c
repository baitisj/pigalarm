#include "bms_jbd.h"

#include <string.h>

static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

void bms_jbd_request(uint8_t cmd, uint8_t out[BMS_JBD_REQ_LEN])
{
    uint16_t chk = (uint16_t)(0x10000u - cmd);   /* cmd + length 0 */
    out[0] = 0xDD;
    out[1] = 0xA5;
    out[2] = cmd;
    out[3] = 0x00;
    out[4] = (uint8_t)(chk >> 8);
    out[5] = (uint8_t)chk;
    out[6] = 0x77;
}

void bms_jbd_framer_reset(bms_jbd_framer_t *f)
{
    f->len = 0;
}

static void drop(bms_jbd_framer_t *f, size_t n)
{
    memmove(f->buf, f->buf + n, f->len - n);
    f->len -= n;
}

size_t bms_jbd_framer_feed(bms_jbd_framer_t *f, const uint8_t *data, size_t len, uint8_t *frame)
{
    if (len > sizeof f->buf) {              /* (only a huge notification: keep its end) */
        data += len - sizeof f->buf;
        len = sizeof f->buf;
        f->len = 0;
    }
    if (f->len + len > sizeof f->buf) {     /* no answer in the old bytes yet: they go first */
        drop(f, f->len + len - sizeof f->buf);
    }
    if (len > 0) {
        memcpy(f->buf + f->len, data, len);
        f->len += len;
    }
    for (;;) {
        size_t i = 0;
        while (i < f->len && f->buf[i] != 0xDD) {
            i++;
        }
        drop(f, i);
        if (f->len < 4) {
            return 0;
        }
        size_t n = 4u + f->buf[3] + 3u;
        if (n > BMS_JBD_FRAME_MAX) {        /* not an answer of ours: skip this DD */
            drop(f, 1);
            continue;
        }
        if (f->len < n) {
            return 0;
        }
        uint32_t sum = 0;
        for (size_t k = 2; k < n - 3; k++) {
            sum += f->buf[k];
        }
        if (f->buf[n - 1] == 0x77 && (uint16_t)(0x10000u - sum) == be16(&f->buf[n - 3])) {
            memcpy(frame, f->buf, n);
            drop(f, n);
            return n;
        }
        drop(f, 1);                         /* a DD inside something else: look for the next */
    }
}

bool bms_jbd_parse_basic(const uint8_t *frame, size_t len, bms_jbd_basic_t *out)
{
    if (len < 7 || frame[0] != 0xDD || frame[1] != BMS_JBD_CMD_BASIC || frame[2] != 0 ||
        len != 7u + frame[3] || frame[3] < 23) {
        return false;
    }
    const uint8_t *d = frame + 4;
    size_t dlen = frame[3];
    memset(out, 0, sizeof *out);
    out->voltage_cv = be16(d + 0);
    out->current_ca = (int16_t)be16(d + 2);
    out->remaining_cah = be16(d + 4);
    out->full_cah = be16(d + 6);
    out->cycles = be16(d + 8);
    out->protection = be16(d + 16);
    out->soc_pct = d[19] > 100 ? 100 : d[19];
    out->fets = d[20];
    out->cells = d[21];
    uint8_t ntc = d[22];
    for (uint8_t k = 0; k < ntc && 25u + 2u * k <= dlen; k++) {
        if (k < BMS_JBD_TEMPS_MAX) {
            out->temps_dc[k] = (int16_t)((int32_t)be16(d + 23 + 2 * k) - 2731);
            out->n_temps = (uint8_t)(k + 1);
        }
    }
    /* newer boards: bit 7 of the byte after the temperatures means 100 mA / 100 mAh steps */
    size_t ctrl = 23u + 2u * ntc;
    if (ctrl < dlen && (d[ctrl] & 0x80)) {
        out->current_ca *= 10;
        out->remaining_cah *= 10;
        out->full_cah *= 10;
    }
    return true;
}

size_t bms_jbd_parse_cells(const uint8_t *frame, size_t len, uint16_t *mv, size_t max)
{
    if (len < 7 || frame[0] != 0xDD || frame[1] != BMS_JBD_CMD_CELLS || frame[2] != 0 || len != 7u + frame[3]) {
        return 0;
    }
    size_t n = 0;
    for (size_t i = 0; i + 1 < frame[3] && n < max; i += 2) {
        mv[n++] = be16(frame + 4 + i);
    }
    return n;
}
