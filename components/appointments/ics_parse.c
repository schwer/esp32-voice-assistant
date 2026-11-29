// SPDX-License-Identifier: MIT
#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "ics_parse.h"

/** Days since 1970-01-01 for a civil date (UTC arithmetic, no time zone involved). */
static long days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    long yoe = y - era * 400;
    long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

/** "20261203T143000Z" (UTC), "20261203T143000" (local) or "20261203" (date, local midnight). */
static bool parse_dt(const char *v, time_t *out, bool *date_only)
{
    int y, mo, d, h = 0, mi = 0, s = 0;
    size_t len = strlen(v);
    if (len < 8 || sscanf(v, "%4d%2d%2d", &y, &mo, &d) != 3) return false;
    if (mo < 1 || mo > 12 || d < 1 || d > 31) return false;
    *date_only = len == 8;
    if (!*date_only && (len < 15 || v[8] != 'T' || sscanf(v + 9, "%2d%2d%2d", &h, &mi, &s) != 3)) return false;
    if (!*date_only && v[len - 1] == 'Z') {
        *out = (time_t)(days_from_civil(y, mo, d) * 86400L + h * 3600L + mi * 60L + s);
        return true;
    }
    struct tm t = { .tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = d, .tm_hour = h, .tm_min = mi,
                    .tm_sec = s, .tm_isdst = -1 };
    *out = mktime(&t);
    return *out != (time_t)-1;
}

/** "PT1H30M", "P1D", "PT45M" -> seconds (0 if not understood). */
static long parse_duration(const char *v)
{
    long total = 0, n = 0;
    bool time_part = false;
    if (*v == '-' || *v == '+') v++;
    if (*v++ != 'P') return 0;
    for (; *v; v++) {
        if (isdigit((unsigned char)*v)) { n = n * 10 + (*v - '0'); continue; }
        switch (*v) {
        case 'T': time_part = true; break;
        case 'W': total += n * 7 * 86400; break;
        case 'D': total += n * 86400; break;
        case 'H': total += n * 3600; break;
        case 'M': total += time_part ? n * 60 : 0; break;
        case 'S': total += n; break;
        default: return 0;
        }
        n = 0;
    }
    return total;
}

static void unescape(const char *v, char *out, size_t len)
{
    size_t o = 0;
    for (; *v && o + 1 < len; v++) {
        if (*v == '\\' && v[1]) {
            v++;
            out[o++] = (*v == 'n' || *v == 'N') ? ' ' : *v;
        } else {
            out[o++] = *v;
        }
    }
    out[o] = 0;
}

typedef struct {
    ics_event_t e;
    bool in_event, cancelled, override, has_dur;
    long duration;
    int count;
    unsigned byday;             // bit per weekday (0 = Sunday)
    char rrule[160];
} state_t;

static const char *const WD[7] = { "SU", "MO", "TU", "WE", "TH", "FR", "SA" };

static void rrule(state_t *st)
{
    char buf[160];
    snprintf(buf, sizeof(buf), "%s", st->rrule);
    bool simple = true;
    for (char *part = strtok(buf, ";"); part; part = strtok(NULL, ";")) {
        char *eq = strchr(part, '=');
        if (!eq) continue;
        *eq = 0;
        const char *k = part, *v = eq + 1;
        if (!strcasecmp(k, "FREQ")) {
            if (!strcasecmp(v, "DAILY")) st->e.repeat = CAL_DAILY;
            else if (!strcasecmp(v, "WEEKLY")) st->e.repeat = CAL_WEEKLY;
            else if (!strcasecmp(v, "MONTHLY")) st->e.repeat = CAL_MONTHLY;
            else if (!strcasecmp(v, "YEARLY")) st->e.repeat = CAL_YEARLY;
            else simple = false;
        } else if (!strcasecmp(k, "INTERVAL")) {
            st->e.interval = atoi(v) > 0 ? atoi(v) : 1;
        } else if (!strcasecmp(k, "UNTIL")) {
            bool d;
            time_t t;
            if (parse_dt(v, &t, &d)) st->e.until = d ? t + 86399 : t;
        } else if (!strcasecmp(k, "COUNT")) {
            st->count = atoi(v);
        } else if (!strcasecmp(k, "BYDAY")) {
            char days[64];
            snprintf(days, sizeof(days), "%s", v);
            for (char *d = days; *d;) {
                char *comma = strchr(d, ',');
                if (comma) *comma = 0;
                bool found = false;
                for (int w = 0; w < 7; w++) {
                    if (!strcasecmp(d, WD[w])) { st->byday |= 1u << w; found = true; }
                }
                if (!found) simple = false;          // e.g. "-1FR" (last Friday)
                if (!comma) break;
                d = comma + 1;
            }
        } else if (strcasecmp(k, "WKST") != 0) {
            simple = false;                          // BYMONTHDAY, BYSETPOS...: not supported
        }
    }
    if (!simple || (st->byday && st->e.repeat != CAL_WEEKLY)) {
        st->e.repeat = CAL_NONE;                     // keep just the first occurrence
        st->byday = 0;
    }
}

