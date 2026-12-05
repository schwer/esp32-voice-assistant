// SPDX-License-Identifier: MIT
// Timers, alarms and stopwatch state and tools (see clock_engine.h). Unit-tested in tests/host.
#define _POSIX_C_SOURCE 200809L          // localtime_r, strcasecmp
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "clock_engine.h"

static void copy(char *dst, size_t len, const char *src) { snprintf(dst, len, "%s", src ? src : ""); }

void clk_engine_init(clk_engine_t *e)
{
    memset(e, 0, sizeof(*e));
    e->next_id = 1;
    clk_sw_reset(&e->sw);
}

static void schedule_alarm(clk_alarm_t *a, time_t now)
{
    a->next = clk_next_alarm(now, a->hour, a->minute, a->repeat, a->date[0] ? a->date : NULL);
}

// ---------------------------------------------------------------- scheduler

clk_tick_result_t clk_engine_tick(clk_engine_t *e, clk_now_t now, bool ringing)
{
    clk_tick_result_t r = { .kind = CLK_RING_NONE };

    // Timers
    for (int i = 0; i < e->n_timers && !ringing; i++) {
        if (now.now_us >= e->timers[i].end_us) {
            r.kind = CLK_RING_TIMER;
            copy(r.label, sizeof(r.label), e->timers[i].label);
            e->timers[i] = e->timers[--e->n_timers];
            ringing = true;
            break;
        }
    }
    // Alarms (need the real time)
    if (now.valid && !e->was_valid) {
        for (int i = 0; i < e->n_alarms; i++) schedule_alarm(&e->alarms[i], now.wall);
    }
    e->was_valid = now.valid;
    for (int i = 0; now.valid && i < e->n_alarms && !ringing; i++) {
        clk_alarm_t *a = &e->alarms[i];
        if (a->next && now.wall >= a->next) {
            bool missed = now.wall - a->next > CLK_MISSED_S;     // e.g. the board was off
            char label[CLK_LABEL_MAX];
            copy(label, sizeof(label), a->label);
            if (a->repeat == CLK_ONCE) {
                e->alarms[i--] = e->alarms[--e->n_alarms];
            } else {
                schedule_alarm(a, now.wall);
            }
            r.alarms_changed = true;
            if (!missed) {
                r.kind = CLK_RING_ALARM;
                copy(r.label, sizeof(r.label), label);
                break;
            }
        } else if (!a->next && a->repeat == CLK_ONCE && a->date[0]) {
            e->alarms[i--] = e->alarms[--e->n_alarms];            // dated alarm already past
            r.alarms_changed = true;
        }
    }
    return r;
}

// ---------------------------------------------------------------- tools

static cJSON *err(const char *msg)
{
    cJSON *r = cJSON_CreateObject();
    cJSON_AddStringToObject(r, "error", msg);
    return r;
}

static const char *arg_str(const cJSON *args, const char *k)
{
    const char *s = cJSON_GetStringValue(cJSON_GetObjectItem(args, k));
    return s ? s : "";
}

static double arg_num(const cJSON *args, const char *k, double dflt)
{
    const cJSON *v = cJSON_GetObjectItem(args, k);
    if (cJSON_IsNumber(v)) return v->valuedouble;
    if (cJSON_IsString(v) && v->valuestring[0]) return atof(v->valuestring);
    return dflt;
}

static void fmt_local(time_t t, char *buf, size_t len)
{
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(buf, len, "%A %H:%M", &tm);
}

static cJSON *timer_json(const clk_timer_t *t, int64_t t_us)
{
    cJSON *o = cJSON_CreateObject();
    char hms[16];
    int64_t left = (t->end_us - t_us + 999999) / 1000000;
    clk_format_hms(left, hms, sizeof(hms));
    cJSON_AddNumberToObject(o, "id", t->id);
    cJSON_AddStringToObject(o, "label", t->label);
    cJSON_AddNumberToObject(o, "seconds_left", (double)left);
    cJSON_AddStringToObject(o, "time_left", hms);
    return o;
}

static cJSON *alarm_json(const clk_alarm_t *a)
{
    cJSON *o = cJSON_CreateObject();
    char hm[8], when[32] = "when the clock is set";
    snprintf(hm, sizeof(hm), "%02d:%02d", a->hour, a->minute);
    if (a->next) fmt_local(a->next, when, sizeof(when));
    cJSON_AddNumberToObject(o, "id", a->id);
    cJSON_AddStringToObject(o, "label", a->label);
    cJSON_AddStringToObject(o, "time", hm);
    cJSON_AddStringToObject(o, "repeat", clk_repeat_name(a->repeat));
    if (a->date[0]) cJSON_AddStringToObject(o, "date", a->date);
    cJSON_AddStringToObject(o, "next", when);
    return o;
}

/** Index of the entry matching `id` or (case-insensitive) `label`, or -1. */
static int find(const clk_engine_t *e, const char *label, int id, bool alarms)
{
    int n = alarms ? e->n_alarms : e->n_timers;
    for (int i = 0; i < n; i++) {
        int eid = alarms ? e->alarms[i].id : e->timers[i].id;
        const char *el = alarms ? e->alarms[i].label : e->timers[i].label;
        if ((id && eid == id) || (label[0] && strcasecmp(el, label) == 0)) return i;
    }
    return -1;
}

