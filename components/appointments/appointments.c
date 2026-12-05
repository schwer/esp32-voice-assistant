// SPDX-License-Identifier: MIT
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "storage.h"
#include "appointments.h"

static const char *TAG = "calendar";
#define PATH STORAGE_ROOT "/calendar.json"
#define KEEP_PAST (30L * 86400)            // one-offs are forgotten 30 days after they end

static appointment_t *s_all;               // PSRAM: the board's own calendar
static int s_n, s_next_id = 1;
static SemaphoreHandle_t s_lock;
// Subscribed calendars (read-only, ids from 100000 up, rebuilt on every sync).
static appointment_t *s_sub;
static int s_n_sub;
EXT_RAM_BSS_ATTR static char s_sub_status[3][200];   // PSRAM: internal RAM is scarce
// Reminders asked for on subscribed events: keyed by source, title and first start.
#define OVERLAYS 50
EXT_RAM_BSS_ATTR static struct { uint32_t key; int remind; } s_over[OVERLAYS];
static int s_n_over;
#define SUB_ID_BASE 100000

static uint32_t event_key(const appointment_t *a)
{
    uint32_t h = 2166136261u ^ (uint32_t)a->source;        // FNV-1a
    for (const char *p = a->title; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    for (int i = 0; i < 8; i++) h = (h ^ (uint8_t)((uint64_t)a->start >> (i * 8))) * 16777619u;
    return h;
}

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
        if (a->remind >= 0) cJSON_AddNumberToObject(o, "remind", a->remind);
        cJSON_AddItemToArray(arr, o);
    }
    cJSON *root = cJSON_CreateObject();
    cJSON_AddItemToObject(root, "appointments", arr);
    cJSON *ov = cJSON_AddArrayToObject(root, "reminders_on_subscribed");
    for (int i = 0; i < s_n_over; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "key", s_over[i].key);
        cJSON_AddNumberToObject(o, "remind", s_over[i].remind);
        cJSON_AddItemToArray(ov, o);
    }
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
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
    cJSON *root = cJSON_Parse(buf);
    free(buf);
    // Older files are a bare array of appointments.
    cJSON *arr = cJSON_IsArray(root) ? root : cJSON_GetObjectItem(root, "appointments");
    const cJSON *o;
    cJSON_ArrayForEach(o, cJSON_GetObjectItem(root, "reminders_on_subscribed")) {
        if (s_n_over >= OVERLAYS) break;
        s_over[s_n_over].key = (uint32_t)cJSON_GetNumberValue(cJSON_GetObjectItem(o, "key"));
        s_over[s_n_over].remind = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(o, "remind"));
        s_n_over++;
    }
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
        const cJSON *rm = cJSON_GetObjectItem(o, "remind");
        a->remind = cJSON_IsNumber(rm) ? (int)rm->valuedouble : -1;
        a->interval = 1;
        if (a->id >= s_next_id) s_next_id = a->id + 1;
        bool stale = now > 1600000000 && a->repeat == CAL_NONE && end_of(a) < now - KEEP_PAST;
        if (a->title[0] && a->start && !stale) s_n++;
    }
    cJSON_Delete(root);
    ESP_LOGI(TAG, "%d appointment(s)", s_n);
}

esp_err_t appointments_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_all = heap_caps_calloc(APPOINTMENTS_MAX, sizeof(appointment_t), MALLOC_CAP_SPIRAM);
    s_sub = heap_caps_calloc(APPOINTMENTS_SUBSCRIBED_MAX, sizeof(appointment_t), MALLOC_CAP_SPIRAM);
    if (!s_lock || !s_all || !s_sub) return ESP_ERR_NO_MEM;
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
        a->source = 0;
        if (a->interval < 1) a->interval = 1;
        s_all[s_n++] = *a;
        save();
        err = ESP_OK;
    }
    xSemaphoreGive(s_lock);
    return err;
}

static int find_sub(int id)
{
    for (int i = 0; i < s_n_sub; i++) if (s_sub[i].id == id) return i;
    return -1;
}

static int overlay(const appointment_t *a)
{
    uint32_t k = event_key(a);
    for (int i = 0; i < s_n_over; i++) if (s_over[i].key == k) return s_over[i].remind;
    return -1;
}

