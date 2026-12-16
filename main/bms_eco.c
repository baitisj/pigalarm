#include "bms_eco.h"

#include <string.h>

static uint32_t le(const uint8_t *p, int n)
{
    uint32_t v = 0;
    for (int i = n - 1; i >= 0; i--) {
        v = (v << 8) | p[i];
    }
    return v;
}

void bms_eco_request(uint8_t cmd, uint8_t out[BMS_ECO_REQ_LEN])
{
    out[0] = 0xAA;
    out[1] = cmd;
    out[2] = 0x00;
    out[3] = cmd;                   /* the sum of cmd and length 0, little-endian */
    out[4] = 0x00;
}

void bms_eco_framer_reset(bms_eco_framer_t *f)
{
    f->len = 0;
}

/* the answers this board sends (to read requests only): a byte after AA that is none of them
 * means that AA was not an answer's start */
static bool known_cmd(uint8_t c)
{
    switch (c) {
    case 0x00:
    case 0x10:
    case 0x11:
    case 0x20:
    case 0x21:
    case 0x22:
    case 0x23:
    case 0x40:
    case 0x58:
    case 0xF5:
        return true;
    default:
        return false;
    }
}

static void drop(bms_eco_framer_t *f, size_t n)
{
    memmove(f->buf, f->buf + n, f->len - n);
    f->len -= n;
}

size_t bms_eco_framer_feed(bms_eco_framer_t *f, const uint8_t *data, size_t len, uint8_t *frame)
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
        while (i < f->len && f->buf[i] != 0xAA) {
            i++;
        }
        drop(f, i);
        if (f->len < 2) {
            return 0;
        }
        if (!known_cmd(f->buf[1])) {        /* not an answer: skip this AA */
            drop(f, 1);
            continue;
        }
        if (f->len < 3) {
            return 0;
        }
        size_t n = 3u + f->buf[2] + 2u;
        if (n > BMS_ECO_FRAME_MAX) {        /* not an answer of ours: skip this AA */
            drop(f, 1);
            continue;
        }
        if (f->len < n) {
            return 0;
        }
        uint32_t sum = 0;
        for (size_t k = 1; k < n - 2; k++) {
            sum += f->buf[k];
        }
        if ((sum & 0xFFFFu) == le(&f->buf[n - 2], 2)) {
            memcpy(frame, f->buf, n);
            drop(f, n);
            return n;
        }
        drop(f, 1);                         /* an AA inside something else: look for the next */
    }
}

bool bms_eco_parse_battery(const uint8_t *frame, size_t len, bms_jbd_basic_t *out)
{
    if (len < 5 || frame[0] != 0xAA || frame[1] != BMS_ECO_CMD_BATTERY || len != 5u + frame[2] || frame[2] < 20) {
        return false;
    }
    const uint8_t *d = frame + 3;
    size_t dl = frame[2];
    uint32_t mv = le(d, 4);
    int32_t ma = (int32_t)le(d + 4, 4);
    out->voltage_cv = (uint16_t)(mv / 10u);
    out->current_ca = ma / 10;
    out->soc_pct = d[8] > 100 ? 100 : d[8];
    out->remaining_cah = le(d + 10, 4) / 10u;
    out->full_cah = le(d + 14, 4) / 10u;
    out->cycles = (uint16_t)le(d + 18, 2);
    out->cells = 0;                 /* (the cells answer has them; not asked for) */
    out->n_temps = 0;
    for (size_t k = 0; k < BMS_JBD_TEMPS_MAX && 20 + k < dl; k++) {
        out->temps_dc[out->n_temps++] = (int16_t)((int8_t)d[20 + k] * 10);
    }
    return true;
}

bool bms_eco_parse_status(const uint8_t *frame, size_t len, bms_jbd_basic_t *out)
{
    if (len < 5 || frame[0] != 0xAA || frame[1] != BMS_ECO_CMD_STATUS || len != 5u + frame[2] || frame[2] < 8) {
        return false;
    }
    uint32_t st = le(frame + 3 + 4, 4);
    static const struct {
        uint8_t bit;
        uint16_t prot;
    } MAP[] = {
        {0, BMS_ECO_PROT_CHG_OC},
        {1, BMS_ECO_PROT_CHG_OT},
        {2, BMS_ECO_PROT_CHG_UT},
        {3, BMS_ECO_PROT_CELL_OV},
        {4, BMS_ECO_PROT_PACK_OV},
        {5, BMS_ECO_PROT_AFE},
        {16, BMS_ECO_PROT_DSG_OC},
        {17, BMS_ECO_PROT_DSG_OT},
        {18, BMS_ECO_PROT_DSG_UT},
        {19, BMS_ECO_PROT_CELL_UV},
        {20, BMS_ECO_PROT_SHORT},
        {21, BMS_ECO_PROT_PACK_UV},
    };
    uint16_t prot = 0;
    for (size_t k = 0; k < sizeof MAP / sizeof MAP[0]; k++) {
        if (st >> MAP[k].bit & 1u) {
            prot |= MAP[k].prot;
        }
    }
    out->protection = prot;
    out->fets = (uint8_t)((st >> 7 & 1u) | (st >> 23 & 1u) << 1);
    return true;
}

size_t bms_eco_parse_cells(const uint8_t *frame, size_t len, uint16_t *mv, size_t max)
{
    if (len < 5 || frame[0] != 0xAA || frame[1] != BMS_ECO_CMD_CELLS || len != 5u + frame[2]) {
        return 0;
    }
    size_t n = 0;
    for (size_t i = 0; i + 1 < frame[2] && n < max; i += 2) {
        uint16_t v = (uint16_t)le(frame + 3 + i, 2);
        if (v != 0) {
            mv[n++] = v;
        }
    }
    return n;
}
