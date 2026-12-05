// SPDX-License-Identifier: MIT
// Timers, alarms and stopwatch with a fake clock (components/clock/clock_engine.c):
// when things ring, what the clock tools accept and answer, and saving alarms.
#define _POSIX_C_SOURCE 200809L
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "clock_engine.h"
#include "test.h"

#define SEC 1000000LL                                // microseconds

static time_t local(int y, int mo, int d, int h, int mi, int s)
{
    struct tm t = { .tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = d, .tm_hour = h, .tm_min = mi, .tm_sec = s,
                    .tm_isdst = -1 };
    return mktime(&t);
}

// A fake clock: monotonic microseconds since boot plus the wall clock, moved together.
static clk_now_t at(int64_t us, time_t wall, bool valid) { return (clk_now_t){ .now_us = us, .wall = wall, .valid = valid }; }
static clk_now_t later(clk_now_t n, double secs)
{
    n.now_us += (int64_t)(secs * SEC);
    n.wall += (time_t)secs;
    return n;
}

static bool g_changed;

/** Run a tool with JSON arguments; the caller frees the result. */
static cJSON *tool(clk_engine_t *e, const char *name, const char *args_json, clk_now_t now)
{
    cJSON *args = cJSON_Parse(args_json ? args_json : "{}");
    cJSON *r = clk_engine_tool(e, name, args, now, &g_changed);
    cJSON_Delete(args);
    return r;
}

static bool is_error(const cJSON *r) { return cJSON_GetObjectItem(r, "error") != NULL; }
static const char *str(const cJSON *r, const char *k) { const char *s = cJSON_GetStringValue(cJSON_GetObjectItem(r, k)); return s ? s : ""; }
static double num(const cJSON *r, const char *k) { return cJSON_GetNumberValue(cJSON_GetObjectItem(r, k)); }

/** Tool call that must succeed (result discarded). */
static void ok(clk_engine_t *e, const char *name, const char *args_json, clk_now_t now)
{
    cJSON *r = tool(e, name, args_json, now);
    CHECK(r && !is_error(r));
    if (r && is_error(r)) printf("    %s %s -> %s\n", name, args_json, str(r, "error"));
    cJSON_Delete(r);
}

/** Tool call that must fail with an error containing `words`. */
static void refused(clk_engine_t *e, const char *name, const char *args_json, clk_now_t now, const char *words)
{
    cJSON *r = tool(e, name, args_json, now);
    CHECK(r && is_error(r) && strstr(str(r, "error"), words));
    if (!(r && is_error(r) && strstr(str(r, "error"), words))) printf("    %s %s: expected \"%s\"\n", name, args_json, words);
    cJSON_Delete(r);
}

static const time_t *g_mon;                          // Monday 2026-11-16 22:00 local
static clk_now_t monday_night(void) { return at(1000 * SEC, *g_mon, true); }

static void expect_wall(time_t when, int y, int mo, int d, int h, int mi)
{
    struct tm t;
    localtime_r(&when, &t);
    bool same = t.tm_year + 1900 == y && t.tm_mon + 1 == mo && t.tm_mday == d && t.tm_hour == h && t.tm_min == mi;
    CHECK(same);
    if (!same) printf("    got %04d-%02d-%02d %02d:%02d\n", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min);
}

// ---------------------------------------------------------------- timers

static void timer_rings_on_time(void)
{
    clk_engine_t e;
    clk_engine_init(&e);
    clk_now_t t0 = monday_night();
    ok(&e, "set_timer", "{\"seconds\":600,\"label\":\"pasta\"}", t0);
    CHECK(e.n_timers == 1);
    CHECK(clk_engine_tick(&e, later(t0, 599.75), false).kind == CLK_RING_NONE);
    CHECK(e.n_timers == 1);
    clk_tick_result_t r = clk_engine_tick(&e, later(t0, 600), false);
    CHECK(r.kind == CLK_RING_TIMER && strcmp(r.label, "pasta") == 0);
    CHECK(!r.alarms_changed);                        // timers aren't saved
    CHECK(e.n_timers == 0);
    CHECK(clk_engine_tick(&e, later(t0, 601), false).kind == CLK_RING_NONE);   // rings once
}