cJSON *clk_engine_tool(clk_engine_t *e, const char *name, const cJSON *args, clk_now_t now, bool *alarms_changed)
{
    int64_t t_us = now.now_us;
    *alarms_changed = false;
    if (!strcmp(name, "set_timer")) {
        double secs = arg_num(args, "seconds", 0);
        if (secs < 1 || secs > 24 * 3600) return err("Timers can be 1 second to 24 hours.");
        if (e->n_timers >= CLK_MAX_TIMERS) return err("Too many timers running (8). Cancel one first.");
        clk_timer_t *t = &e->timers[e->n_timers++];
        t->id = e->next_id++;
        copy(t->label, sizeof(t->label), arg_str(args, "label"));
        t->total_s = (int)secs;
        t->end_us = t_us + (int64_t)(secs * 1e6);
        cJSON *r = timer_json(t, t_us);
        cJSON_AddBoolToObject(r, "set", true);
        return r;
    }
    if (!strcmp(name, "list_timers")) {
        cJSON *r = cJSON_CreateObject();
        cJSON *arr = cJSON_AddArrayToObject(r, "timers");
        for (int i = 0; i < e->n_timers; i++) cJSON_AddItemToArray(arr, timer_json(&e->timers[i], t_us));
        return r;
    }
    if (!strcmp(name, "cancel_timer")) {
        const char *label = arg_str(args, "label");
        if (!strcasecmp(label, "all")) {
            int n = e->n_timers;
            e->n_timers = 0;
            cJSON *r = cJSON_CreateObject();
            cJSON_AddNumberToObject(r, "cancelled", n);
            return r;
        }
        int i = find(e, label, (int)arg_num(args, "id", 0), false);
        if (i < 0 && e->n_timers == 1 && !label[0]) i = 0;       // "cancel the timer"
        if (i < 0) return err(e->n_timers ? "No timer by that name; ask which one." : "No timers are running.");
        cJSON *r = timer_json(&e->timers[i], t_us);
        cJSON_AddBoolToObject(r, "cancelled", true);
        e->timers[i] = e->timers[--e->n_timers];
        return r;
    }
    if (!strcmp(name, "set_alarm")) {
        int h, m;
        clk_repeat_t rep;
        if (!clk_parse_hhmm(arg_str(args, "time"), &h, &m)) return err("Time must be 24-hour HH:MM, e.g. 07:30.");
        if (!clk_parse_repeat(arg_str(args, "repeat"), &rep)) return err("Repeat must be once, daily, weekdays or weekends.");
        if (!now.valid) return err("My clock isn't set yet (it needs Wi-Fi once after starting). Try again in a minute.");
        if (e->n_alarms >= CLK_MAX_ALARMS) return err("Too many alarms (10). Cancel one first.");
        clk_alarm_t a = { .id = e->next_id, .hour = h, .minute = m, .repeat = rep };
        copy(a.label, sizeof(a.label), arg_str(args, "label"));
        const char *date = arg_str(args, "date");
        if (rep == CLK_ONCE && date[0]) copy(a.date, sizeof(a.date), date);
        schedule_alarm(&a, now.wall);
        if (!a.next) return err("That date and time has already passed.");
        e->next_id++;
        e->alarms[e->n_alarms++] = a;
        *alarms_changed = true;
        cJSON *r = alarm_json(&a);
        cJSON_AddBoolToObject(r, "set", true);
        return r;
    }
    if (!strcmp(name, "list_alarms")) {
        cJSON *r = cJSON_CreateObject();
        cJSON *arr = cJSON_AddArrayToObject(r, "alarms");
        for (int i = 0; i < e->n_alarms; i++) cJSON_AddItemToArray(arr, alarm_json(&e->alarms[i]));
        return r;
    }
    if (!strcmp(name, "cancel_alarm")) {
        const char *label = arg_str(args, "label");
        if (!strcasecmp(label, "all")) {
            int n = e->n_alarms;
            e->n_alarms = 0;
            *alarms_changed = true;
            cJSON *r = cJSON_CreateObject();
            cJSON_AddNumberToObject(r, "cancelled", n);
            return r;
        }
        int i = find(e, label, (int)arg_num(args, "id", 0), true);
        if (i < 0 && e->n_alarms == 1 && !label[0]) i = 0;
        if (i < 0) return err(e->n_alarms ? "No alarm matches; list them and ask which one." : "No alarms are set.");
        cJSON *r = alarm_json(&e->alarms[i]);
        cJSON_AddBoolToObject(r, "cancelled", true);
        e->alarms[i] = e->alarms[--e->n_alarms];
        *alarms_changed = true;
        return r;
    }
    if (!strcmp(name, "stopwatch")) {
        const char *action = arg_str(args, "action");
        int64_t ms = t_us / 1000;
        if (!strcasecmp(action, "start")) clk_sw_start(&e->sw, ms);
        else if (!strcasecmp(action, "stop") || !strcasecmp(action, "pause")) clk_sw_stop(&e->sw, ms);
        else if (!strcasecmp(action, "reset")) clk_sw_reset(&e->sw);
        else if (!strcasecmp(action, "lap")) {
            if (!e->sw.running) return err("The stopwatch isn't running.");
            if (!clk_sw_lap(&e->sw, ms)) return err("Lap list is full (10).");
        } else if (strcasecmp(action, "status") && action[0]) {
            return err("Action must be start, stop, lap, reset or status.");
        }
        cJSON *r = cJSON_CreateObject();
        char hms[16];
        int64_t el = clk_sw_elapsed(&e->sw, ms);
        clk_format_hms(el / 1000, hms, sizeof(hms));
        cJSON_AddBoolToObject(r, "running", e->sw.running);
        cJSON_AddStringToObject(r, "elapsed", hms);
        cJSON_AddNumberToObject(r, "elapsed_seconds", el / 1000.0);
        cJSON *laps = cJSON_AddArrayToObject(r, "laps");
        for (int i = 0; i < e->sw.laps; i++) {
            clk_format_hms(e->sw.lap_ms[i] / 1000, hms, sizeof(hms));
            cJSON_AddItemToArray(laps, cJSON_CreateString(hms));
        }
        return r;
    }
    return NULL;
}