esp_err_t appointments_update(const appointment_t *a)
{
    if (!s_lock) return ESP_ERR_INVALID_STATE;
    if (a->id >= SUB_ID_BASE) return ESP_ERR_NOT_SUPPORTED;      // subscribed: read-only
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
    if (id >= SUB_ID_BASE) return ESP_ERR_NOT_SUPPORTED;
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
    int i = find(id), j = i < 0 ? find_sub(id) : -1;
    if (i >= 0) *out = s_all[i];
    if (j >= 0) {
        *out = s_sub[j];
        out->remind = overlay(out);
    }
    xSemaphoreGive(s_lock);
    return i >= 0 || j >= 0 ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t appointments_set_reminder(int id, int minutes)
{
    if (!s_lock) return ESP_ERR_INVALID_STATE;
    if (minutes < -1) minutes = -1;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = ESP_ERR_NOT_FOUND;
    int i = find(id);
    if (i >= 0) {
        s_all[i].remind = minutes;
        err = ESP_OK;
    } else if ((i = find_sub(id)) >= 0) {
        uint32_t k = event_key(&s_sub[i]);
        int o = 0;
        while (o < s_n_over && s_over[o].key != k) o++;
        if (minutes < 0) {
            if (o < s_n_over) s_over[o] = s_over[--s_n_over];
        } else {
            if (o == s_n_over && s_n_over < OVERLAYS) s_n_over++;
            if (o < OVERLAYS) s_over[o] = (typeof(s_over[0])){ k, minutes };
        }
        err = ESP_OK;
    }
    if (err == ESP_OK) save();
    xSemaphoreGive(s_lock);
    return err;
}

void appointments_set_subscribed(int source, const appointment_t *events, int n, const char *status)
{
    if (!s_lock || source < 1 || source > 3) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int k = 0;                                      // keep the other sources' events
    for (int i = 0; i < s_n_sub; i++) if (s_sub[i].source != source) s_sub[k++] = s_sub[i];
    for (int i = 0; i < n && k < APPOINTMENTS_SUBSCRIBED_MAX; i++) {
        s_sub[k] = events[i];
        s_sub[k].source = source;
        s_sub[k].id = SUB_ID_BASE + source * 10000 + i;
        s_sub[k].remind = -1;
        k++;
    }
    s_n_sub = k;
    snprintf(s_sub_status[source - 1], sizeof(s_sub_status[0]), "%s", status ? status : "");
    xSemaphoreGive(s_lock);
}

void appointments_set_subscribed_status(int source, const char *status)
{
    if (!s_lock || source < 1 || source > 3) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(s_sub_status[source - 1], sizeof(s_sub_status[0]), "%s", status ? status : "");
    xSemaphoreGive(s_lock);
}

const char *appointments_subscribed_status(void)
{
    EXT_RAM_BSS_ATTR static char buf[640];
    buf[0] = 0;
    for (int i = 0; i < 3; i++) {
        if (!s_sub_status[i][0]) continue;
        size_t used = strlen(buf);
        snprintf(buf + used, sizeof(buf) - used, "%scalendar %d: %.200s", used ? "; " : "", i + 1, s_sub_status[i]);
    }
    return buf;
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
    for (int i = 0; i < s_n + s_n_sub; i++) {
        const appointment_t *a = i < s_n ? &s_all[i] : &s_sub[i - s_n];
        if (person && person[0] && a->person[0] && strcasecmp(person, a->person) != 0) continue;
        if (query && query[0] && !strcasestr(a->title, query) && !strcasestr(a->notes, query)) continue;
        time_t dur = end_of(a) - a->start;
        int remind = i < s_n ? a->remind : overlay(a);
        // Occurrences overlapping [from, to): start the search one duration early.
        for (time_t t = cal_next_every(a->start, a->repeat, a->interval, a->until, from - dur); t && t < to && n < max;
             t = a->repeat ? cal_next_every(a->start, a->repeat, a->interval, a->until, t + 1) : 0) {
            out[n] = *a;
            out[n].start = t;
            out[n].end = a->end ? t + dur : 0;
            out[n].remind = remind;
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
            char rem[40] = "";
            if (occ[i].remind >= 0) snprintf(rem, sizeof(rem), " [reminder %d min before]", occ[i].remind);
            used += snprintf(out + used, cap - used, "- %s: %s%s%s%s%s%s%s%s%s\n", when, occ[i].title,
                             occ[i].person[0] ? " (for " : "", occ[i].person, occ[i].person[0] ? ")" : "",
                             occ[i].repeat ? " [repeats " : "", occ[i].repeat ? cal_repeat_name(occ[i].repeat) : "",
                             occ[i].repeat ? "]" : "", rem, occ[i].source ? " [subscribed calendar]" : "");
            if (occ[i].notes[0] && used < cap - 1) used += snprintf(out + used, cap - used, "  note: %s\n", occ[i].notes);
        }
    }
    free(occ);
    return out;
}

void appointments_check_reminders(void (*due)(const appointment_t *occurrence))
{
    appointments_check_reminders_at(time(NULL), due);
}

void appointments_check_reminders_at(time_t now, void (*due)(const appointment_t *occurrence))
{
    // Each occurrence once: remember the starts already reminded about (RAM; a restart
    // inside the 2-minute window could repeat one, which is acceptable).
    static time_t done[16];
    static unsigned done_head;
    appointment_t *occ = heap_caps_malloc(24 * sizeof(*occ), MALLOC_CAP_SPIRAM);
    if (!occ) return;
    // Anything starting in the next day can have a reminder due now.
    int n = appointments_list(now - 120, now + 86400, NULL, NULL, occ, 24);
    for (int i = 0; i < n; i++) {
        if (occ[i].remind < 0) continue;
        time_t at = occ[i].start - occ[i].remind * 60L;
        if (at > now || now - at > 120) continue;      // not yet, or missed by more than 2 min
        time_t key = occ[i].start ^ (time_t)occ[i].id;
        bool seen = false;
        for (int k = 0; k < 16; k++) seen |= done[k] == key;
        if (seen) continue;
        done[done_head++ % 16] = key;
        due(&occ[i]);
    }
    free(occ);
}

cJSON *appointments_json(int days)
{
    cJSON *r = cJSON_CreateObject();
    time_t now = time(NULL);
    appointment_t *occ = heap_caps_malloc(60 * sizeof(*occ), MALLOC_CAP_SPIRAM);
    int n = occ ? appointments_list(now, now + days * 86400L, NULL, NULL, occ, 60) : 0;
    if (!n) cJSON_AddStringToObject(r, "upcoming", "nothing in the next two weeks");
    if (appointments_subscribed_status()[0]) cJSON_AddStringToObject(r, "subscribed", appointments_subscribed_status());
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
