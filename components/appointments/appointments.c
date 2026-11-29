// SPDX-License-Identifier: MIT
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "storage.h"
#include "appointments.h"

static const char *TAG = "calendar";
#define PATH STORAGE_ROOT "/calendar.json"
#define KEEP_PAST (30L * 86400)            // one-offs are forgotten 30 days after they end

static appointment_t *s_all;               // PSRAM
static int s_n, s_next_id = 1;
static SemaphoreHandle_t s_lock;

static void copy(char *dst, size_t len, const char *src) { snprintf(dst, len, "%s", src ? src : ""); }

static time_t end_of(const appointment_t *a)
{
    if (a->end > a->start) return a->end;
    return a->start + (a->all_day ? 86400 : 3600);
}

// ---------------------------------------------------------------- storage

static void save(void)
{
    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < s_n; i++) {
        const appointment_t *a = &s_all[i];
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "id", a->id);
        cJSON_AddStringToObject(o, "title", a->title);
        cJSON_AddNumberToObject(o, "start", (double)a->start);
        if (a->end) cJSON_AddNumberToObject(o, "end", (double)a->end);
        if (a->all_day) cJSON_AddBoolToObject(o, "all_day", true);
        if (a->repeat) cJSON_AddStringToObject(o, "repeat", cal_repeat_name(a->repeat));
        if (a->person[0]) cJSON_AddStringToObject(o, "person", a->person);
        if (a->notes[0]) cJSON_AddStringToObject(o, "notes", a->notes);
        cJSON_AddItemToArray(arr, o);
    }
    char *json = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    if (!json) return;
    FILE *f = fopen(PATH ".tmp", "w");
    if (f) {
        bool ok = fputs(json, f) >= 0;
        ok &= fclose(f) == 0;
        if (ok) {
            remove(PATH);
            rename(PATH ".tmp", PATH);
        }
    }
    free(json);
}

static void load(void)
{
    FILE *f = fopen(PATH, "r");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = len > 0 ? heap_caps_malloc(len + 1, MALLOC_CAP_SPIRAM) : NULL;
    size_t got = buf ? fread(buf, 1, len, f) : 0;
    fclose(f);
    if (!buf) return;
    buf[got] = 0;
    cJSON *arr = cJSON_Parse(buf);
    free(buf);
    const cJSON *o;
    time_t now = time(NULL);
    cJSON_ArrayForEach(o, arr) {
        if (s_n >= APPOINTMENTS_MAX) break;
        appointment_t *a = &s_all[s_n];
        memset(a, 0, sizeof(*a));
        a->id = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(o, "id"));
        copy(a->title, sizeof(a->title), cJSON_GetStringValue(cJSON_GetObjectItem(o, "title")));
        a->start = (time_t)cJSON_GetNumberValue(cJSON_GetObjectItem(o, "start"));
        const cJSON *e = cJSON_GetObjectItem(o, "end");
        a->end = cJSON_IsNumber(e) ? (time_t)e->valuedouble : 0;
        a->all_day = cJSON_IsTrue(cJSON_GetObjectItem(o, "all_day"));
        cal_parse_repeat(cJSON_GetStringValue(cJSON_GetObjectItem(o, "repeat")), &a->repeat);
        copy(a->person, sizeof(a->person), cJSON_GetStringValue(cJSON_GetObjectItem(o, "person")));
        copy(a->notes, sizeof(a->notes), cJSON_GetStringValue(cJSON_GetObjectItem(o, "notes")));
        if (a->id >= s_next_id) s_next_id = a->id + 1;
        bool stale = now > 1600000000 && a->repeat == CAL_NONE && end_of(a) < now - KEEP_PAST;
        if (a->title[0] && a->start && !stale) s_n++;
    }
    cJSON_Delete(arr);
    ESP_LOGI(TAG, "%d appointment(s)", s_n);
}

esp_err_t appointments_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_all = heap_caps_calloc(APPOINTMENTS_MAX, sizeof(appointment_t), MALLOC_CAP_SPIRAM);
    if (!s_lock || !s_all) return ESP_ERR_NO_MEM;
    load();
    return ESP_OK;
}

