// SPDX-License-Identifier: MIT
#define _POSIX_C_SOURCE 200809L          // localtime_r, strcasecmp
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "calendar_logic.h"

bool cal_parse_datetime(const char *s, time_t *out, bool *all_day)
{
    int y, mo, d, h = 0, mi = 0, sec = 0;
    char sep = 0, extra = 0;
    if (!s) return false;
    int n = sscanf(s, "%4d-%2d-%2d%c%2d:%2d:%2d%c", &y, &mo, &d, &sep, &h, &mi, &sec, &extra);
    size_t len = strlen(s);
    bool date_only = n == 3 && len == 10;                        // nothing after the date
    if (!(date_only || (n == 6 && len == 16) || (n == 7 && len == 19))) return false;
    if (!date_only && sep != ' ' && sep != 'T') return false;
    if (y < 2020 || y > 2100 || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || sec > 59) return false;
    struct tm t = { .tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = d, .tm_hour = h, .tm_min = mi,
                    .tm_sec = sec, .tm_isdst = -1 };
    time_t when = mktime(&t);
    if (when == (time_t)-1 || t.tm_mday != d) return false;     // e.g. 31 April
    *out = when;
    if (all_day) *all_day = date_only;
    return true;
}

bool cal_parse_repeat(const char *s, cal_repeat_t *out)
{
    if (!s || !*s || !strcasecmp(s, "none") || !strcasecmp(s, "once")) { *out = CAL_NONE; return true; }
    if (!strcasecmp(s, "daily")) { *out = CAL_DAILY; return true; }
    if (!strcasecmp(s, "weekly")) { *out = CAL_WEEKLY; return true; }
    if (!strcasecmp(s, "monthly")) { *out = CAL_MONTHLY; return true; }
    if (!strcasecmp(s, "yearly") || !strcasecmp(s, "annually")) { *out = CAL_YEARLY; return true; }
    return false;
}

const char *cal_repeat_name(cal_repeat_t r)
{
    static const char *const names[] = { "none", "daily", "weekly", "monthly", "yearly" };
    return r <= CAL_YEARLY ? names[r] : "none";
}

static int days_in_month(int year, int mon)       // mon 0..11
{
    static const int d[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return mon == 1 && leap ? 29 : d[mon];
}

/** The k-th occurrence after the first, keeping the local time of day (DST-safe). */
static time_t nth(const struct tm *first, cal_repeat_t r, long k)
{
    struct tm t = *first;
    t.tm_isdst = -1;
    switch (r) {
    case CAL_DAILY:  t.tm_mday += k; break;
    case CAL_WEEKLY: t.tm_mday += 7 * k; break;
    case CAL_MONTHLY: {
        long m = t.tm_mon + k;
        t.tm_year += (int)(m / 12);
        t.tm_mon = (int)(m % 12);
        int dim = days_in_month(t.tm_year + 1900, t.tm_mon);
        if (t.tm_mday > dim) t.tm_mday = dim;        // the 31st -> last day of the month
        break;
    }
    case CAL_YEARLY: {
        t.tm_year += (int)k;
        int dim = days_in_month(t.tm_year + 1900, t.tm_mon);
        if (t.tm_mday > dim) t.tm_mday = dim;        // 29 Feb -> 28 Feb
        break;
    }
    default: break;
    }
    return mktime(&t);
}

time_t cal_next(time_t start, cal_repeat_t r, time_t from)
{
    return cal_next_every(start, r, 1, 0, from);
}

time_t cal_next_every(time_t start, cal_repeat_t r, int interval, time_t until, time_t from)
{
    if (interval < 1) interval = 1;
    if (start >= from) return until && start > until ? 0 : start;
    if (r == CAL_NONE) return 0;
    struct tm first;
    localtime_r(&start, &first);
    // Estimate how many repeats have passed, then step to the first one at/after `from`.
    double span = difftime(from, start);
    long k = 0;
    switch (r) {
    case CAL_DAILY:   k = (long)(span / 86400.0) - 1; break;
    case CAL_WEEKLY:  k = (long)(span / (7 * 86400.0)) - 1; break;
    case CAL_MONTHLY: k = (long)(span / (31 * 86400.0)) - 1; break;
    case CAL_YEARLY:  k = (long)(span / (366 * 86400.0)) - 1; break;
    default: break;
    }
    k = k / interval * interval;
    if (k < 0) k = 0;
    for (int guard = 0; guard < 400; guard++, k += interval) {
        time_t t = nth(&first, r, k);
        if (until && t > until) return 0;
        if (t >= from) return t;
    }
    return 0;
}
