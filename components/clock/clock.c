// SPDX-License-Identifier: MIT
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "audio.h"
#include "prompts.h"
#include "storage.h"
#include "clock.h"
#include "clock_logic.h"
#include "clock_engine.h"

static const char *TAG = "clock";

#define ALARMS_PATH  STORAGE_ROOT "/alarms.json"
#define TIMER_RING_S 60
#define ALARM_RING_S 120

static SemaphoreHandle_t s_lock;
static clk_engine_t s_clk;                 // timers, alarms, stopwatch (clock_engine.c)
static clock_ring_cb_t s_on_ring;

static volatile bool s_ringing, s_stop;
static clock_ring_t s_ring_kind;
static char s_ring_label[CLK_LABEL_MAX];

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

static bool clock_valid(void)
{
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    return tm.tm_year > 120;     // set from the internet (SNTP)
}


// ---------------------------------------------------------------- persistence

static void save_alarms(void)
{
    cJSON *arr = clk_engine_alarms_to_json(&s_clk);
    char *json = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    if (!json) return;
    FILE *f = fopen(ALARMS_PATH ".tmp", "w");
    if (f) {
        bool ok = fputs(json, f) >= 0;
        ok &= fclose(f) == 0;
        if (ok) {
            remove(ALARMS_PATH);
            rename(ALARMS_PATH ".tmp", ALARMS_PATH);
        }
    }
    free(json);
}

static void load_alarms(void)
{
    FILE *f = fopen(ALARMS_PATH, "r");
    if (!f) return;
    char buf[2048];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    cJSON *arr = cJSON_Parse(buf);
    clk_engine_alarms_from_json(&s_clk, arr);
    cJSON_Delete(arr);
    ESP_LOGI(TAG, "%d alarm(s) loaded", s_clk.n_alarms);
}

// ---------------------------------------------------------------- ringing

EXT_RAM_BSS_ATTR static int16_t s_beep[16000 * 15 / 100];   // 150 ms, 880 Hz (PSRAM: internal RAM is scarce)

static void make_beep(void)
{
    size_t n = sizeof(s_beep) / sizeof(s_beep[0]), fade = 16000 / 200;
    for (size_t i = 0; i < n; i++) {
        float env = 1.0f;
        if (i < fade) env = (float)i / fade;
        if (n - i < fade) env = (float)(n - i) / fade;
        s_beep[i] = (int16_t)(0.45f * 32767 * env * sinf(2 * 3.14159265f * 880 * i / 16000.0f));
    }
}

static void ring_task(void *arg)
{
    int limit_s = s_ring_kind == CLOCK_RING_ALARM ? ALARM_RING_S : TIMER_RING_S;
    int64_t start = now_ms();
    audio_flush_playback();                                   // cut off anything mid-sentence
    prompts_say_always(s_ring_kind == CLOCK_RING_ALARM ? PROMPT_ALARM_RINGING : PROMPT_TIMER_DONE);
    audio_wait_idle(5000);
    while (!s_stop && now_ms() - start < limit_s * 1000LL) {
        for (int b = 0; b < 3 && !s_stop; b++) {              // beep beep beep
            audio_play_16k(s_beep, sizeof(s_beep) / sizeof(s_beep[0]));
            vTaskDelay(pdMS_TO_TICKS(250));
        }
        for (int i = 0; i < 12 && !s_stop; i++) vTaskDelay(pdMS_TO_TICKS(100));   // pause: room to say "Jarvis"
    }
    audio_flush_playback();
    ESP_LOGI(TAG, "%s stopped (%s)", s_ring_kind == CLOCK_RING_ALARM ? "alarm" : "timer",
             s_stop ? "by the user" : "timed out");
    s_ringing = false;
    if (s_on_ring) s_on_ring(false, s_ring_kind, s_ring_label);
    vTaskDelete(NULL);
}

static void start_ringing(clock_ring_t kind, const char *label)
{
    if (s_ringing) return;                                    // one at a time; the next waits
    s_ring_kind = kind;
    strlcpy(s_ring_label, label, sizeof(s_ring_label));
    s_stop = false;
    s_ringing = true;
    ESP_LOGI(TAG, "%s going off: %s", kind == CLOCK_RING_ALARM ? "alarm" : "timer", label[0] ? label : "(no name)");
    if (s_on_ring) s_on_ring(true, kind, label);
    xTaskCreate(ring_task, "ring", 3072, NULL, 4, NULL);
}

bool clock_ringing(void) { return s_ringing; }

void clock_stop_ringing(void)
{
    if (!s_ringing) return;
    s_stop = true;
    audio_flush_playback();
}

// ---------------------------------------------------------------- scheduler

static clk_now_t clock_now(void)
{
    return (clk_now_t){ .now_us = esp_timer_get_time(), .wall = time(NULL), .valid = clock_valid() };
}

