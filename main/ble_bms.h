#pragma once

/*
 * ble_bms: the repeater battery's BMS over Bluetooth LE (JBD protocol, main/bms_jbd.h, or
 * Eco-Worthy's BMC one, main/bms_eco.h, whichever service the battery has). Every
 * CONFIG_PIGALARM_BMS_POLL_SEC the P4 connects to the battery as a second central link, beside
 * its link to the Mini, asks for the basic information, reads the state of charge and
 * disconnects at once, so the battery's one link is free for the phone app in between. It finds
 * the battery by its advertised name (CONFIG_PIGALARM_BMS_NAME) or its address
 * (CONFIG_PIGALARM_BMS_ADDR), from the scan that ble_nus_client.c runs for both.
 *
 * Read only: the JBD read request, or the BMC handshake, battery and status read requests, are
 * the only things written to the battery. A battery picked on the FIND BATTERIES screen (saved in
 * NVS, main/app_config.h) takes the place of the one the build names.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "bms_disc.h"
#include "bms_jbd.h"
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BLE_BMS_CELLS_MAX 8
#define BLE_BMS_TREND_MAX 720       /* pack voltage per good poll: 24 h at the 120 s default */

typedef struct {
    bool enabled;               /* a battery is configured (CONFIG_PIGALARM_BMS_ENABLE and a name or address) */
    bool valid;                 /* the last good read is fresh (within 3 poll periods) */
    bms_jbd_basic_t basic;      /* the last good read */
    uint32_t age_s;             /* seconds since it (UINT32_MAX: never) */
    uint32_t reads;             /* good reads since boot */
    uint32_t fails;             /* failed polls in a row */
    char last_error[32];        /* why the last poll failed ("" after a good one) */
    uint16_t cell_mv[BLE_BMS_CELLS_MAX];   /* cell voltages, mV, cell 1 first (from the last poll) */
    uint8_t n_cell_mv;          /* how many (0: none read yet) */
    char kind[20];              /* the BMS's protocol: "JBD" or "Eco-Worthy BMC" ("" until read) */
    char label[20];             /* the battery's name for people (CONFIG_PIGALARM_BMS_LABEL) */
} ble_bms_status_t;

/* Called (from the NimBLE host task) after every poll, good or not. Keep it short. */
typedef void (*ble_bms_cb_t)(const ble_bms_status_t *status);

void ble_bms_set_cb(ble_bms_cb_t cb);

/* Thread-safe copy of the battery's status. */
void ble_bms_get_status(ble_bms_status_t *out);

/* The pack voltage of the last good polls, 1/100 V, oldest first, into cv[max]: how many. */
size_t ble_bms_get_trend(uint16_t *cv, size_t max);

/*
 * The battery finder (the FIND BATTERIES screen), from any task. While it is on, the P4 scans
 * continuously (beside the Mini's link and the watched battery's polls), lists every device that
 * looks like a battery's BMS (all_devices: every named device too) and reads each battery's
 * charge once a minute (connect, ask, hang up: read only, the same requests as a poll).
 */
void ble_bms_discover(bool on, bool all_devices);
bool ble_bms_discovering(void);

/* A copy of the finder's list into out[max]: how many. now_ms: the list's clock (for ages);
 * watched: the index of the battery being watched, or -1. */
size_t ble_bms_discover_get(bms_disc_entry_t *out, size_t max, uint32_t *now_ms, int *watched);

/* Watch this battery from now on (saved in NVS; its readings start over), from any task. */
void ble_bms_use(const uint8_t addr[6], uint8_t addr_type, const char *label);

/* The same for the finder's battery with this label ("BATT_46B0"), for the bench console:
 * false if the finder hasn't heard it. */
bool ble_bms_use_label(const char *label);

/* One line for the bench console: which battery is watched (picked on the screen or the build's),
 * and what the battery link is doing now. */
void ble_bms_describe(char *buf, size_t n);

#if CONFIG_PIGALARM_BLE_ENABLE && CONFIG_BT_NIMBLE_ENABLED
/* For ble_nus_client.c, which owns the scan and the connect procedure (host task only): */
struct ble_gap_disc_desc;
struct ble_hs_adv_fields;
void ble_bms_start(void);                   /* after NimBLE syncs: arm the first poll */
void ble_bms_on_adv(const struct ble_gap_disc_desc *disc, const struct ble_hs_adv_fields *fields);
bool ble_bms_wants_scan(void);              /* a poll is due and the battery's address is unknown, or the finder is on */
bool ble_bms_wants_connect(void);           /* a poll is due and the address is known, or the finder has a battery to read */
int ble_bms_connect(uint8_t own_addr_type); /* start the connection (no scan may be running) */
bool ble_bms_busy(void);                    /* a battery link is being made or is up: no scan meanwhile */
#endif

#ifdef __cplusplus
}
#endif
