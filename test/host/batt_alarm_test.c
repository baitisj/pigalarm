/* batt_alarm_test.c: main/batt_alarm.c on the PC.
 *   cc -std=c11 -Wall -Wextra -Werror -I main test/host/batt_alarm_test.c main/batt_alarm.c
 * SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <string.h>

#include "batt_alarm.h"

static int fails;

static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    fails += !ok;
}

int main(void)
{
    const batt_limits_t lim = {.min_pct = 10, .min_cv = 1200, .hyst_pct = 5, .hyst_cv = 80};
    bool bv;
    char line[64];

    check(batt_alarm_eval(false, 50, 1320, &lim, &bv) == BATT_STAY && !bv, "50 %, 13.20 V: fine");
    check(batt_alarm_eval(false, 10, 1300, &lim, &bv) == BATT_GO_LOW && !bv, "10 %: low by charge");
    check(batt_alarm_eval(false, 95, 1160, &lim, &bv) == BATT_GO_LOW && bv,
          "95 % at 11.60 V (Jeff's battery, 12-15): low by voltage");
    check(batt_alarm_eval(true, 95, 1240, &lim, NULL) == BATT_STAY, "12.40 V: still low (clears at 12.80)");
    check(batt_alarm_eval(true, 95, 1280, &lim, NULL) == BATT_GO_OK, "12.80 V and 95 %: clears");
    check(batt_alarm_eval(true, 14, 1330, &lim, NULL) == BATT_STAY, "14 %: still low (clears at 15)");
    check(batt_alarm_eval(true, 15, 1330, &lim, NULL) == BATT_GO_OK, "15 % and 13.30 V: clears");

    const batt_limits_t pct_only = {.min_pct = 10, .min_cv = 0, .hyst_pct = 5, .hyst_cv = 80};
    check(batt_alarm_eval(false, 95, 1000, &pct_only, &bv) == BATT_STAY && !bv, "voltage off: 10.00 V is no alarm");
    const batt_limits_t off = {0};
    check(batt_alarm_eval(false, 0, 0, &off, NULL) == BATT_STAY, "both off: never");
    check(batt_alarm_eval(true, 0, 0, &off, NULL) == BATT_GO_OK, "both turned off while low: clears");

    size_t n = batt_alarm_line(line, sizeof line, true, 9, 1285, &lim, false);
    check(n == 29 && !strcmp(line, "BATT LOW SOC=9 MIN=10 V=12.85\n"), "line: low by charge");
    n = batt_alarm_line(line, sizeof line, true, 95, 1160, &lim, true);
    check(n == 34 && !strcmp(line, "BATT LOW SOC=95 V=11.60 VMIN=12.00\n"), "line: low by voltage");
    n = batt_alarm_line(line, sizeof line, false, 16, 1320, &lim, false);
    check(!strcmp(line, "BATT OK SOC=16 MIN=10 V=13.20\n"), "line: cleared");
    const batt_limits_t worst = {.min_pct = 90, .min_cv = 65535, .hyst_pct = 5, .hyst_cv = 80};
    n = batt_alarm_line(line, sizeof line, true, 255, 65535, &worst, true);
    check(n <= BATT_LINE_MAX, "the longest line fits the packet (35)");
    n = batt_alarm_line(line, sizeof line, true, 100, 9999, &worst, false);
    check(n <= BATT_LINE_MAX, "the longest charge line fits too");

    printf("\n%s (%d failures)\n", fails ? "FAIL" : "PASS", fails);
    return fails != 0;
}
