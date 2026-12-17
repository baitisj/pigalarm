#pragma once

/*
 * net_time: the wall clock, set over the network (SNTP) once Wi-Fi is up and kept in step every
 * hour, shown in the time zone picked on the Date & Time page. The P4 has no battery-backed
 * clock, so after a restart the time is unknown until the first sync.
 *
 * Saved in NVS (namespace "net_time"): the zone (by its IANA name), 12 or 24 hour clock, and the
 * time server.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *id;             /* IANA name, e.g. "America/Los_Angeles" (what is saved) */
    const char *label;          /* for people, e.g. "Pacific (Los Angeles, Seattle)" */
    const char *posix;          /* the TZ string, e.g. "PST8PDT,M3.2.0,M11.1.0" */
} net_time_zone_t;

/* Load the settings and start SNTP (it waits for Wi-Fi by itself). After wifi_manager_init. */
esp_err_t net_time_init(void);

/* True once the clock has been set from the network since boot. */
bool net_time_is_synced(void);

/* True when the clock holds a real date: set from the network, or kept through a software restart. */
bool net_time_clock_valid(void);

/* When it was last set (0: never). */
time_t net_time_last_sync(void);

/* The time zones on offer, and the one in use (an index into them). */
size_t net_time_zone_count(void);
const net_time_zone_t *net_time_zone(size_t i);
size_t net_time_get_zone(void);
esp_err_t net_time_set_zone(size_t i);

bool net_time_get_24h(void);
esp_err_t net_time_set_24h(bool on);

/* The time server (a host name, e.g. pool.ntp.org): copied into buf. */
void net_time_get_server(char *buf, size_t len);
esp_err_t net_time_set_server(const char *host);

/* Ask the server again now (if Wi-Fi is up). */
void net_time_sync_now(void);

/* Local time, formatted for the screen; "--:--" / "" while the clock is unknown. */
void net_time_format_clock(char *buf, size_t len);          /* "3:42 PM" or "15:42" */
void net_time_format_date(char *buf, size_t len);           /* "Wed, Dec 16" */

/* A time of day for a chart's axis, from t's local time: "10PM" / "22:00" (hour on the hour),
 * "10:30" (12 h) / "22:30" otherwise. date: "12/16" (month/day). */
void net_time_format_axis(time_t t, char *hhmm, size_t hlen, char *date, size_t dlen);

#ifdef __cplusplus
}
#endif