static void timers_ring_one_at_a_time(void)
{
    clk_engine_t e;
    clk_engine_init(&e);
    clk_now_t t0 = monday_night();
    ok(&e, "set_timer", "{\"seconds\":10,\"label\":\"eggs\"}", t0);
    ok(&e, "set_timer", "{\"seconds\":10,\"label\":\"toast\"}", t0);
    clk_tick_result_t r1 = clk_engine_tick(&e, later(t0, 10), false);
    CHECK(r1.kind == CLK_RING_TIMER && e.n_timers == 1);
    // While the first rings, the second waits (it is late, not lost).
    CHECK(clk_engine_tick(&e, later(t0, 11), true).kind == CLK_RING_NONE);
    CHECK(e.n_timers == 1);
    clk_tick_result_t r2 = clk_engine_tick(&e, later(t0, 40), false);
    CHECK(r2.kind == CLK_RING_TIMER && e.n_timers == 0);
    CHECK(strcmp(r1.label, r2.label) != 0);
}

static void timer_limits(void)
{
    clk_engine_t e;
    clk_engine_init(&e);
    clk_now_t t0 = monday_night();
    refused(&e, "set_timer", "{\"seconds\":0}", t0, "1 second to 24 hours");
    refused(&e, "set_timer", "{\"seconds\":0.5}", t0, "1 second to 24 hours");
    refused(&e, "set_timer", "{\"seconds\":86401}", t0, "1 second to 24 hours");
    refused(&e, "set_timer", "{}", t0, "1 second to 24 hours");
    CHECK(e.n_timers == 0);
    ok(&e, "set_timer", "{\"seconds\":86400}", t0);
    ok(&e, "set_timer", "{\"seconds\":\"90\"}", t0);    // Gemini sometimes sends numbers as text
    CHECK(e.n_timers == 2 && e.timers[1].end_us == t0.now_us + 90 * SEC);
    for (int i = 2; i < CLK_MAX_TIMERS; i++) ok(&e, "set_timer", "{\"seconds\":60}", t0);
    refused(&e, "set_timer", "{\"seconds\":60}", t0, "Too many timers");
    CHECK(e.n_timers == CLK_MAX_TIMERS);
}

static void timer_time_left(void)
{
    clk_engine_t e;
    clk_engine_init(&e);
    clk_now_t t0 = monday_night();
    cJSON *r = tool(&e, "set_timer", "{\"seconds\":600}", t0);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(r, "set")) && num(r, "seconds_left") == 600);
    CHECK(strcmp(str(r, "time_left"), "10:00") == 0);
    cJSON_Delete(r);
    r = tool(&e, "list_timers", NULL, later(t0, 0.5));
    const cJSON *t = cJSON_GetArrayItem(cJSON_GetObjectItem(r, "timers"), 0);
    CHECK(num(t, "seconds_left") == 600);                // rounds up: never says 0 while running
    cJSON_Delete(r);
    r = tool(&e, "list_timers", NULL, later(t0, 599.25));
    t = cJSON_GetArrayItem(cJSON_GetObjectItem(r, "timers"), 0);
    CHECK(num(t, "seconds_left") == 1 && strcmp(str(t, "time_left"), "0:01") == 0);
    cJSON_Delete(r);
}