static int finish(state_t *st, ics_event_cb cb, void *ctx)
{
    if (st->cancelled || st->override || !st->e.start || !st->e.summary[0]) return 0;
    if (!st->e.end && st->has_dur) st->e.end = st->e.start + st->duration;
    if (!st->e.end && st->e.all_day) st->e.end = st->e.start + 86400;
    if (st->rrule[0]) rrule(st);
    if (st->e.interval < 1) st->e.interval = 1;
    int sent = 0;
    if (st->byday) {
        struct tm t;
        localtime_r(&st->e.start, &t);
        long dur = st->e.end > st->e.start ? st->e.end - st->e.start : 0;
        for (int w = 0; w < 7; w++) {
            if (!(st->byday & (1u << w))) continue;
            ics_event_t one = st->e;
            struct tm s = t;
            s.tm_mday += (w - t.tm_wday + 7) % 7;    // first such weekday from the start
            s.tm_isdst = -1;
            one.start = mktime(&s);
            one.end = dur ? one.start + dur : 0;
            if (st->count > 0 && !one.until) {
                // COUNT spans all the weekdays: an upper bound of count weeks is close enough.
                one.until = cal_next_every(one.start, CAL_WEEKLY, one.interval, 0,
                                           one.start + (long)(st->count - 1) * 7 * 86400 * one.interval);
            }
            cb(&one, ctx);
            sent++;
        }
        return sent;
    }
    if (st->count > 0 && st->e.repeat && !st->e.until) {
        time_t t = st->e.start;
        for (int i = 1; i < st->count && t; i++) t = cal_next_every(st->e.start, st->e.repeat, st->e.interval, 0, t + 1);
        st->e.until = t ? t : st->e.start;
    }
    cb(&st->e, ctx);
    return 1;
}

int ics_parse(const char *text, size_t len, ics_event_cb cb, void *ctx)
{
    state_t st;
    memset(&st, 0, sizeof(st));
    char line[1024];
    size_t i = 0;
    int events = 0;
    while (i < len) {
        // One logical line: physical lines joined where the next starts with a space/tab.
        size_t o = 0;
        while (i < len) {
            char c = text[i];
            if (c == '\r') { i++; continue; }
            if (c == '\n') {
                if (i + 1 < len && (text[i + 1] == ' ' || text[i + 1] == '\t')) { i += 2; continue; }
                i++;
                break;
            }
            if (o + 1 < sizeof(line)) line[o++] = c;
            i++;
        }
        line[o] = 0;
        char *colon = strchr(line, ':');
        if (!colon) continue;
        *colon = 0;
        char *name = line, *value = colon + 1;
        char *params = strchr(name, ';');
        if (params) *params++ = 0;
        if (!strcasecmp(name, "BEGIN") && !strcasecmp(value, "VEVENT")) {
            memset(&st, 0, sizeof(st));
            st.in_event = true;
            st.e.interval = 1;
            continue;
        }
        if (!st.in_event) continue;
        if (!strcasecmp(name, "END") && !strcasecmp(value, "VEVENT")) {
            events += finish(&st, cb, ctx);
            st.in_event = false;
        } else if (!strcasecmp(name, "SUMMARY")) {
            unescape(value, st.e.summary, sizeof(st.e.summary));
        } else if (!strcasecmp(name, "LOCATION")) {
            unescape(value, st.e.location, sizeof(st.e.location));
        } else if (!strcasecmp(name, "DTSTART")) {
            bool d;
            if (parse_dt(value, &st.e.start, &d)) st.e.all_day = d;   // a bare date (VALUE=DATE)
        } else if (!strcasecmp(name, "DTEND")) {
            bool d;
            parse_dt(value, &st.e.end, &d);
        } else if (!strcasecmp(name, "DURATION")) {
            st.duration = parse_duration(value);
            st.has_dur = st.duration > 0;
        } else if (!strcasecmp(name, "RRULE")) {
            snprintf(st.rrule, sizeof(st.rrule), "%s", value);
        } else if (!strcasecmp(name, "STATUS") && !strcasecmp(value, "CANCELLED")) {
            st.cancelled = true;
        } else if (!strcasecmp(name, "RECURRENCE-ID")) {
            st.override = true;
        }
    }
    return events;
}
