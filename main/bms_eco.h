#pragma once

/*
 * bms_eco: Eco-Worthy's newer BMS board ("BMC-04S001" by RB Controls; aiobmsble calls the
 * protocol humsienk_bms), over GATT service 0001 (write 0002, notify 0003). The repeater's
 * battery from 2026-12-15 evening is one: it advertises "ECO" and the last four digits of its
 * address. Pure C, no ESP-IDF: host-tested (test/host/bms_eco_test.c) and checked against
 * blowfang's tools/bench_bms.py, which read the same battery from hamlet (job bms46-2).
 *
 * A request is AA cmd 00 sum_lo sum_hi; an answer is AA cmd len data[len] sum_lo sum_hi, the
 * checksum being the 16-bit sum of cmd, len and data. Only the read requests below are ever
 * built: the board's MOSFET, heater and clear commands (0x50..0x53) exist nowhere here.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bms_jbd.h"               /* bms_jbd_basic_t: both protocols fill the same reading */

#ifdef __cplusplus
extern "C" {
#endif

#define BMS_ECO_CMD_HELLO 0x00     /* handshake (answers AA 00 00 00 00), sent first on a link */
#define BMS_ECO_CMD_STATUS 0x20    /* MOSFETs, alarms, balancing */
#define BMS_ECO_CMD_BATTERY 0x21   /* voltage, current, charge, health, Ah, cycles, temperatures */
#define BMS_ECO_CMD_CELLS 0x22     /* cell voltages (up to 24, unused ones 0) */
#define BMS_ECO_REQ_LEN 5
#define BMS_ECO_FRAME_MAX 64       /* the cells answer (0x22) is 53 bytes */

/* Build a read request for cmd (one of the BMS_ECO_CMD_ above) into out[5]. */
void bms_eco_request(uint8_t cmd, uint8_t out[BMS_ECO_REQ_LEN]);

typedef struct {
    uint8_t buf[2 * BMS_ECO_FRAME_MAX];
    size_t len;
} bms_eco_framer_t;

void bms_eco_framer_reset(bms_eco_framer_t *f);

/* As bms_jbd_framer_feed: one notification in, a whole answer with a good checksum out (copied
 * into frame, at least BMS_ECO_FRAME_MAX bytes) or 0; len 0 takes a second one already buffered. */
size_t bms_eco_framer_feed(bms_eco_framer_t *f, const uint8_t *data, size_t len, uint8_t *frame);

/* The answer's command byte (frame[1]). */
static inline uint8_t bms_eco_cmd(const uint8_t *frame)
{
    return frame[1];
}

/* Decode a battery answer (0x21) into out: voltage, current, remaining and full capacity,
 * cycles, charge and the four cell-sensor temperatures. Leaves fets and protection alone (the
 * status answer has them). False when it is not one. */
bool bms_eco_parse_battery(const uint8_t *frame, size_t len, bms_jbd_basic_t *out);

/* Decode a status answer (0x20) into out->fets (bit 0 charge, bit 1 discharge MOSFET on) and
 * out->protection (BMS_ECO_PROT_ bits, JBD's meaning where the two agree). False when not one. */
bool bms_eco_parse_status(const uint8_t *frame, size_t len, bms_jbd_basic_t *out);

/* Decode a cells answer (0x22) into mv[] (millivolts, cell 1 first; the board's unused slots,
 * which read 0, are left out). Returns how many cells (at most max), 0 when it is not one. */
size_t bms_eco_parse_cells(const uint8_t *frame, size_t len, uint16_t *mv, size_t max);

/* the protection bits bms_eco_parse_status sets, numbered as JBD's (bms_jbd.h) */
#define BMS_ECO_PROT_CELL_OV (1u << 0)
#define BMS_ECO_PROT_CELL_UV (1u << 1)
#define BMS_ECO_PROT_PACK_OV (1u << 2)
#define BMS_ECO_PROT_PACK_UV (1u << 3)
#define BMS_ECO_PROT_CHG_OT (1u << 4)
#define BMS_ECO_PROT_CHG_UT (1u << 5)
#define BMS_ECO_PROT_DSG_OT (1u << 6)
#define BMS_ECO_PROT_DSG_UT (1u << 7)
#define BMS_ECO_PROT_CHG_OC (1u << 8)
#define BMS_ECO_PROT_DSG_OC (1u << 9)
#define BMS_ECO_PROT_SHORT (1u << 10)
#define BMS_ECO_PROT_AFE (1u << 11)

#ifdef __cplusplus
}
#endif