static void cancelling_timers(void)
{
    clk_engine_t e;
    clk_engine_init(&e);
    clk_now_t t0 = monday_night();
    refused(&e, "cancel_timer", "{}", t0, "No timers are running");
    ok(&e, "set_timer", "{\"seconds\":60,\"label\":\"Pasta\"}", t0);
    ok(&e, "cancel_timer", "{}", t0);                   // "cancel the timer": the only one
    CHECK(e.n_timers == 0);

    ok(&e, "set_timer", "{\"seconds\":60,\"label\":\"pasta\"}", t0);
    ok(&e, "set_timer", "{\"seconds\":120,\"label\":\"rice\"}", t0);
    refused(&e, "cancel_timer", "{}", t0, "ask which one");      // two running: ask
    refused(&e, "cancel_timer", "{\"label\":\"soup\"}", t0, "ask which one");
    CHECK(e.n_timers == 2);
    cJSON *r = tool(&e, "cancel_timer", "{\"label\":\"RICE\"}", t0);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(r, "cancelled")) && strcmp(str(r, "label"), "rice") == 0);
    cJSON_Delete(r);
    CHECK(e.n_timers == 1 && strcmp(e.timers[0].label, "pasta") == 0);
    // The cancelled timer never rings.
    CHECK(clk_engine_tick(&e, later(t0, 60), false).kind == CLK_RING_TIMER);
    CHECK(clk_engine_tick(&e, later(t0, 200), false).kind == CLK_RING_NONE);

    ok(&e, "set_timer", "{\"seconds\":60}", t0);
    ok(&e, "set_timer", "{\"seconds\":60}", t0);
    int id = e.timers[1].id;
    char args[32];
    snprintf(args, sizeof(args), "{\"id\":%d}", id);
    ok(&e, "cancel_timer", args, t0);
    CHECK(e.n_timers == 1 && e.timers[0].id != id);
    ok(&e, "set_timer", "{\"seconds\":60}", t0);
    r = tool(&e, "cancel_timer", "{\"label\":\"all\"}", t0);
    CHECK(num(r, "cancelled") == 2 && e.n_timers == 0);
    cJSON_Delete(r);
}

// ---------------------------------------------------------------- alarms

static void once_alarm(void)
{
    clk_engine_t e;
    clk_engine_init(&e);
    clk_now_t t0 = monday_night();
    clk_engine_tick(&e, t0, false);
    cJSON *r = tool(&e, "set_alarm", "{\"time\":\"23:30\",\"label\":\"bins\"}", t0);
    CHECK(g_changed && cJSON_IsTrue(cJSON_GetObjectItem(r, "set")));
    CHECK(strcmp(str(r, "next"), "Monday 23:30") == 0 && strcmp(str(r, "repeat"), "once") == 0);
    cJSON_Delete(r);
    clk_now_t due = at(t0.now_us, local(2026, 11, 16, 23, 30, 0), true);
    CHECK(clk_engine_tick(&e, later(due, -1), false).kind == CLK_RING_NONE);
    clk_tick_result_t tr = clk_engine_tick(&e, due, false);
    CHECK(tr.kind == CLK_RING_ALARM && strcmp(tr.label, "bins") == 0);
    CHECK(tr.alarms_changed && e.n_alarms == 0);         // a one-off alarm is gone after ringing
    CHECK(clk_engine_tick(&e, later(due, 1), false).kind == CLK_RING_NONE);
}

static void repeating_alarm(void)
{
    clk_engine_t e;
    clk_engine_init(&e);
    clk_now_t fri = at(1000 * SEC, local(2026, 11, 20, 6, 0, 0), true);   // Friday 06:00
    clk_engine_tick(&e, fri, false);
    ok(&e, "set_alarm", "{\"time\":\"07:00\",\"repeat\":\"weekdays\"}", fri);
    expect_wall(e.alarms[0].next, 2026, 11, 20, 7, 0);
    clk_tick_result_t r = clk_engine_tick(&e, later(fri, 3600), false);
    CHECK(r.kind == CLK_RING_ALARM && r.alarms_changed);
    CHECK(e.n_alarms == 1);                              // still set
    expect_wall(e.alarms[0].next, 2026, 11, 23, 7, 0);   // next: Monday
    CHECK(clk_engine_tick(&e, later(fri, 3601), false).kind == CLK_RING_NONE);
}

