// SPDX-License-Identifier: MIT
// Calendar arithmetic (components/appointments/calendar_logic.c).
#define _POSIX_C_SOURCE 200809L
#include <stdlib.h>
#include <string.h>
#include "test.h"
#include "calendar_logic.h"

static time_t at(int y, int mo, int d, int h, int mi)
{
    struct tm t = { .tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = d, .tm_hour = h, .tm_min = mi, .tm_isdst = -1 };
    return mktime(&t);
}

static void fields(time_t t, int *y, int *mo, int *d, int *h, int *mi)
{
    struct tm tm;
    localtime_r(&t, &tm);
    *y = tm.tm_year + 1900; *mo = tm.tm_mon + 1; *d = tm.tm_mday; *h = tm.tm_hour; *mi = tm.tm_min;
}

static void parses_dates_gemini_sends(void)
{
    time_t t;
    bool all;
    CHECK(cal_parse_datetime("2026-12-03 14:30", &t, &all) && !all && t == at(2026, 12, 3, 14, 30));
    CHECK(cal_parse_datetime("2026-12-03T14:30", &t, &all) && t == at(2026, 12, 3, 14, 30));
    CHECK(cal_parse_datetime("2026-12-03T14:30:00", &t, &all) && t == at(2026, 12, 3, 14, 30));
    CHECK(cal_parse_datetime("2026-12-25", &t, &all) && all && t == at(2026, 12, 25, 0, 0));
    CHECK(!cal_parse_datetime("2026-04-31", &t, &all));             // no such day
    CHECK(!cal_parse_datetime("2026-13-01", &t, &all));
    CHECK(!cal_parse_datetime("3 Dec 2pm", &t, &all));
    CHECK(!cal_parse_datetime("2026-12-03 25:00", &t, &all));
    CHECK(!cal_parse_datetime("2026-12-03 14:30 tomorrow", &t, &all));
    CHECK(!cal_parse_datetime(NULL, &t, &all));
    cal_repeat_t r;
    CHECK(cal_parse_repeat(NULL, &r) && r == CAL_NONE);
    CHECK(cal_parse_repeat("Weekly", &r) && r == CAL_WEEKLY);
    CHECK(cal_parse_repeat("annually", &r) && r == CAL_YEARLY);
    CHECK(!cal_parse_repeat("fortnightly", &r));
    CHECK(!strcmp(cal_repeat_name(CAL_MONTHLY), "monthly"));
}

static void one_offs_and_weekly(void)
{
    time_t dentist = at(2026, 12, 3, 14, 30);
    CHECK(cal_next(dentist, CAL_NONE, at(2026, 12, 1, 0, 0)) == dentist);
    CHECK(cal_next(dentist, CAL_NONE, at(2026, 12, 4, 0, 0)) == 0);   // past one-off
    time_t yoga = at(2026, 11, 2, 18, 0);                              // a Monday
    time_t n = cal_next(yoga, CAL_WEEKLY, at(2026, 11, 29, 12, 0));
    int y, mo, d, h, mi;
    fields(n, &y, &mo, &d, &h, &mi);
    CHECK(y == 2026 && mo == 11 && d == 30 && h == 18 && mi == 0);      // next Monday
    CHECK(cal_next(yoga, CAL_WEEKLY, at(2026, 11, 30, 18, 0)) == at(2026, 11, 30, 18, 0));   // at = included
}

static void month_ends_leap_days_and_dst(void)
{
    int y, mo, d, h, mi;
    time_t rent = at(2026, 1, 31, 9, 0);
    fields(cal_next(rent, CAL_MONTHLY, at(2026, 2, 1, 0, 0)), &y, &mo, &d, &h, &mi);
    CHECK(mo == 2 && d == 28 && h == 9);                               // last day of February
    fields(cal_next(rent, CAL_MONTHLY, at(2026, 3, 1, 0, 0)), &y, &mo, &d, &h, &mi);
    CHECK(mo == 3 && d == 31);                                         // back to the 31st
    time_t leap = at(2028, 2, 29, 0, 0);                               // birthday on 29 Feb
    fields(cal_next(leap, CAL_YEARLY, at(2029, 1, 1, 0, 0)), &y, &mo, &d, &h, &mi);
    CHECK(y == 2029 && mo == 2 && d == 28);
    fields(cal_next(leap, CAL_YEARLY, at(2031, 3, 1, 0, 0)), &y, &mo, &d, &h, &mi);
    CHECK(y == 2032 && mo == 2 && d == 29);
    // Daily 07:00 stays 07:00 across the change to summer time (EST5EDT: 8 March 2026).
    time_t walk = at(2026, 3, 1, 7, 0);
    fields(cal_next(walk, CAL_DAILY, at(2026, 3, 9, 0, 0)), &y, &mo, &d, &h, &mi);
    CHECK(mo == 3 && d == 9 && h == 7 && mi == 0);
    // Far in the future: still exact, and no runaway loop.
    fields(cal_next(walk, CAL_DAILY, at(2030, 6, 15, 12, 0)), &y, &mo, &d, &h, &mi);
    CHECK(y == 2030 && mo == 6 && d == 16 && h == 7);
    fields(cal_next(rent, CAL_YEARLY, at(2090, 2, 1, 0, 0)), &y, &mo, &d, &h, &mi);
    CHECK(y == 2091 && mo == 1 && d == 31);
}

int main(void)
{
    setenv("TZ", "EST5EDT,M3.2.0,M11.1.0", 1);
    tzset();
    RUN(parses_dates_gemini_sends);
    RUN(one_offs_and_weekly);
    RUN(month_ends_leap_days_and_dst);
    TEST_MAIN_END("calendar");
}
