// SPDX-License-Identifier: MIT
// Calendar arithmetic (components/appointments/calendar_logic.c).
#define _POSIX_C_SOURCE 200809L
#include <stdlib.h>
#include <string.h>
#include "test.h"
#include "calendar_logic.h"
#include "ics_parse.h"
#include "cal_link.h"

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

static void every_two_weeks_and_until(void)
{
    time_t first = at(2026, 11, 2, 18, 0);                       // Monday
    int y, mo, d, h, mi;
    fields(cal_next_every(first, CAL_WEEKLY, 2, 0, at(2026, 11, 10, 0, 0)), &y, &mo, &d, &h, &mi);
    CHECK(mo == 11 && d == 16);                                   // not the 9th: every other week
    fields(cal_next_every(first, CAL_WEEKLY, 2, 0, at(2026, 12, 25, 0, 0)), &y, &mo, &d, &h, &mi);
    CHECK(y == 2026 && mo == 12 && d == 28);
    CHECK(cal_next_every(first, CAL_WEEKLY, 1, at(2026, 11, 20, 0, 0), at(2026, 11, 21, 0, 0)) == 0);   // after UNTIL
    CHECK(cal_next_every(first, CAL_WEEKLY, 1, at(2026, 11, 20, 0, 0), at(2026, 11, 10, 0, 0)) == at(2026, 11, 16, 18, 0));
}

#define MAX_EV 16
typedef struct { ics_event_t e[MAX_EV]; int n; } events_t;
static void collect(const ics_event_t *e, void *ctx)
{
    events_t *ev = ctx;
    if (ev->n < MAX_EV) ev->e[ev->n++] = *e;
}
static const ics_event_t *named(events_t *ev, const char *s)
{
    for (int i = 0; i < ev->n; i++) if (!strcmp(ev->e[i].summary, s)) return &ev->e[i];
    return NULL;
}

static void reads_a_google_calendar_export(void)
{
    static const char ics[] =
        "BEGIN:VCALENDAR\r\nPRODID:-//Google Inc//Google Calendar 70.9054//EN\r\nVERSION:2.0\r\n"
        "BEGIN:VTIMEZONE\r\nTZID:America/New_York\r\nBEGIN:STANDARD\r\nDTSTART:19701101T020000\r\nEND:STANDARD\r\nEND:VTIMEZONE\r\n"
        "BEGIN:VEVENT\r\nDTSTART:20261203T193000Z\r\nDTEND:20261203T203000Z\r\nSUMMARY:Dentist\\, Dr. Lee\r\n"
        "LOCATION:12 Main St\r\nEND:VEVENT\r\n"
        "BEGIN:VEVENT\r\nDTSTART;VALUE=DATE:20261225\r\nDTEND;VALUE=DATE:20261226\r\nRRULE:FREQ=YEARLY\r\n"
        "SUMMARY:Christmas\r\nEND:VEVENT\r\n"
        "BEGIN:VEVENT\r\nDTSTART;TZID=America/New_York:20261102T180000\r\nDURATION:PT1H30M\r\n"
        "RRULE:FREQ=WEEKLY;INTERVAL=2;BYDAY=MO,WE;UNTIL=20270101T000000Z\r\nSUMMARY:Yoga with a very long title that \r\n"
        " Google folds onto the next line\r\nEND:VEVENT\r\n"
        "BEGIN:VEVENT\r\nDTSTART:20261210T150000Z\r\nSUMMARY:Called off\r\nSTATUS:CANCELLED\r\nEND:VEVENT\r\n"
        "BEGIN:VEVENT\r\nDTSTART;TZID=America/New_York:20261116T180000\r\nRECURRENCE-ID;TZID=America/New_York:20261116T180000\r\n"
        "SUMMARY:Yoga with a very long title that Google folds onto the next line\r\nEND:VEVENT\r\n"
        "BEGIN:VEVENT\r\nDTSTART:20261201T090000\r\nRRULE:FREQ=DAILY;COUNT=3\r\nSUMMARY:Pills\r\nEND:VEVENT\r\n"
        "BEGIN:VEVENT\r\nDTSTART:20261127T120000\r\nRRULE:FREQ=MONTHLY;BYDAY=-1FR\r\nSUMMARY:Last Friday lunch\r\nEND:VEVENT\r\n"
        "END:VCALENDAR\r\n";
    events_t ev = {0};
    int n = ics_parse(ics, sizeof(ics) - 1, collect, &ev);
    CHECK(n == ev.n && n == 6);              // dentist, Christmas, yoga x2 (Mon, Wed), pills, lunch
    const ics_event_t *e = named(&ev, "Dentist, Dr. Lee");          // unescaped
    CHECK(e && e->start == at(2026, 12, 3, 14, 30) && e->end == at(2026, 12, 3, 15, 30));   // UTC -> local
    CHECK(e && !strcmp(e->location, "12 Main St") && !e->all_day && e->repeat == CAL_NONE);
    e = named(&ev, "Christmas");
    CHECK(e && e->all_day && e->repeat == CAL_YEARLY && e->start == at(2026, 12, 25, 0, 0));
    int yoga = 0;
    for (int i = 0; i < ev.n; i++) {
        if (strcmp(ev.e[i].summary, "Yoga with a very long title that Google folds onto the next line")) continue;
        yoga++;
        CHECK(ev.e[i].repeat == CAL_WEEKLY && ev.e[i].interval == 2 && ev.e[i].until);
        CHECK(ev.e[i].end - ev.e[i].start == 90 * 60);              // DURATION
        struct tm t;
        localtime_r(&ev.e[i].start, &t);
        CHECK((t.tm_wday == 1 && t.tm_mday == 2) || (t.tm_wday == 3 && t.tm_mday == 4));   // Mon 2, Wed 4 Nov
        CHECK(t.tm_hour == 18);
    }
    CHECK(yoga == 2);
    CHECK(!named(&ev, "Called off"));                               // cancelled
    e = named(&ev, "Pills");
    CHECK(e && e->repeat == CAL_DAILY && e->until == at(2026, 12, 3, 9, 0));   // COUNT=3
    e = named(&ev, "Last Friday lunch");
    CHECK(e && e->repeat == CAL_NONE);                              // rule not supported: first one only
}