static void alarm_waits_for_ringing_timer(void)
{
    clk_engine_t e;
    clk_engine_init(&e);
    clk_now_t t0 = at(1000 * SEC, local(2026, 11, 16, 6, 59, 50), true);
    clk_engine_tick(&e, t0, false);
    ok(&e, "set_alarm", "{\"time\":\"07:00\"}", t0);
    ok(&e, "set_timer", "{\"seconds\":10}", t0);
    clk_tick_result_t r = clk_engine_tick(&e, later(t0, 10), false);   // both due: the timer goes first
    CHECK(r.kind == CLK_RING_TIMER && !r.alarms_changed && e.n_alarms == 1);
    CHECK(clk_engine_tick(&e, later(t0, 20), true).kind == CLK_RING_NONE);
    r = clk_engine_tick(&e, later(t0, 70), false);       // then the alarm, a minute late
    CHECK(r.kind == CLK_RING_ALARM && e.n_alarms == 0);
}

static void missed_alarms_are_skipped(void)
{
    // The board was off (or busy) when the alarm was due: up to 10 minutes late it
    // still rings; later than that it is dropped silently.
    int late_s[] = { 0, 9 * 60, 10 * 60, 10 * 60 + 1, 3 * 3600 };
    bool rings[] = { true, true, true, false, false };
    for (int k = 0; k < 5; k++) {
        clk_engine_t e;
        clk_engine_init(&e);
        clk_now_t t0 = at(1000 * SEC, local(2026, 11, 16, 6, 0, 0), true);
        clk_engine_tick(&e, t0, false);
        ok(&e, "set_alarm", "{\"time\":\"07:00\",\"repeat\":\"daily\"}", t0);
        clk_now_t then = at(t0.now_us, local(2026, 11, 16, 7, 0, 0) + late_s[k], true);
        clk_tick_result_t r = clk_engine_tick(&e, then, false);
        CHECK((r.kind == CLK_RING_ALARM) == rings[k]);
        if ((r.kind == CLK_RING_ALARM) != rings[k]) printf("    %d s late\n", late_s[k]);
        CHECK(r.alarms_changed && e.n_alarms == 1);
        expect_wall(e.alarms[0].next, 2026, 11, 17, 7, 0);   // either way, tomorrow's is set
    }
}

static void alarms_wait_for_the_clock(void)
{
    // Saved alarms load before Wi-Fi gives the time: they're scheduled when it does.
    clk_engine_t e;
    clk_engine_init(&e);
    cJSON *saved = cJSON_Parse("[{\"id\":4,\"label\":\"gym\",\"hour\":7,\"minute\":0,\"repeat\":\"daily\",\"date\":\"\"},"
                               "{\"id\":5,\"label\":\"old\",\"hour\":9,\"minute\":0,\"repeat\":\"once\",\"date\":\"2026-11-01\"},"
                               "{\"id\":6,\"label\":\"trip\",\"hour\":5,\"minute\":15,\"repeat\":\"once\",\"date\":\"2026-11-25\"}]");
    clk_engine_alarms_from_json(&e, saved);
    cJSON_Delete(saved);
    CHECK(e.n_alarms == 3 && e.alarms[0].next == 0);
    clk_now_t boot = at(5 * SEC, 0, false);              // 1970: the clock isn't set
    CHECK(clk_engine_tick(&e, boot, false).kind == CLK_RING_NONE);
    CHECK(e.alarms[0].next == 0);
    refused(&e, "set_alarm", "{\"time\":\"07:00\"}", boot, "clock isn't set");

    clk_now_t synced = at(30 * SEC, local(2026, 11, 16, 22, 0, 0), true);
    clk_tick_result_t r = clk_engine_tick(&e, synced, false);
    CHECK(r.kind == CLK_RING_NONE);
    CHECK(r.alarms_changed && e.n_alarms == 2);          // the dated alarm in the past is dropped
    for (int i = 0; i < e.n_alarms; i++) {
        if (e.alarms[i].id == 4) expect_wall(e.alarms[i].next, 2026, 11, 17, 7, 0);
        if (e.alarms[i].id == 6) expect_wall(e.alarms[i].next, 2026, 11, 25, 5, 15);
        CHECK(e.alarms[i].id != 5);
    }
    // Losing the time and getting it back reschedules from the new time.
    clk_engine_tick(&e, at(40 * SEC, 0, false), false);
    clk_engine_tick(&e, at(50 * SEC, local(2026, 11, 18, 8, 0, 0), true), false);
    for (int i = 0; i < e.n_alarms; i++) {
        if (e.alarms[i].id == 4) expect_wall(e.alarms[i].next, 2026, 11, 19, 7, 0);
    }
}

