// SPDX-License-Identifier: MIT
//
// A small iCalendar (.ics) reader for subscribed calendars (Google, Outlook, iCloud...).
// Pure logic, tested in tests/host/test_calendar.c. Supports folded lines, DTSTART/DTEND
// as UTC (Z), local or with a TZID (read as the board's local time), all-day dates,
// DURATION, RRULE FREQ=DAILY/WEEKLY/MONTHLY/YEARLY with INTERVAL, BYDAY (weekly),
// UNTIL and COUNT. Cancelled events and edited single repeats (RECURRENCE-ID) are skipped.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <time.h>
#include "calendar_logic.h"

typedef struct {
    char summary[96];
    char location[64];
    time_t start, end;          // end 0 = unspecified
    bool all_day;
    cal_repeat_t repeat;
    int interval;               // every N periods (1 = every)
    time_t until;               // last possible start (0 = forever)
} ics_event_t;

typedef void (*ics_event_cb)(const ics_event_t *e, void *ctx);

/** Parse `len` bytes of iCalendar text; calls cb for every event (a weekly event on several
 *  weekdays comes as one event per weekday). Returns the number of events reported. */
int ics_parse(const char *text, size_t len, ics_event_cb cb, void *ctx);