static void clock_task(void *arg)
{
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(250));
        clk_now_t now = clock_now();
        xSemaphoreTake(s_lock, portMAX_DELAY);
        clk_tick_result_t r = clk_engine_tick(&s_clk, now, s_ringing);
        if (r.kind != CLK_RING_NONE) {
            start_ringing(r.kind == CLK_RING_ALARM ? CLOCK_RING_ALARM : CLOCK_RING_TIMER, r.label);
        }
        if (r.alarms_changed) save_alarms();
        xSemaphoreGive(s_lock);
    }
}

esp_err_t clock_init(clock_ring_cb_t on_ring)
{
    s_on_ring = on_ring;
    s_lock = xSemaphoreCreateMutex();
    clk_engine_init(&s_clk);
    make_beep();
    load_alarms();
    xTaskCreate(clock_task, "clock", 4096, NULL, 4, NULL);
    return ESP_OK;
}

// ---------------------------------------------------------------- tools

cJSON *clock_tool(const char *name, const cJSON *args)
{
    if (!s_lock) return NULL;
    clk_now_t now = clock_now();
    bool changed = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    cJSON *r = clk_engine_tool(&s_clk, name, args, now, &changed);
    if (changed) save_alarms();
    xSemaphoreGive(s_lock);
    return r;
}

cJSON *clock_snapshot(void)
{
    cJSON *r = cJSON_CreateObject();
    if (!s_lock) return r;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_ringing) {
        char line[96];
        snprintf(line, sizeof(line), "%s%s%s", s_ring_kind == CLOCK_RING_ALARM ? "alarm" : "timer",
                 s_ring_label[0] ? ": " : "", s_ring_label);
        cJSON_AddStringToObject(r, "ringing", line);
    }
    clk_engine_snapshot(&s_clk, r, esp_timer_get_time());
    xSemaphoreGive(s_lock);
    return r;
}

// ---------------------------------------------------------------- declarations

static cJSON *fn(cJSON *decls, const char *name, const char *desc)
{
    cJSON *f = cJSON_CreateObject();
    cJSON_AddStringToObject(f, "name", name);
    cJSON_AddStringToObject(f, "description", desc);
    cJSON_AddItemToArray(decls, f);
    return f;
}

static cJSON *params(cJSON *f, const char *const *required, int nreq)
{
    cJSON *p = cJSON_AddObjectToObject(f, "parameters");
    cJSON_AddStringToObject(p, "type", "OBJECT");
    cJSON *props = cJSON_AddObjectToObject(p, "properties");
    if (nreq) cJSON_AddItemToObject(p, "required", cJSON_CreateStringArray(required, nreq));
    return props;
}

static void prop(cJSON *props, const char *name, const char *type, const char *desc)
{
    cJSON *p = cJSON_AddObjectToObject(props, name);
    cJSON_AddStringToObject(p, "type", type);
    cJSON_AddStringToObject(p, "description", desc);
}

void clock_tool_declarations(cJSON *decls)
{
    static const char *const req_secs[] = { "seconds" };
    cJSON *props = params(fn(decls, "set_timer", "Start a countdown timer on the board. It beeps when done, even offline."), req_secs, 1);
    prop(props, "seconds", "INTEGER", "Length in seconds (convert minutes/hours), 1 to 86400.");
    prop(props, "label", "STRING", "Optional short name, e.g. 'pasta'.");

    fn(decls, "list_timers", "Running timers with the time left on each.");

    props = params(fn(decls, "cancel_timer", "Cancel a timer."), NULL, 0);
    prop(props, "label", "STRING", "The timer's name, or 'all'. Omit if only one timer is running.");
    prop(props, "id", "INTEGER", "The timer's id from list_timers.");

    static const char *const req_time[] = { "time" };
    props = params(fn(decls, "set_alarm", "Set an alarm on the board (kept across restarts)."), req_time, 1);
    prop(props, "time", "STRING", "24-hour local time HH:MM, e.g. '07:30' or '19:05'.");
    prop(props, "repeat", "STRING", "once (default), daily, weekdays or weekends.");
    prop(props, "date", "STRING", "For a one-off alarm on a specific day: YYYY-MM-DD. Omit for the next occurrence.");
    prop(props, "label", "STRING", "Optional short name, e.g. 'gym'.");

    fn(decls, "list_alarms", "Alarms that are set, with when each goes off next.");

    props = params(fn(decls, "cancel_alarm", "Cancel an alarm."), NULL, 0);
    prop(props, "label", "STRING", "The alarm's name, or 'all'. Omit if only one alarm is set.");
    prop(props, "id", "INTEGER", "The alarm's id from list_alarms.");

    static const char *const req_action[] = { "action" };
    props = params(fn(decls, "stopwatch", "Control or read the stopwatch."), req_action, 1);
    prop(props, "action", "STRING", "start, stop, lap, reset or status.");
}

size_t clock_schedule_text(char *buf, size_t len)
{
    buf[0] = 0;
    cJSON *snap = clock_snapshot();
    size_t used = 0;
    const cJSON *e;
    cJSON_ArrayForEach(e, snap) {
        const char *v = cJSON_GetStringValue(e);
        if (!v || used >= len - 1) continue;
        used += snprintf(buf + used, len - used, "- %s: %s\n", e->string, v);
    }
    cJSON_Delete(snap);
    return used < len ? used : len - 1;
}