static void setting_alarms(void)
{
    clk_engine_t e;
    clk_engine_init(&e);
    clk_now_t t0 = monday_night();
    clk_engine_tick(&e, t0, false);
    refused(&e, "set_alarm", "{\"time\":\"7:30pm\"}", t0, "24-hour");
    refused(&e, "set_alarm", "{}", t0, "24-hour");
    refused(&e, "set_alarm", "{\"time\":\"07:30\",\"repeat\":\"fortnightly\"}", t0, "Repeat must be");
    refused(&e, "set_alarm", "{\"time\":\"09:00\",\"date\":\"2026-11-01\"}", t0, "already passed");
    refused(&e, "set_alarm", "{\"time\":\"09:00\",\"date\":\"next friday\"}", t0, "already passed");
    CHECK(e.n_alarms == 0 && !g_changed);
    int id_before = e.next_id;

    cJSON *r = tool(&e, "set_alarm", "{\"time\":\"09:15\",\"date\":\"2026-11-20\",\"label\":\"dentist\"}", t0);
    CHECK(strcmp(str(r, "next"), "Friday 09:15") == 0 && strcmp(str(r, "date"), "2026-11-20") == 0);
    cJSON_Delete(r);
    CHECK(e.alarms[0].id == id_before && e.next_id == id_before + 1);   // refused calls use no id
    // A date only pins one-off alarms; a repeating one ignores it.
    r = tool(&e, "set_alarm", "{\"time\":\"07:00\",\"repeat\":\"daily\",\"date\":\"2026-12-25\"}", t0);
    CHECK(cJSON_GetObjectItem(r, "date") == NULL && strcmp(str(r, "next"), "Tuesday 07:00") == 0);
    cJSON_Delete(r);

    for (int i = e.n_alarms; i < CLK_MAX_ALARMS; i++) ok(&e, "set_alarm", "{\"time\":\"06:00\"}", t0);
    refused(&e, "set_alarm", "{\"time\":\"06:00\"}", t0, "Too many alarms");
    CHECK(e.n_alarms == CLK_MAX_ALARMS);
}

static void cancelling_alarms(void)
{
    clk_engine_t e;
    clk_engine_init(&e);
    clk_now_t t0 = monday_night();
    clk_engine_tick(&e, t0, false);
    refused(&e, "cancel_alarm", "{}", t0, "No alarms are set");
    ok(&e, "set_alarm", "{\"time\":\"07:00\",\"label\":\"Gym\"}", t0);
    ok(&e, "cancel_alarm", "{}", t0);
    CHECK(g_changed && e.n_alarms == 0);

    ok(&e, "set_alarm", "{\"time\":\"07:00\",\"label\":\"gym\"}", t0);
    ok(&e, "set_alarm", "{\"time\":\"08:00\",\"label\":\"work\"}", t0);
    refused(&e, "cancel_alarm", "{}", t0, "ask which one");
    CHECK(!g_changed);
    ok(&e, "cancel_alarm", "{\"label\":\"GYM\"}", t0);
    CHECK(g_changed && e.n_alarms == 1 && strcmp(e.alarms[0].label, "work") == 0);
    // The cancelled alarm doesn't ring.
    clk_now_t seven = at(t0.now_us, local(2026, 11, 17, 7, 0, 0), true);
    CHECK(clk_engine_tick(&e, seven, false).kind == CLK_RING_NONE);
    ok(&e, "set_alarm", "{\"time\":\"09:00\"}", t0);
    cJSON *r = tool(&e, "cancel_alarm", "{\"label\":\"all\"}", t0);
    CHECK(g_changed && num(r, "cancelled") == 2 && e.n_alarms == 0);
    cJSON_Delete(r);
}

