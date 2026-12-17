#include "bms_disc.h"

#include <stdio.h>
#include <string.h>

/* JBD's own names: [DS]P, two digits for the cells, S ("DP04S007L4S120A", "SP04S020") */
static bool jbd_name(const uint8_t *s, size_t n)
{
    return n >= 5 && (s[0] == 'D' || s[0] == 'S') && s[1] == 'P' && s[2] >= '0' && s[2] <= '9' &&
           s[3] >= '0' && s[3] <= '9' && s[4] == 'S';
}

static bool prefix(const uint8_t *s, size_t n, const char *p)
{
    size_t k = strlen(p);
    return n >= k && memcmp(s, p, k) == 0;
}

bms_disc_guess_t bms_disc_guess(const uint8_t *name, size_t name_len, const uint16_t *uuids16, size_t n_uuids)
{
    for (size_t i = 0; uuids16 && i < n_uuids; i++) {
        if (uuids16[i] == 0xFF00 || uuids16[i] == 0xFF06) {
            return BMS_DISC_JBD;
        }
    }
    if (!name || name_len == 0) {
        return BMS_DISC_NONE;
    }
    if (jbd_name(name, name_len) || prefix(name, name_len, "JBD") || prefix(name, name_len, "xiaoxiang")) {
        return BMS_DISC_JBD;
    }
    if (prefix(name, name_len, "ECO")) {
        return BMS_DISC_ECO;
    }
    return BMS_DISC_NONE;
}

void bms_disc_clear(bms_disc_table_t *t)
{
    memset(t, 0, sizeof *t);
}

int bms_disc_find(const bms_disc_table_t *t, const uint8_t addr[6])
{
    for (size_t i = 0; i < t->n; i++) {
        if (memcmp(t->e[i].addr, addr, 6) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static void remove_at(bms_disc_table_t *t, size_t i)
{
    memmove(&t->e[i], &t->e[i + 1], (t->n - i - 1) * sizeof t->e[0]);
    t->n--;
}

/* room for one more: the device heard longest ago goes, any other device before a battery
 * (never one being read); false if every one is being read */
static bool make_room(bms_disc_table_t *t)
{
    int pick = -1;
    for (int pass = 0; pass < 2 && pick < 0; pass++) {
        for (size_t i = 0; i < t->n; i++) {
            const bms_disc_entry_t *e = &t->e[i];
            if (e->read == BMS_DISC_READ_BUSY || (pass == 0 && e->guess != BMS_DISC_NONE)) {
                continue;
            }
            if (pick < 0 || (int32_t)(e->seen_ms - t->e[pick].seen_ms) < 0) {
                pick = (int)i;
            }
        }
    }
    if (pick < 0) {
        return false;
    }
    remove_at(t, (size_t)pick);
    return true;
}

int bms_disc_heard(bms_disc_table_t *t, const uint8_t addr[6], uint8_t addr_type, const uint8_t *name,
                   size_t name_len, int8_t rssi, bool connectable, bms_disc_guess_t guess, bool battery,
                   bool keep_others, uint32_t now_ms)
{
    int i = bms_disc_find(t, addr);
    if (i < 0) {
        bool is_batt = guess != BMS_DISC_NONE || battery;
        if (!is_batt && (!keep_others || !name || name_len == 0)) {
            return -1;
        }
        if (t->n == BMS_DISC_MAX) {
            /* a new device that isn't a battery never pushes out a battery */
            bool any_other = false;
            for (size_t k = 0; k < t->n; k++) {
                any_other |= t->e[k].guess == BMS_DISC_NONE && t->e[k].read != BMS_DISC_READ_BUSY;
            }
            if ((!is_batt && !any_other) || !make_room(t)) {
                return -1;
            }
        }
        i = (int)t->n++;
        bms_disc_entry_t *e = &t->e[i];
        memset(e, 0, sizeof *e);
        memcpy(e->addr, addr, 6);
        e->first_ms = now_ms;
    }
    bms_disc_entry_t *e = &t->e[i];
    e->addr_type = addr_type;
    e->rssi = rssi;
    e->seen_ms = now_ms;
    e->adverts++;
    /* a scan response may carry no name or no flags: keep what the advertisement said */
    e->connectable |= connectable;
    if (name && name_len > 0) {
        size_t k = name_len < BMS_DISC_NAME_MAX - 1 ? name_len : BMS_DISC_NAME_MAX - 1;
        memcpy(e->name, name, k);
        e->name[k] = '\0';
    }
    if (guess != BMS_DISC_NONE) {
        e->guess = guess;
    } else if (battery && e->guess == BMS_DISC_NONE) {
        e->guess = BMS_DISC_JBD;            /* (the configured battery: tried as JBD, then ECO) */
    }
    return i;
}

void bms_disc_expire(bms_disc_table_t *t, uint32_t now_ms)
{
    for (size_t i = t->n; i-- > 0;) {
        const bms_disc_entry_t *e = &t->e[i];
        if (e->read != BMS_DISC_READ_BUSY && now_ms - e->seen_ms > BMS_DISC_FORGET_MS) {
            remove_at(t, i);
        }
    }
}

int bms_disc_next_read(const bms_disc_table_t *t, uint32_t now_ms, const uint8_t *skip)
{
    int pick = -1;
    for (size_t i = 0; i < t->n; i++) {
        const bms_disc_entry_t *e = &t->e[i];
        if (e->guess == BMS_DISC_NONE || !e->connectable || now_ms - e->seen_ms > BMS_DISC_FRESH_MS ||
            (skip && memcmp(e->addr, skip, 6) == 0)) {
            continue;
        }
        if (e->read == BMS_DISC_READ_BUSY ||
            (e->read == BMS_DISC_READ_OK && now_ms - e->read_ms < BMS_DISC_REREAD_MS) ||
            (e->read == BMS_DISC_READ_FAILED && now_ms - e->read_ms < BMS_DISC_RETRY_MS)) {
            continue;
        }
        /* never-read ones first, then the strongest */
        if (pick < 0) {
            pick = (int)i;
            continue;
        }
        const bms_disc_entry_t *p = &t->e[pick];
        bool e_new = e->read == BMS_DISC_READ_NONE, p_new = p->read == BMS_DISC_READ_NONE;
        if ((e_new && !p_new) || (e_new == p_new && e->rssi > p->rssi)) {
            pick = (int)i;
        }
    }
    return pick;
}

void bms_disc_addr_text(const uint8_t addr[6], char *out, size_t n)
{
    snprintf(out, n, "%02X:%02X:%02X:%02X:%02X:%02X", addr[5], addr[4], addr[3], addr[2], addr[1], addr[0]);
}

void bms_disc_label(const uint8_t addr[6], char *out, size_t n)
{
    snprintf(out, n, "BATT_%02X%02X", addr[1], addr[0]);
}
