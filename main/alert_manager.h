#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "ble_bms.h"
#include "bme280_sensor.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PIGALARM_TREND_CAPACITY 120

typedef enum {
    ALERT_STATE_NORMAL = 0,
    ALERT_STATE_LOW_TEMP = 1,
    ALERT_STATE_SENSOR_FAULT = 2,
} alert_state_t;

typedef struct {
    alert_state_t state;
    bool silenced;
    bme280_reading_t last_reading;
    int64_t last_alert_us;
    uint32_t alert_count;
    char last_event_msg[96];
    bool batt_low;              /* the repeater battery's alarm is on (BATT LOW sent) */
    int16_t batt_soc;           /* its last fresh state of charge, %, or -1 */
    uint16_t batt_cv;           /* and its pack voltage then, 1/100 V */
} alert_snapshot_t;

/**
 * Initialize alert manager and background dispatch queue/task.
 */
void alert_manager_init(void);

/**
 * Feed a new BME280 reading (valid or failed) into the alert state machine.
 */
void alert_manager_process_reading(const bme280_reading_t *reading);

/**
 * The BLE NUS link to Blowfang has just come up: send the active alarm (LOW TEMP or SENSOR FAULT,
 * unless silenced) over BLE again, since a line dispatched while the link was down was dropped.
 * Safe to call from the NimBLE host task (it only queues).
 */
void alert_manager_on_link_ready(void);

/**
 * A repeater battery poll's result (ble_bms.c, from the NimBLE host task; it only queues): BATT LOW
 * when the charge or the pack voltage is at or under its Settings threshold (batt_alarm.h), BATT OK
 * once both are back over threshold + hysteresis, BATT LOW again every alarm repeat interval
 * unless silenced.
 */
void alert_manager_process_battery(const ble_bms_status_t *status);

/**
 * Trigger a manual end-to-end test alert (ntfy + BLE NUS to Blowfang).
 */
void alert_manager_trigger_test(void);

/**
 * Send the current state once over BLE only (no ntfy): ALERT while LOW TEMP, FAULT while the
 * sensor is lost, otherwise CLEAR with the last reading. For the bench console's "pig state":
 * a receiver that missed a CLEAR (or was restarted) learns where things stand.
 */
void alert_manager_send_state(void);

/**
 * Toggle silence/acknowledge on the current active alarm (stops periodic re-alerts until state changes).
 */
void alert_manager_toggle_silence(void);

/**
 * Copy current alert state & latest sensor reading (thread-safe).
 */
void alert_manager_get_snapshot(alert_snapshot_t *out);

/**
 * Copy temperature trend history in degrees Celsius (oldest -> newest).
 * Returns number of samples written (up to max_len).
 */
size_t alert_manager_get_trend(float *out_buf, size_t max_len);

#ifdef __cplusplus
}
#endif