static void list_alarms(void)
{
    clk_engine_t e;
    clk_engine_init(&e);
    clk_now_t t0 = monday_night();
    clk_engine_tick(&e, t0, false);
    ok(&e, "set_alarm", "{\"time\":\"6:05\",\"repeat\":\"Weekends\",\"label\":\"hike\"}", t0);
    cJSON *r = tool(&e, "list_alarms", NULL, t0);
    const cJSON *a = cJSON_GetArrayItem(cJSON_GetObjectItem(r, "alarms"), 0);
    CHECK(strcmp(str(a, "time"), "06:05") == 0 && strcmp(str(a, "repeat"), "weekends") == 0);
    CHECK(strcmp(str(a, "label"), "hike") == 0 && strcmp(str(a, "next"), "Saturday 06:05") == 0);
    cJSON_Delete(r);
}

// ---------------------------------------------------------------- stopwatch

static void stopwatch_tool(void)
{
    clk_engine_t e;
    clk_engine_init(&e);
    clk_now_t t0 = monday_night();
    refused(&e, "stopwatch", "{\"action\":\"lap\"}", t0, "isn't running");
    refused(&e, "stopwatch", "{\"action\":\"rewind\"}", t0, "Action must be");
    ok(&e, "stopwatch", "{\"action\":\"start\"}", t0);
    cJSON *r = tool(&e, "stopwatch", "{\"action\":\"status\"}", later(t0, 61.5));
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(r, "running")) && strcmp(str(r, "elapsed"), "1:01") == 0);
    CHECK_NEAR(num(r, "elapsed_seconds"), 61.5, 0.001);
    cJSON_Delete(r);
    ok(&e, "stopwatch", "{\"action\":\"lap\"}", later(t0, 30));
    ok(&e, "stopwatch", "{\"action\":\"pause\"}", later(t0, 90));
    r = tool(&e, "stopwatch", "{}", later(t0, 500));      // no action = status
    CHECK(!cJSON_IsTrue(cJSON_GetObjectItem(r, "running")) && strcmp(str(r, "elapsed"), "1:30") == 0);
    const cJSON *laps = cJSON_GetObjectItem(r, "laps");
    CHECK(cJSON_GetArraySize(laps) == 1 && strcmp(cJSON_GetStringValue(cJSON_GetArrayItem(laps, 0)), "0:30") == 0);
    cJSON_Delete(r);
    ok(&e, "stopwatch", "{\"action\":\"START\"}", later(t0, 600));
    r = tool(&e, "stopwatch", "{\"action\":\"stop\"}", later(t0, 610));
    CHECK(strcmp(str(r, "elapsed"), "1:40") == 0);       // resumed from 1:30
    cJSON_Delete(r);
    r = tool(&e, "stopwatch", "{\"action\":\"reset\"}", later(t0, 700));
    CHECK(strcmp(str(r, "elapsed"), "0:00") == 0 && cJSON_GetArraySize(cJSON_GetObjectItem(r, "laps")) == 0);
    cJSON_Delete(r);
}

// ---------------------------------------------------------------- saving, ids, snapshot

static void alarms_saved_and_loaded(void)
{
    clk_engine_t e;
    clk_engine_init(&e);
    clk_now_t t0 = monday_night();
    clk_engine_tick(&e, t0, false);
    ok(&e, "set_timer", "{\"seconds\":60}", t0);                 // takes an id too
    ok(&e, "set_alarm", "{\"time\":\"07:30\",\"repeat\":\"weekdays\",\"label\":\"work\"}", t0);
    ok(&e, "set_alarm", "{\"time\":\"10:00\",\"date\":\"2026-12-24\",\"label\":\"wrap \\\"presents\\\"\"}", t0);
    cJSON *arr = clk_engine_alarms_to_json(&e);
    char *text = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);

    clk_engine_t f;
    clk_engine_init(&f);
    cJSON *back = cJSON_Parse(text);
    clk_engine_alarms_from_json(&f, back);
    cJSON_Delete(back);
    free(text);
    CHECK(f.n_alarms == 2);
    for (int i = 0; i < 2; i++) {
        CHECK(f.alarms[i].id == e.alarms[i].id && f.alarms[i].hour == e.alarms[i].hour);
        CHECK(f.alarms[i].minute == e.alarms[i].minute && f.alarms[i].repeat == e.alarms[i].repeat);
        CHECK(strcmp(f.alarms[i].label, e.alarms[i].label) == 0 && strcmp(f.alarms[i].date, e.alarms[i].date) == 0);
        CHECK(f.alarms[i].next == 0);                    // scheduled at the next tick
    }
    CHECK(f.next_id == e.alarms[1].id + 1);              // new ids never reuse a saved one
    ok(&f, "set_timer", "{\"seconds\":5}", t0);
    CHECK(f.timers[0].id > e.alarms[1].id);
}

