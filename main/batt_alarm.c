#include "batt_alarm.h"

#include <stdio.h>

batt_change_t batt_alarm_eval(bool low, uint8_t soc_pct, uint16_t cv, const batt_limits_t *lim, bool *by_volts)
{
    bool pct_low = lim->min_pct > 0 && soc_pct <= lim->min_pct;
    bool volt_low = lim->min_cv > 0 && cv <= lim->min_cv;
    if (by_volts) {
        *by_volts = volt_low;
    }
    if (!low) {
        return (pct_low || volt_low) ? BATT_GO_LOW : BATT_STAY;
    }
    bool pct_ok = lim->min_pct == 0 || soc_pct >= lim->min_pct + lim->hyst_pct;
    bool volt_ok = lim->min_cv == 0 || cv >= lim->min_cv + lim->hyst_cv;
    return (pct_ok && volt_ok) ? BATT_GO_OK : BATT_STAY;
}

size_t batt_alarm_line(char *out, size_t size, bool low, uint8_t soc_pct, uint16_t cv,
                       const batt_limits_t *lim, bool by_volts)
{
    unsigned v = cv > 9999u ? 9999u : cv;
    unsigned soc = soc_pct > 100u ? 100u : soc_pct;
    bool vmin = by_volts || (lim->min_pct == 0 && lim->min_cv > 0);
    unsigned m = lim->min_cv > 9999u ? 9999u : lim->min_cv;
    int n;
    if (vmin) {
        n = snprintf(out, size, "BATT %s SOC=%u V=%u.%02u VMIN=%u.%02u\n", low ? "LOW" : "OK", soc, v / 100u,
                     v % 100u, m / 100u, m % 100u);
    } else {
        n = snprintf(out, size, "BATT %s SOC=%u MIN=%u V=%u.%02u\n", low ? "LOW" : "OK", soc,
                     (unsigned)lim->min_pct, v / 100u, v % 100u);
    }
    return n > 0 ? (size_t)n - 1 : 0;
}
