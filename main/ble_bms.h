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
 * the only things written to the battery.
 */

#include <stdbool.h>
#include <stdint.h>
#include "bms_jbd.h"
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool enabled;               /* a battery is configured (CONFIG_PIGALARM_BMS_ENABLE and a name or address) */
    bool valid;                 /* the last good read is fresh (within 3 poll periods) */
    bms_jbd_basic_t basic;      /* the last good read */
    uint32_t age_s;             /* seconds since it (UINT32_MAX: never) */
    uint32_t reads;             /* good reads since boot */
    uint32_t fails;             /* failed polls in a row */
    char last_error[32];        /* why the last poll failed ("" after a good one) */
} ble_bms_status_t;

/* Called (from the NimBLE host task) after every poll, good or not. Keep it short. */
typedef void (*ble_bms_cb_t)(const ble_bms_status_t *status);

void ble_bms_set_cb(ble_bms_cb_t cb);

/* Thread-safe copy of the battery's status. */
void ble_bms_get_status(ble_bms_status_t *out);

#if CONFIG_PIGALARM_BLE_ENABLE && CONFIG_BT_NIMBLE_ENABLED
/* For ble_nus_client.c, which owns the scan and the connect procedure (host task only): */
struct ble_gap_disc_desc;
struct ble_hs_adv_fields;
void ble_bms_start(void);                   /* after NimBLE syncs: arm the first poll */
void ble_bms_on_adv(const struct ble_gap_disc_desc *disc, const struct ble_hs_adv_fields *fields);
bool ble_bms_wants_scan(void);              /* a poll is due and the battery's address is unknown */
bool ble_bms_wants_connect(void);           /* a poll is due and the address is known */
int ble_bms_connect(uint8_t own_addr_type); /* start the connection (no scan may be running) */
#endif

#ifdef __cplusplus
}
#endif