static void bad_saved_files(void)
{
    // A damaged or old alarms.json must not crash the board or make nonsense alarms ring.
    clk_engine_t e;
    clk_engine_init(&e);
    clk_engine_alarms_from_json(&e, NULL);
    CHECK(e.n_alarms == 0);
    cJSON *j = cJSON_Parse("{\"not\":\"an array\"}");
    clk_engine_alarms_from_json(&e, j);
    cJSON_Delete(j);
    CHECK(e.n_alarms == 0);                              // an object isn't a list of alarms
    j = cJSON_Parse("[{}, {\"hour\":\"seven\",\"minute\":0}, {\"hour\":25,\"minute\":0}, {\"hour\":7,\"minute\":60}]");
    clk_engine_alarms_from_json(&e, j);
    cJSON_Delete(j);
    CHECK(e.n_alarms == 0);                              // entries without a real time are skipped
    j = cJSON_Parse("[{\"id\":1,\"label\":12,\"hour\":7,\"minute\":0},"
                    "{\"id\":2,\"label\":\"x123456789x123456789x123456789x123456789x123456789\",\"hour\":7,\"minute\":0}]");
    clk_engine_alarms_from_json(&e, j);
    cJSON_Delete(j);
    CHECK(e.n_alarms == 2 && e.alarms[0].label[0] == 0 && e.alarms[0].repeat == CLK_ONCE);
    CHECK(strlen(e.alarms[1].label) == CLK_LABEL_MAX - 1);    // long labels are cut, not overflowed
    cJSON *many = cJSON_CreateArray();
    for (int i = 0; i < 25; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "id", 100 + i);
        cJSON_AddNumberToObject(o, "hour", 6);
        cJSON_AddNumberToObject(o, "minute", i);
        cJSON_AddItemToArray(many, o);
    }
    clk_engine_alarms_from_json(&e, many);
    cJSON_Delete(many);
    CHECK(e.n_alarms == CLK_MAX_ALARMS);
}

static void snapshot(void)
{
    clk_engine_t e;
    clk_engine_init(&e);
    clk_now_t t0 = monday_night();
    cJSON *s = cJSON_CreateObject();
    clk_engine_snapshot(&e, s, t0.now_us);
    CHECK(cJSON_GetArraySize(s) == 0);                   // nothing set: nothing in the conversation's context
    cJSON_Delete(s);
    clk_engine_tick(&e, t0, false);
    ok(&e, "set_timer", "{\"seconds\":300,\"label\":\"tea\"}", t0);
    ok(&e, "set_alarm", "{\"time\":\"07:00\",\"repeat\":\"daily\"}", t0);
    ok(&e, "stopwatch", "{\"action\":\"start\"}", t0);
    s = cJSON_CreateObject();
    clk_engine_snapshot(&e, s, later(t0, 65).now_us);
    CHECK(strcmp(str(s, "timer 1"), "tea, 3:55 left") == 0);
    CHECK(strcmp(str(s, "alarm 1"), "07:00 daily (next Tuesday 07:00)") == 0);
    CHECK(strcmp(str(s, "stopwatch"), "1:05 (running)") == 0);
    cJSON_Delete(s);
}

