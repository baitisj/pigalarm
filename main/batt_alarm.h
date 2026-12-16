#pragma once

/*
 * batt_alarm: when the repeater battery is low, and the BATT line that says so. Pure C, no
 * ESP-IDF: host-tested (test/host/batt_alarm_test.c).
 *
 * Two triggers, either one: the BMS's state of charge at or under min_pct, and the pack voltage at
 * or under min_cv (Jeff's battery, 2026-12-15: the BMS said 95 % at 11.60 V, its four cells at
 * 2.9 V: a coulomb count that had drifted, so the voltage is the one to trust). The alarm clears
 * once both are back over their threshold plus hysteresis (a trigger set to 0 is off).
 *
 * The line, at most BATT_LINE_MAX characters before its newline (the radio packet's limit):
 *   BATT LOW SOC=9 MIN=10 V=12.85        the charge tripped it
 *   BATT LOW SOC=95 V=11.60 VMIN=12.00   the voltage tripped it (VMIN replaces MIN)
 *   BATT OK SOC=16 MIN=10 V=13.20        cleared (MIN, or VMIN when only the voltage is set)
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BATT_LINE_MAX 35

typedef enum {
    BATT_STAY = 0,          /* no change */
    BATT_GO_LOW,            /* the alarm starts */
    BATT_GO_OK,             /* it clears */
} batt_change_t;

typedef struct {
    uint8_t min_pct;        /* 0: off */
    uint16_t min_cv;        /* hundredths of a volt; 0: off */
    uint8_t hyst_pct;
    uint16_t hyst_cv;
} batt_limits_t;

/* low: whether the alarm is on now. by_volts (may be NULL): the voltage is under its threshold. */
batt_change_t batt_alarm_eval(bool low, uint8_t soc_pct, uint16_t cv, const batt_limits_t *lim, bool *by_volts);

/* The line with its newline into out (at least BATT_LINE_MAX + 2 bytes). Returns its length
 * without the newline. */
size_t batt_alarm_line(char *out, size_t size, bool low, uint8_t soc_pct, uint16_t cv,
                       const batt_limits_t *lim, bool by_volts);

#ifdef __cplusplus
}
#endif
