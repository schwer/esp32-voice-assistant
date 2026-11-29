// SPDX-License-Identifier: MIT
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "settings.h"
#include "appointments.h"
#include "ics_parse.h"
#include "cal_link.h"
#include "calendar_sync.h"

static const char *TAG = "cal_sync";
#define EVERY_MS    (30 * 60 * 1000)
#define MAX_BYTES   (2 * 1024 * 1024)        // big shared calendars are cut here
#define PAST_S      86400L                    // keep events from a day ago...
#define AHEAD_S     (90L * 86400)             // ...to three months ahead

static TaskHandle_t s_task;
static bool (*s_online)(void);

typedef struct { appointment_t *ev; int n; time_t from, to; } collect_t;

static void keep(const ics_event_t *e, void *ctx)
{
    collect_t *c = ctx;
    if (c->n >= APPOINTMENTS_SUBSCRIBED_MAX) return;
    time_t end = e->end > e->start ? e->end : e->start + 3600;
    bool wanted = e->repeat ? (e->start < c->to && (!e->until || e->until >= c->from))
                            : (e->start < c->to && end >= c->from);
    if (!wanted) return;
    appointment_t *a = &c->ev[c->n++];
    memset(a, 0, sizeof(*a));
    snprintf(a->title, sizeof(a->title), "%s", e->summary);
    snprintf(a->notes, sizeof(a->notes), "%s", e->location);
    a->start = e->start;
    a->end = e->end;
    a->all_day = e->all_day;
    a->repeat = e->repeat;
    a->interval = e->interval;
    a->until = e->until;
    a->remind = -1;
}

/** Download one calendar into a PSRAM buffer. Returns its length, or -1 (why in `err`). */
static int fetch(const char *link, char **out, char *err, size_t err_len)
{
    // webcal:// -> https://; Google embed/share links -> the calendar's public feed.
    char url[600];
    bool google_public;
    if (!cal_link_to_feed(link, url, sizeof(url), &google_public)) {
        snprintf(err, err_len, "the link must start with https:// or webcal://");
        return -1;
    }
    esp_http_client_config_t cfg = {
        .url = url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 20000,
        .buffer_size = 4096,
        .buffer_size_tx = 1024,                 // long secret links
        .max_redirection_count = 5,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) { snprintf(err, err_len, "out of memory"); return -1; }
    int len = -1;
    char *buf = NULL;
    if (esp_http_client_open(c, 0) == ESP_OK) {
        esp_http_client_fetch_headers(c);
        int status = esp_http_client_get_status_code(c);
        if (status == 200) {
            size_t cap = 256 * 1024, got = 0;
            buf = heap_caps_malloc(cap + 1, MALLOC_CAP_SPIRAM);
            int r;
            while (buf && (r = esp_http_client_read(c, buf + got, cap - got)) > 0) {
                got += r;
                if (got == cap && cap < MAX_BYTES) {     // grow
                    char *bigger = heap_caps_realloc(buf, cap * 2 + 1, MALLOC_CAP_SPIRAM);
                    if (!bigger) break;
                    buf = bigger;
                    cap *= 2;
                }
                if (got == cap) break;                   // at the limit: use what we have
            }
            if (buf) {
                buf[got] = 0;
                len = (int)got;
            } else {
                snprintf(err, err_len, "out of memory");
            }
        } else {
            if (google_public && (status == 404 || status == 403 || status == 401)) {
                snprintf(err, err_len, "this Google calendar isn't public. Make it public (Settings > Access "
                         "permissions) or paste its Secret address in iCal format instead");
            } else {
                snprintf(err, err_len, status == 404 ? "the link wasn't found (404): check it, or that the "
                         "calendar is still shared" : status == 401 || status == 403 ? "access denied (%d): use the "
                         "secret/private iCal link" : "the server answered HTTP %d", status);
            }
        }
    } else {
        snprintf(err, err_len, "couldn't connect (check the link and Wi-Fi)");
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    if (len < 0) free(buf);
    *out = len >= 0 ? buf : NULL;
    return len;
}

static void sync_all(void)
{
    collect_t col = { .ev = heap_caps_malloc(APPOINTMENTS_SUBSCRIBED_MAX * sizeof(appointment_t), MALLOC_CAP_SPIRAM) };
    if (!col.ev) return;
    time_t now = time(NULL);
    col.from = now - PAST_S;
    col.to = now + AHEAD_S;
    for (int i = 0; i < 3; i++) {
        const char *link = settings_get_ics(i);
        if (!link[0]) {
            appointments_set_subscribed(i + 1, NULL, 0, "");
            continue;
        }
        char err[180] = "", status[200];
        char *text = NULL;
        int len = fetch(link, &text, err, sizeof(err));
        if (len < 0) {
            snprintf(status, sizeof(status), "couldn't sync: %s", err);
            ESP_LOGW(TAG, "calendar %d: %s", i + 1, status);
            // Keep the events from the last successful sync; just update the status.
            appointments_set_subscribed_status(i + 1, status);
            continue;
        }
        col.n = 0;
        int events = ics_parse(text, len, keep, &col);
        free(text);
        struct tm tm;
        char when[8];
        localtime_r(&now, &tm);
        strftime(when, sizeof(when), "%H:%M", &tm);
        snprintf(status, sizeof(status), "%d event%s in the next 3 months (of %d), synced %s%s", col.n,
                 col.n == 1 ? "" : "s", events, when, len >= MAX_BYTES ? " (cut at 2 MB)" : "");
        appointments_set_subscribed(i + 1, col.ev, col.n, status);
        ESP_LOGI(TAG, "calendar %d: %s", i + 1, status);
    }
    free(col.ev);
}

static void sync_task(void *arg)
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(EVERY_MS));
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        bool any = settings_get_ics(0)[0] || settings_get_ics(1)[0] || settings_get_ics(2)[0];
        if (!any) {
            for (int i = 1; i <= 3; i++) appointments_set_subscribed(i, NULL, 0, "");
            continue;
        }
        if (tm.tm_year <= 120 || (s_online && !s_online())) {
            vTaskDelay(pdMS_TO_TICKS(60 * 1000));     // wait for the clock / Wi-Fi, then try again
            xTaskNotifyGive(s_task);
            continue;
        }
        sync_all();
    }
}

esp_err_t calendar_sync_start(bool (*online)(void))
{
    s_online = online;
    // Stack in PSRAM: it downloads and parses, never writes flash.
    if (xTaskCreateWithCaps(sync_task, "cal_sync", 8192, NULL, 2, &s_task, MALLOC_CAP_SPIRAM) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    xTaskNotifyGive(s_task);                          // first sync as soon as possible
    return ESP_OK;
}

void calendar_sync_now(void)
{
    if (s_task) xTaskNotifyGive(s_task);
}
