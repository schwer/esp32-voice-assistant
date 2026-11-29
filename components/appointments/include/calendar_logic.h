// SPDX-License-Identifier: MIT
//
// Calendar arithmetic: parsing the dates Gemini sends and working out when repeating
// appointments happen. Pure logic, no ESP-IDF; tested in tests/host/test_calendar.c.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <time.h>

typedef enum { CAL_NONE, CAL_DAILY, CAL_WEEKLY, CAL_MONTHLY, CAL_YEARLY } cal_repeat_t;

/** "YYYY-MM-DD HH:MM", "YYYY-MM-DDTHH:MM[:SS]" or "YYYY-MM-DD" (all day, 00:00),
 *  in local time. Sets *all_day for the date-only form. */
bool cal_parse_datetime(const char *s, time_t *out, bool *all_day);
/** none/once, daily, weekly, monthly, yearly (NULL or "" = none). */
bool cal_parse_repeat(const char *s, cal_repeat_t *out);
const char *cal_repeat_name(cal_repeat_t r);
/**
 * The first occurrence of an appointment starting at `start` (repeating as `r`) that
 * begins at or after `from`. A monthly one on the 31st falls on the last day of shorter
 * months; a yearly one on 29 February falls on the 28th in other years. Returns 0 if a
 * one-off appointment is before `from`.
 */
time_t cal_next(time_t start, cal_repeat_t r, time_t from);
/** Like cal_next, every `interval` periods (e.g. every 2 weeks), and none after `until`
 *  (0 = no end). */
time_t cal_next_every(time_t start, cal_repeat_t r, int interval, time_t until, time_t from);
