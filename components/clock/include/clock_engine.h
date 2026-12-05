// SPDX-License-Identifier: MIT
//
// Timers, alarms and the stopwatch as plain data: what is set, when each goes off,
// and the Gemini clock tools. No ESP-IDF dependencies, and no clock of its own:
// the caller passes the time in, so tests/host can drive it with a fake clock.
// clock.c owns the task, the lock, the beeping and the file on flash.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include "cJSON.h"
#include "clock_logic.h"

#define CLK_MAX_TIMERS 8
#define CLK_MAX_ALARMS 10
#define CLK_LABEL_MAX  40
#define CLK_MISSED_S   (10 * 60)       // an alarm later than this (board was off) is skipped

typedef struct {
    int id;
    char label[CLK_LABEL_MAX];
    int64_t end_us;              // monotonic time it goes off
    int total_s;
} clk_timer_t;

typedef struct {
    int id;
    char label[CLK_LABEL_MAX];
    int hour, minute;
    clk_repeat_t repeat;
    char date[11];               // once on a specific day, or ""
    time_t next;                 // 0 = not scheduled yet (clock not set)
} clk_alarm_t;

typedef struct {
    clk_timer_t timers[CLK_MAX_TIMERS];
    int n_timers;
    clk_alarm_t alarms[CLK_MAX_ALARMS];
    int n_alarms;
    int next_id;
    clk_stopwatch_t sw;
    bool was_valid;              // the wall clock was set at the last tick
} clk_engine_t;

/** The time, as the caller sees it. `now_us` is monotonic (esp_timer); `wall` is the
 *  local wall clock, only meaningful when `valid` (set from the internet). */
typedef struct {
    int64_t now_us;
    time_t wall;
    bool valid;
} clk_now_t;

typedef enum { CLK_RING_NONE, CLK_RING_TIMER, CLK_RING_ALARM } clk_ring_kind_t;

typedef struct {
    clk_ring_kind_t kind;        // what should start ringing now (NONE = nothing)
    char label[CLK_LABEL_MAX];
    bool alarms_changed;         // the alarm list changed: save it
} clk_tick_result_t;

void clk_engine_init(clk_engine_t *e);

/**
 * One scheduler step (the board calls it every 250 ms). At most one thing starts
 * ringing per step, and nothing does while `ringing` (it waits for the next step).
 */
clk_tick_result_t clk_engine_tick(clk_engine_t *e, clk_now_t now, bool ringing);

/** Gemini clock tools. NULL if `name` isn't one of them. `*alarms_changed` is set
 *  when the alarm list changed and should be saved. */
cJSON *clk_engine_tool(clk_engine_t *e, const char *name, const cJSON *args, clk_now_t now, bool *alarms_changed);

/** Alarms as saved on flash, and back. Loading appends to what is there. */
cJSON *clk_engine_alarms_to_json(const clk_engine_t *e);
void clk_engine_alarms_from_json(clk_engine_t *e, const cJSON *arr);

/** Timers, alarms and stopwatch as {"timer 1": "pasta, 4:59 left", ...}, added to `out`. */
void clk_engine_snapshot(const clk_engine_t *e, cJSON *out, int64_t now_us);
