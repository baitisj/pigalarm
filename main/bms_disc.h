#pragma once

/*
 * bms_disc: the battery finder's list (no ESP-IDF, so it is tested on the PC, test/host/). While
 * the FIND BATTERIES screen is open the P4 scans for Bluetooth advertisements continuously;
 * ble_bms.c hands each one here, which keeps the devices that look like a repeater battery's BMS
 * (by name or advertised service), when each was last seen and how strong, and the charge from a
 * quick one-shot read of each (connect, ask once, hang up; read only), and picks which one to
 * read next.
 *
 * Addresses are kept as NimBLE keeps them: val[0] is the address's LAST byte.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BMS_DISC_MAX 24             /* devices kept */
#define BMS_DISC_NAME_MAX 24        /* advertised name, with its NUL */
#define BMS_DISC_FORGET_MS 300000u  /* drop a device not heard for 5 minutes */
#define BMS_DISC_FRESH_MS 15000u    /* read only a battery heard in the last 15 s */
#define BMS_DISC_REREAD_MS 60000u   /* read each battery's charge again after a minute */
#define BMS_DISC_RETRY_MS 30000u    /* after a failed read, wait 30 s before the next try */

typedef enum {
    BMS_DISC_NONE = 0,              /* not a battery we know */
    BMS_DISC_JBD,                   /* JBD frames (FF00 service; names like DP04S007L4S120A) */
    BMS_DISC_ECO,                   /* Eco-Worthy's BMC board (names like ECO46B0) */
} bms_disc_guess_t;

typedef enum {
    BMS_DISC_READ_NONE = 0,         /* not read yet */
    BMS_DISC_READ_BUSY,             /* being read now */
    BMS_DISC_READ_OK,               /* soc_pct and voltage_cv are good */
    BMS_DISC_READ_FAILED,           /* err says why */
} bms_disc_read_t;

typedef struct {
    uint8_t addr[6];                /* NimBLE order (val[0] = last byte) */
    uint8_t addr_type;              /* NimBLE's BLE_ADDR_PUBLIC (0) or RANDOM (1) */
    char name[BMS_DISC_NAME_MAX];   /* advertised name ("" if none) */
    int8_t rssi;                    /* dBm, the last advertisement */
    bool connectable;
    bms_disc_guess_t guess;
    uint32_t first_ms, seen_ms;     /* first and last heard */
    uint32_t adverts;               /* advertisements heard */
    bms_disc_read_t read;
    uint32_t read_ms;               /* when the last read ended (or began, while busy) */
    uint8_t soc_pct;
    uint16_t voltage_cv;            /* 1/100 V */
    char kind[20];                  /* "JBD" or "Eco-Worthy BMC" once read */
    char err[24];                   /* why the last read failed */
} bms_disc_entry_t;

typedef struct {
    bms_disc_entry_t e[BMS_DISC_MAX];
    size_t n;
} bms_disc_table_t;

/* What an advertisement says it is: its name (not NUL-terminated, may be NULL) and its 16-bit
 * service UUIDs. */
bms_disc_guess_t bms_disc_guess(const uint8_t *name, size_t name_len, const uint16_t *uuids16, size_t n_uuids);

void bms_disc_clear(bms_disc_table_t *t);

/*
 * An advertisement was heard. A battery (guess != NONE, or battery true: the configured one) is
 * always kept; another device only when keep_others is set and it has a name. Full: the device
 * heard longest ago makes room (any other device before a battery). Returns its index or -1.
 */
int bms_disc_heard(bms_disc_table_t *t, const uint8_t addr[6], uint8_t addr_type, const uint8_t *name,
                   size_t name_len, int8_t rssi, bool connectable, bms_disc_guess_t guess, bool battery,
                   bool keep_others, uint32_t now_ms);

/* Index of addr in the list, or -1. */
int bms_disc_find(const bms_disc_table_t *t, const uint8_t addr[6]);

/* Drop the devices not heard for BMS_DISC_FORGET_MS (a busy read is kept). */
void bms_disc_expire(bms_disc_table_t *t, uint32_t now_ms);

/*
 * The battery to read next, or -1: a connectable battery heard in the last BMS_DISC_FRESH_MS
 * that was never read, or not for BMS_DISC_REREAD_MS (BMS_DISC_RETRY_MS after a failure);
 * the strongest signal first. skip (may be NULL) is an address not to read (the configured
 * battery: its own polls read it).
 */
int bms_disc_next_read(const bms_disc_table_t *t, uint32_t now_ms, const uint8_t *skip);

/* "A4:C1:38:12:34:56" (out: at least 18 bytes) */
void bms_disc_addr_text(const uint8_t addr[6], char *out, size_t n);

/* The Eco-Worthy app's name for a battery, from its address's last two bytes: "BATT_46B0". */
void bms_disc_label(const uint8_t addr[6], char *out, size_t n);

#ifdef __cplusplus
}
#endif
