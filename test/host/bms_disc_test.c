/* bms_disc_test.c: main/bms_disc.c (the battery finder's list) on the PC.
 *   cc -std=c11 -Wall -Wextra -Werror -I main test/host/bms_disc_test.c main/bms_disc.c
 * SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <string.h>

#include "bms_disc.h"

static int fails;

static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    fails += !ok;
}

#define NAME(s) (const uint8_t *)(s), strlen(s)

/* made-up addresses (NimBLE order: [0] is the last byte) */
static const uint8_t A_ECO[6] = {
    0xB0,
    0x46,
    0x11,
    0x22,
    0x33,
    0x44,
};
static const uint8_t A_JBD[6] = {
    0xC3,
    0x29,
    0x55,
    0x66,
    0x77,
    0x88,
};
static const uint8_t A_PHONE[6] = {
    0x01,
    0x02,
    0x03,
    0x04,
    0x05,
    0x06,
};

static bms_disc_table_t t;

int main(void)
{
    const uint16_t ff00[] = {
        0x180A,
        0xFF00,
    };
    const uint16_t other[] = {
        0x180F,
    };
    char s[24];

    /* what an advertisement is */
    check(bms_disc_guess(NAME("DP04S007L4S120A"), NULL, 0) == BMS_DISC_JBD, "Eco-Worthy's JBD name");
    check(bms_disc_guess(NAME("SP04S020"), NULL, 0) == BMS_DISC_JBD, "JBD SP name");
    check(bms_disc_guess(NAME("ECO46B0"), NULL, 0) == BMS_DISC_ECO, "Eco-Worthy BMC name");
    check(bms_disc_guess(NULL, 0, ff00, 2) == BMS_DISC_JBD, "FF00 service, no name");
    check(bms_disc_guess(NAME("Pixel 9"), other, 1) == BMS_DISC_NONE, "a phone");
    check(bms_disc_guess(NAME("DPX"), NULL, 0) == BMS_DISC_NONE, "too short for a JBD name");
    check(bms_disc_guess(NAME("Blowfang"), NULL, 0) == BMS_DISC_NONE, "the Mini is no battery");

    /* the names people see */
    bms_disc_label(A_ECO, s, sizeof s);
    check(!strcmp(s, "BATT_46B0"), "label from the last two bytes");
    bms_disc_addr_text(A_ECO, s, sizeof s);
    check(!strcmp(s, "44:33:22:11:46:B0"), "address text, first byte first");

    /* the list */
    bms_disc_clear(&t);
    check(bms_disc_heard(&t, A_PHONE, 1, NAME("Pixel 9"), -50, true, BMS_DISC_NONE, false, false, 1000) == -1,
          "batteries only: the phone is not kept");
    check(bms_disc_heard(&t, A_ECO, 0, NAME("ECO46B0"), -70, true, BMS_DISC_ECO, false, false, 1000) == 0,
          "the ECO battery is kept");
    check(bms_disc_heard(&t, A_JBD, 0, NULL, 0, -60, true, BMS_DISC_JBD, false, false, 2000) == 1,
          "the JBD battery (scan response with no name)");
    check(bms_disc_heard(&t, A_JBD, 0, NAME("DP04S007L4S120A"), -58, false, BMS_DISC_NONE, false, false, 2500) == 1,
          "heard again: same entry");
    check(!strcmp(t.e[1].name, "DP04S007L4S120A") && t.e[1].guess == BMS_DISC_JBD && t.e[1].connectable &&
              t.e[1].rssi == -58 && t.e[1].adverts == 2,
          "it keeps the name, the guess and connectable, and takes the new signal");
    check(bms_disc_heard(&t, A_PHONE, 1, NAME("Pixel 9"), -50, true, BMS_DISC_NONE, false, true, 3000) == 2,
          "all devices: the phone is kept");
    check(bms_disc_heard(&t, A_PHONE, 1, NULL, 0, -50, true, BMS_DISC_NONE, false, true, 3000) == 2,
          "(and still is with no name in a scan response)");

    /* reading their charge */
    check(bms_disc_next_read(&t, 3000, NULL) == 1, "first read: the stronger unread battery");
    check(bms_disc_next_read(&t, 3000, A_JBD) == 0, "the configured one is skipped");
    t.e[1].read = BMS_DISC_READ_BUSY;
    check(bms_disc_next_read(&t, 3000, NULL) == 0, "one being read: the other next");
    t.e[1].read = BMS_DISC_READ_OK;
    t.e[1].read_ms = 4000;
    t.e[0].read = BMS_DISC_READ_FAILED;
    t.e[0].read_ms = 4000;
    check(bms_disc_next_read(&t, 5000, NULL) == -1, "both read: nothing to do");
    bms_disc_heard(&t, A_ECO, 0, NAME("ECO46B0"), -70, true, BMS_DISC_ECO, false, false, 30000);
    bms_disc_heard(&t, A_JBD, 0, NULL, 0, -60, true, BMS_DISC_JBD, false, false, 30000);
    check(bms_disc_next_read(&t, 34000, NULL) == 0, "30 s after a failure: try again");
    t.e[0].read = BMS_DISC_READ_OK;
    t.e[0].read_ms = 34000;
    check(bms_disc_next_read(&t, 50000, NULL) == -1, "not heard for 20 s: not read");
    bms_disc_heard(&t, A_JBD, 0, NULL, 0, -60, true, BMS_DISC_JBD, false, false, 64000);
    check(bms_disc_next_read(&t, 64000, NULL) == 1, "a minute after a good read: again");
    t.e[1].connectable = false;
    check(bms_disc_next_read(&t, 64000, NULL) == -1, "not connectable: not read");

    /* the configured battery, whatever its name */
    bms_disc_clear(&t);
    check(bms_disc_heard(&t, A_PHONE, 0, NAME("MYBATT"), -40, true, BMS_DISC_NONE, true, false, 0) == 0 &&
              t.e[0].guess == BMS_DISC_JBD,
          "the configured battery is kept and read");

    /* full */
    bms_disc_clear(&t);
    uint8_t a[6] = {0};
    for (int i = 0; i < BMS_DISC_MAX; i++) {
        a[0] = (uint8_t)i;
        bms_disc_heard(&t, a, 0, NAME("phone"), -50, true, BMS_DISC_NONE, false, true, (uint32_t)(1000 + i));
    }
    check(t.n == BMS_DISC_MAX, "full of other devices");
    check(bms_disc_heard(&t, A_ECO, 0, NAME("ECO46B0"), -70, true, BMS_DISC_ECO, false, true, 9000) >= 0 &&
              t.n == BMS_DISC_MAX && bms_disc_find(&t, (const uint8_t[6]){0}) < 0,
          "a battery pushes out the device heard longest ago");
    bms_disc_clear(&t);
    for (int i = 0; i < BMS_DISC_MAX; i++) {
        a[0] = (uint8_t)i;
        bms_disc_heard(&t, a, 0, NAME("ECO"), -50, true, BMS_DISC_ECO, false, true, (uint32_t)(1000 + i));
    }
    check(bms_disc_heard(&t, A_PHONE, 0, NAME("phone"), -40, true, BMS_DISC_NONE, false, true, 9000) == -1,
          "a phone never pushes out a battery");

    /* forgetting */
    bms_disc_clear(&t);
    bms_disc_heard(&t, A_ECO, 0, NAME("ECO46B0"), -70, true, BMS_DISC_ECO, false, false, 1000);
    bms_disc_heard(&t, A_JBD, 0, NAME("DP04S007L4S120A"), -70, true, BMS_DISC_JBD, false, false, 200000);
    bms_disc_expire(&t, 302000);
    check(t.n == 1 && bms_disc_find(&t, A_JBD) == 0, "not heard for 5 minutes: dropped");

    printf("%s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