// ---------------------------------------------------------------- persistence

cJSON *clk_engine_alarms_to_json(const clk_engine_t *e)
{
    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < e->n_alarms; i++) {
        const clk_alarm_t *a = &e->alarms[i];
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "id", a->id);
        cJSON_AddStringToObject(o, "label", a->label);
        cJSON_AddNumberToObject(o, "hour", a->hour);
        cJSON_AddNumberToObject(o, "minute", a->minute);
        cJSON_AddStringToObject(o, "repeat", clk_repeat_name(a->repeat));
        cJSON_AddStringToObject(o, "date", a->date);
        cJSON_AddItemToArray(arr, o);
    }
    return arr;
}

void clk_engine_alarms_from_json(clk_engine_t *e, const cJSON *arr)
{
    if (!cJSON_IsArray(arr)) return;               // damaged file: no alarms rather than odd ones
    const cJSON *o;
    cJSON_ArrayForEach(o, arr) {
        if (e->n_alarms >= CLK_MAX_ALARMS) break;
        const cJSON *h = cJSON_GetObjectItem(o, "hour"), *m = cJSON_GetObjectItem(o, "minute");
        if (!cJSON_IsNumber(h) || !cJSON_IsNumber(m) || h->valueint < 0 || h->valueint > 23 ||
            m->valueint < 0 || m->valueint > 59) {
            continue;                                // no time: it would ring at midnight
        }
        clk_alarm_t *a = &e->alarms[e->n_alarms];
        memset(a, 0, sizeof(*a));
        a->id = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(o, "id"));
        copy(a->label, sizeof(a->label), cJSON_GetStringValue(cJSON_GetObjectItem(o, "label")));
        a->hour = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(o, "hour"));
        a->minute = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(o, "minute"));
        clk_parse_repeat(cJSON_GetStringValue(cJSON_GetObjectItem(o, "repeat")), &a->repeat);
        copy(a->date, sizeof(a->date), cJSON_GetStringValue(cJSON_GetObjectItem(o, "date")));
        if (a->id >= e->next_id) e->next_id = a->id + 1;
        e->n_alarms++;
    }
}

// ---------------------------------------------------------------- snapshot

void clk_engine_snapshot(const clk_engine_t *e, cJSON *out, int64_t now_us)
{
    char line[96];
    for (int i = 0; i < e->n_timers; i++) {
        char key[24], hms[16];
        clk_format_hms((e->timers[i].end_us - now_us + 999999) / 1000000, hms, sizeof(hms));
        snprintf(key, sizeof(key), "timer %d", i + 1);
        snprintf(line, sizeof(line), "%s%s%s left", e->timers[i].label, e->timers[i].label[0] ? ", " : "", hms);
        cJSON_AddStringToObject(out, key, line);
    }
    for (int i = 0; i < e->n_alarms; i++) {
        char key[24], when[32] = "after the clock is set";
        if (e->alarms[i].next) fmt_local(e->alarms[i].next, when, sizeof(when));
        snprintf(key, sizeof(key), "alarm %d", i + 1);
        snprintf(line, sizeof(line), "%02d:%02d %s%s%s (next %s)", e->alarms[i].hour, e->alarms[i].minute,
                 clk_repeat_name(e->alarms[i].repeat), e->alarms[i].label[0] ? ", " : "", e->alarms[i].label, when);
        cJSON_AddStringToObject(out, key, line);
    }
    int64_t ms = now_us / 1000;
    if (e->sw.running || clk_sw_elapsed(&e->sw, ms) > 0) {
        char hms[16];
        clk_format_hms(clk_sw_elapsed(&e->sw, ms) / 1000, hms, sizeof(hms));
        snprintf(line, sizeof(line), "%s%s", hms, e->sw.running ? " (running)" : " (stopped)");
        cJSON_AddStringToObject(out, "stopwatch", line);
    }
}
