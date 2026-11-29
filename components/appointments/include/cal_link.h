// SPDX-License-Identifier: MIT
//
// Turning the calendar links people paste into an iCalendar feed address. Pure logic,
// tested in tests/host/test_calendar.c.
//   webcal://...                                   -> https://...
//   Google embed:  .../calendar/embed?src=ID&...   -> .../calendar/ical/ID/public/basic.ics
//   Google share:  .../calendar/u/0?cid=BASE64(ID) -> .../calendar/ical/ID/public/basic.ics
//   anything else (secret iCal address, .ics)      -> unchanged
// The public feed only works for calendars shared publicly.
#pragma once
#include <stdbool.h>
#include <stddef.h>

/** Writes the feed address to out. Returns false if it doesn't fit or isn't https/webcal.
 *  *google_public is set when the result is a Google public feed made from a page link. */
bool cal_link_to_feed(const char *link, char *out, size_t len, bool *google_public);