static void survives_junk(void)
{
    events_t ev = {0};
    CHECK(ics_parse("", 0, collect, &ev) == 0);
    static const char junk[] = "BEGIN:VEVENT\nDTSTART:garbage\nSUMMARY:x\nEND:VEVENT\nnot ics at all\n:\n;;;\n";
    CHECK(ics_parse(junk, sizeof(junk) - 1, collect, &ev) == 0);
    char big[3000];
    memset(big, 'A', sizeof(big));
    memcpy(big, "BEGIN:VEVENT\nSUMMARY:", 21);
    CHECK(ics_parse(big, sizeof(big), collect, &ev) == 0);         // over-long line, no END: no crash
    static const char nolf[] = "BEGIN:VEVENT\nDTSTART:20261203T100000\nSUMMARY:No newline at end\nEND:VEVENT";
    CHECK(ics_parse(nolf, sizeof(nolf) - 1, collect, &ev) == 1);
}

static void turns_pasted_links_into_feeds(void)
{
    char out[300];
    bool pub;
    // Google embed link (what "Integrate calendar" shows): the calendar's public feed.
    CHECK(cal_link_to_feed("https://calendar.google.com/calendar/embed?src=jane.doe%40example.com&ctz=America%2FNew_York",
                           out, sizeof(out), &pub) && pub);
    CHECK(!strcmp(out, "https://calendar.google.com/calendar/ical/jane.doe%40example.com/public/basic.ics"));
    // Several calendars embedded: the first one.
    CHECK(cal_link_to_feed("https://calendar.google.com/calendar/embed?height=600&src=a%40example.com&src=b%40example.com",
                           out, sizeof(out), &pub) && pub);
    CHECK(strstr(out, "/ical/a%40example.com/public/basic.ics") != NULL);
    // Share link: cid is the calendar id in base64 ("jane.doe@example.com").
    CHECK(cal_link_to_feed("https://calendar.google.com/calendar/u/0?cid=amFuZS5kb2VAZXhhbXBsZS5jb20", out, sizeof(out), &pub) && pub);
    CHECK(!strcmp(out, "https://calendar.google.com/calendar/ical/jane.doe%40example.com/public/basic.ics"));
    // Group calendars: '#' and other characters are encoded in the path.
    CHECK(cal_link_to_feed("https://calendar.google.com/calendar/embed?src=en.usa%23holiday%40group.v.calendar.google.com",
                           out, sizeof(out), &pub) && pub);
    CHECK(!strcmp(out, "https://calendar.google.com/calendar/ical/en.usa%23holiday%40group.v.calendar.google.com/public/basic.ics"));
    // Secret iCal address and other feeds: unchanged.
    const char *secret = "https://calendar.google.com/calendar/ical/jane%40example.com/private-abc123/basic.ics";
    CHECK(cal_link_to_feed(secret, out, sizeof(out), &pub) && !pub && !strcmp(out, secret));
    CHECK(cal_link_to_feed("https://outlook.office365.com/owa/calendar/x/y/calendar.ics", out, sizeof(out), &pub) && !pub);
    CHECK(cal_link_to_feed("webcal://p01-caldav.icloud.com/published/2/abc", out, sizeof(out), &pub) &&
          !strcmp(out, "https://p01-caldav.icloud.com/published/2/abc"));
    // Not usable.
    CHECK(!cal_link_to_feed("http://example.com/cal.ics", out, sizeof(out), &pub));
    CHECK(!cal_link_to_feed("calendar.google.com/calendar/embed?src=x", out, sizeof(out), &pub));
    char tiny[20];
    CHECK(!cal_link_to_feed("https://calendar.google.com/calendar/embed?src=jane%40example.com", tiny, sizeof(tiny), &pub));
    CHECK(cal_link_to_feed("https://calendar.google.com/calendar/u/0?cid=!!!", out, sizeof(out), &pub) && !pub);   // bad base64: unchanged
}

int main(void)
{
    setenv("TZ", "EST5EDT,M3.2.0,M11.1.0", 1);
    tzset();
    RUN(parses_dates_gemini_sends);
    RUN(one_offs_and_weekly);
    RUN(month_ends_leap_days_and_dst);
    RUN(every_two_weeks_and_until);
    RUN(reads_a_google_calendar_export);
    RUN(survives_junk);
    RUN(turns_pasted_links_into_feeds);
    TEST_MAIN_END("calendar");
}