// ---------------------------------------------------------------- changes

static int find(int id)
{
    for (int i = 0; i < s_n; i++) if (s_all[i].id == id) return i;
    return -1;
}

esp_err_t appointments_add(appointment_t *a)
{
    if (!s_lock || !a->title[0] || !a->start) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = ESP_ERR_NO_MEM;
    if (s_n < APPOINTMENTS_MAX) {
        a->id = s_next_id++;
        s_all[s_n++] = *a;
        save();
        err = ESP_OK;
    }
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t appointments_update(const appointment_t *a)
{
    if (!s_lock) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int i = find(a->id);
    if (i >= 0) {
        s_all[i] = *a;
        save();
    }
    xSemaphoreGive(s_lock);
    return i >= 0 ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t appointments_delete(int id)
{
    if (!s_lock) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int i = find(id);
    if (i >= 0) {
        s_all[i] = s_all[--s_n];
        save();
    }
    xSemaphoreGive(s_lock);
    return i >= 0 ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t appointments_get(int id, appointment_t *out)
{
    if (!s_lock) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int i = find(id);
    if (i >= 0) *out = s_all[i];
    xSemaphoreGive(s_lock);
    return i >= 0 ? ESP_OK : ESP_ERR_NOT_FOUND;
}

// ---------------------------------------------------------------- reading

static int by_start(const void *x, const void *y)
{
    time_t a = ((const appointment_t *)x)->start, b = ((const appointment_t *)y)->start;
    return a < b ? -1 : a > b;
}

int appointments_list(time_t from, time_t to, const char *person, const char *query,
                      appointment_t *out, int max)
{
    if (!s_lock) return 0;
    int n = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_n; i++) {
        const appointment_t *a = &s_all[i];
        if (person && person[0] && a->person[0] && strcasecmp(person, a->person) != 0) continue;
        if (query && query[0] && !strcasestr(a->title, query) && !strcasestr(a->notes, query)) continue;
        time_t dur = end_of(a) - a->start;
        // Occurrences overlapping [from, to): start the search one duration early.
        for (time_t t = cal_next(a->start, a->repeat, from - dur); t && t < to && n < max;
             t = a->repeat ? cal_next(a->start, a->repeat, t + 1) : 0) {
            out[n] = *a;
            out[n].start = t;
            out[n].end = a->end ? t + dur : 0;
            n++;
        }
    }
    xSemaphoreGive(s_lock);
    qsort(out, n, sizeof(*out), by_start);
    return n;
}

static void when_text(const appointment_t *a, char *buf, size_t len)
{
    struct tm s, e;
    localtime_r(&a->start, &s);
    char day[24], t1[8], t2[8];
    strftime(day, sizeof(day), "%a %d %b", &s);
    if (a->all_day) {
        snprintf(buf, len, "%s, all day", day);
        return;
    }
    strftime(t1, sizeof(t1), "%H:%M", &s);
    if (a->end > a->start) {
        localtime_r(&a->end, &e);
        strftime(t2, sizeof(t2), "%H:%M", &e);
        snprintf(buf, len, "%s %s-%s", day, t1, t2);
    } else {
        snprintf(buf, len, "%s %s", day, t1);
    }
}

char *appointments_summary(int days)
{
    time_t now = time(NULL);
    appointment_t *occ = heap_caps_malloc(60 * sizeof(*occ), MALLOC_CAP_SPIRAM);
    if (!occ) return NULL;
    int n = appointments_list(now, now + days * 86400L, NULL, NULL, occ, 60);
    if (!n) {
        free(occ);
        return NULL;
    }
    size_t cap = 160 + n * 320;
    char *out = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    if (out) {
        size_t used = 0;
        for (int i = 0; i < n && used < cap - 1; i++) {
            char when[48];
            when_text(&occ[i], when, sizeof(when));
            used += snprintf(out + used, cap - used, "- %s: %s%s%s%s%s%s%s\n", when, occ[i].title,
                             occ[i].person[0] ? " (for " : "", occ[i].person, occ[i].person[0] ? ")" : "",
                             occ[i].repeat ? " [repeats " : "", occ[i].repeat ? cal_repeat_name(occ[i].repeat) : "",
                             occ[i].repeat ? "]" : "");
            if (occ[i].notes[0] && used < cap - 1) used += snprintf(out + used, cap - used, "  note: %s\n", occ[i].notes);
        }
    }
    free(occ);
    return out;
}

cJSON *appointments_json(int days)
{
    cJSON *r = cJSON_CreateObject();
    time_t now = time(NULL);
    appointment_t *occ = heap_caps_malloc(60 * sizeof(*occ), MALLOC_CAP_SPIRAM);
    int n = occ ? appointments_list(now, now + days * 86400L, NULL, NULL, occ, 60) : 0;
    if (!n) cJSON_AddStringToObject(r, "upcoming", "nothing in the next two weeks");
    for (int i = 0; i < n; i++) {
        char key[8], when[48], line[200];
        snprintf(key, sizeof(key), "%d", i + 1);
        when_text(&occ[i], when, sizeof(when));
        snprintf(line, sizeof(line), "%s: %s%s%s", when, occ[i].title, occ[i].person[0] ? " - " : "", occ[i].person);
        cJSON_AddStringToObject(r, key, line);
    }
    free(occ);
    return r;
}

// ---------------------------------------------------------------- iCalendar export

static void ics_text(char **p, size_t *left, const char *key, const char *val)
{
    int n = snprintf(*p, *left, "%s:", key);
    *p += n; *left -= n;
    for (; *val && *left > 4; val++) {                  // escape , ; \ and newlines
        if (*val == ',' || *val == ';' || *val == '\\') { *(*p)++ = '\\'; (*left)--; }
        if (*val == '\n') { *(*p)++ = '\\'; *(*p)++ = 'n'; *left -= 2; continue; }
        *(*p)++ = *val;
        (*left)--;
    }
    n = snprintf(*p, *left, "\r\n");
    *p += n; *left -= n;
}

char *appointments_ics(void)
{
    if (!s_lock) return NULL;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t cap = 256 + s_n * 640;
    char *out = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    if (out) {
        char *p = out;
        size_t left = cap;
        int n = snprintf(p, left, "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//esp32-voice-assistant//Jarvis//EN\r\n");
        p += n; left -= n;
        for (int i = 0; i < s_n && left > 700; i++) {
            const appointment_t *a = &s_all[i];
            struct tm s, e;
            time_t end = end_of(a);
            char ds[24], de[24];
            if (a->all_day) {
                localtime_r(&a->start, &s);
                localtime_r(&end, &e);
                strftime(ds, sizeof(ds), ";VALUE=DATE:%Y%m%d", &s);
                strftime(de, sizeof(de), ";VALUE=DATE:%Y%m%d", &e);
            } else {
                gmtime_r(&a->start, &s);
                gmtime_r(&end, &e);
                strftime(ds, sizeof(ds), ":%Y%m%dT%H%M%SZ", &s);
                strftime(de, sizeof(de), ":%Y%m%dT%H%M%SZ", &e);
            }
            n = snprintf(p, left, "BEGIN:VEVENT\r\nUID:jarvis-%d@esp32-voice-assistant\r\nDTSTAMP%s\r\nDTSTART%s\r\nDTEND%s\r\n",
                         a->id, a->all_day ? ":20260101T000000Z" : ds, ds, de);
            p += n; left -= n;
            static const char *const rr[] = { "", "DAILY", "WEEKLY", "MONTHLY", "YEARLY" };
            if (a->repeat) { n = snprintf(p, left, "RRULE:FREQ=%s\r\n", rr[a->repeat]); p += n; left -= n; }
            ics_text(&p, &left, "SUMMARY", a->title);
            if (a->notes[0]) ics_text(&p, &left, "DESCRIPTION", a->notes);
            n = snprintf(p, left, "END:VEVENT\r\n");
            p += n; left -= n;
        }
        snprintf(p, left, "END:VCALENDAR\r\n");
    }
    xSemaphoreGive(s_lock);
    return out;
}