static void edges(void)
{
    // Boundaries and answers the tests above don't pin down (found by tools/mutate.py).
    clk_engine_t e;
    clk_engine_init(&e);
    clk_now_t t0 = monday_night();
    cJSON *r = tool(&e, "set_timer", "{\"seconds\":86400,\"label\":\"day\"}", t0);
    CHECK(num(r, "id") == 1 && num(r, "seconds_left") == 86400);   // ids start at 1
    cJSON_Delete(r);
    ok(&e, "set_timer", "{\"seconds\":1}", t0);                   // the shortest timer
    refused(&e, "set_timer", "{\"seconds\":0.999}", t0, "1 second");
    // Two timers and no name: ask, even though one of them has id 1.
    refused(&e, "cancel_timer", "{}", t0, "ask which one");
    cJSON *s = cJSON_CreateObject();
    clk_engine_snapshot(&e, s, t0.now_us);
    CHECK(strcmp(str(s, "timer 1"), "day, 24:00:00 left") == 0);
    cJSON_Delete(s);
    ok(&e, "cancel_timer", "{\"label\":\"day\"}", t0);
    r = tool(&e, "cancel_timer", "{}", t0);                          // the only one left
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(r, "cancelled")) && num(r, "seconds_left") == 1);
    cJSON_Delete(r);

    clk_engine_t g;                                      // alarms, ids from 1 again
    clk_engine_init(&g);
    clk_engine_tick(&g, t0, false);
    ok(&g, "set_alarm", "{\"time\":\"06:30\",\"label\":\"run\"}", t0);
    ok(&g, "set_alarm", "{\"time\":\"07:30\"}", t0);
    refused(&g, "cancel_alarm", "{}", t0, "ask which one");
    ok(&g, "cancel_alarm", "{\"label\":\"run\"}", t0);
    r = tool(&g, "cancel_alarm", "{}", t0);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(r, "cancelled")) && strcmp(str(r, "time"), "07:30") == 0);
    cJSON_Delete(r);

    // Saved alarms at the ends of the day load; ids continue after the highest.
    clk_engine_init(&g);
    cJSON *j = cJSON_Parse("[{\"id\":7,\"hour\":0,\"minute\":0},{\"id\":3,\"hour\":23,\"minute\":59}]");
    clk_engine_alarms_from_json(&g, j);
    cJSON_Delete(j);
    CHECK(g.n_alarms == 2 && g.next_id == 8);

    // The stopwatch shows in the context while running, and after it stops with time on it.
    clk_engine_init(&g);
    ok(&g, "stopwatch", "{\"action\":\"start\"}", t0);
    s = cJSON_CreateObject();
    clk_engine_snapshot(&g, s, t0.now_us);
    CHECK(strcmp(str(s, "stopwatch"), "0:00 (running)") == 0);
    cJSON_Delete(s);
    ok(&g, "stopwatch", "{\"action\":\"stop\"}", later(t0, 0.001));   // 1 ms on it
    s = cJSON_CreateObject();
    clk_engine_snapshot(&g, s, later(t0, 9).now_us);
    CHECK(strcmp(str(s, "stopwatch"), "0:00 (stopped)") == 0);
    cJSON_Delete(s);
}

static void unknown_tool(void)
{
    clk_engine_t e;
    clk_engine_init(&e);
    cJSON *r = tool(&e, "set_reminder", "{}", monday_night());
    CHECK(r == NULL);                                    // not a clock tool: someone else answers
}

int main(void)
{
    setenv("TZ", "EST5EDT,M3.2.0,M11.1.0", 1);
    tzset();
    time_t mon = local(2026, 11, 16, 22, 0, 0);
    g_mon = &mon;
    RUN(timer_rings_on_time);
    RUN(timers_ring_one_at_a_time);
    RUN(timer_limits);
    RUN(timer_time_left);
    RUN(cancelling_timers);
    RUN(once_alarm);
    RUN(repeating_alarm);
    RUN(alarm_waits_for_ringing_timer);
    RUN(missed_alarms_are_skipped);
    RUN(alarms_wait_for_the_clock);
    RUN(setting_alarms);
    RUN(cancelling_alarms);
    RUN(list_alarms);
    RUN(stopwatch_tool);
    RUN(alarms_saved_and_loaded);
    RUN(bad_saved_files);
    RUN(snapshot);
    RUN(edges);
    RUN(unknown_tool);
    TEST_MAIN_END("clock_engine");
}
