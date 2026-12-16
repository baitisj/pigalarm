#pragma once

/*
 * bms_jbd: the JBD ("Jiabaida" / Xiaoxiang) smart-BMS protocol that most LiFePO4 batteries with a
 * Bluetooth phone app speak, over GATT service FF00 (notify FF01, write FF02) or FF06 (FF07,
 * FF08). Pure C, no ESP-IDF: host-tested (host/bms_jbd_test.c) and checked against blowfang's
 * tools/bench_bms.py, which reads the same battery from hamlet.
 *
 * A request is DD A5 cmd 00 chk_hi chk_lo 77; an answer is DD cmd status len data[len] chk_hi
 * chk_lo 77, the checksum being 0x10000 minus the sum of status, len and data. Only the read
 * requests below are ever built: no JBD write or factory command exists here.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BMS_JBD_CMD_BASIC 0x03     /* basic information: voltage, current, capacity, SOC ... */
#define BMS_JBD_CMD_CELLS 0x04     /* cell voltages */
#define BMS_JBD_REQ_LEN 7
#define BMS_JBD_FRAME_MAX 64       /* a basic answer with 8 temperature sensors is 46 bytes */
#define BMS_JBD_TEMPS_MAX 4

typedef struct {
    uint16_t voltage_cv;           /* pack voltage, hundredths of a volt */
    int32_t current_ca;            /* pack current, hundredths of an amp (+ charging) */
    uint32_t remaining_cah;        /* remaining capacity, hundredths of an Ah */
    uint32_t full_cah;             /* full (nominal) capacity, hundredths of an Ah */
    uint16_t cycles;
    uint16_t protection;           /* protection flags (bit 0 cell overvoltage ... bit 12 MOSFET lock) */
    uint8_t soc_pct;               /* relative state of charge, 0..100 */
    uint8_t fets;                  /* bit 0 charge MOSFET on, bit 1 discharge MOSFET on */
    uint8_t cells;
    uint8_t n_temps;
    int16_t temps_dc[BMS_JBD_TEMPS_MAX];   /* tenths of a degree C */
} bms_jbd_basic_t;

/* Build a read request for cmd (BMS_JBD_CMD_BASIC or BMS_JBD_CMD_CELLS) into out[7]. */
void bms_jbd_request(uint8_t cmd, uint8_t out[BMS_JBD_REQ_LEN]);

/* Notifications in, whole answers out: one answer can arrive in several notifications. */
typedef struct {
    uint8_t buf[2 * BMS_JBD_FRAME_MAX];
    size_t len;
} bms_jbd_framer_t;

void bms_jbd_framer_reset(bms_jbd_framer_t *f);

/*
 * Feed one notification. Returns the length of a whole answer with a good checksum, copied into
 * frame (at least BMS_JBD_FRAME_MAX bytes), or 0 when none is complete yet. Bytes before an answer
 * and answers with a bad checksum are dropped. Call again with len 0 to take a second answer that
 * arrived in the same notification.
 */
size_t bms_jbd_framer_feed(bms_jbd_framer_t *f, const uint8_t *data, size_t len, uint8_t *frame);

/* Decode a basic-information answer (from bms_jbd_framer_feed). False when it is not one. */
bool bms_jbd_parse_basic(const uint8_t *frame, size_t len, bms_jbd_basic_t *out);

/* Decode a cell-voltage answer (0x04) into mv[] (millivolts, cell 1 first). Returns how many
 * cells (at most max), 0 when it is not one. */
size_t bms_jbd_parse_cells(const uint8_t *frame, size_t len, uint16_t *mv, size_t max);

#ifdef __cplusplus
}
#endif
