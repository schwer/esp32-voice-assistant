// SPDX-License-Identifier: MIT
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "settings.h"
#include "storage.h"
#include "transcripts.h"

static const char *TAG = "transcripts";
#define DIR STORAGE_SD_DIR "/conversations"

static QueueHandle_t s_q;               // char * (PSRAM), written to the card by the writer task
static char *s_pending;                 // what the user said, until Jarvis answers it
static bool s_header;                   // this conversation's header is written
static char s_status[96] = "not started";

static char *dup_psram(const char *s)
{
    size_t n = strlen(s) + 1;
    char *d = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (d) memcpy(d, s, n);
    return d;
}

static void writer_task(void *arg)
{
    for (;;) {
        char *line;
        if (xQueueReceive(s_q, &line, portMAX_DELAY) != pdTRUE) continue;
        char path[64] = DIR "/unknown-date.txt";
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        if (tm.tm_year > 120) strftime(path, sizeof(path), DIR "/%Y-%m-%d.txt", &tm);
        mkdir(STORAGE_SD_DIR, 0755);
        mkdir(DIR, 0755);
        FILE *f = fopen(path, "a");
        do {                                            // write everything queued in one go
            if (f) fputs(line, f);
            free(line);
        } while (xQueueReceive(s_q, &line, 0) == pdTRUE);
        if (f) {
            fclose(f);
            snprintf(s_status, sizeof(s_status), "saving to the microSD card (%s)", path + strlen(STORAGE_SD_ROOT) + 1);
        } else {
            strlcpy(s_status, "couldn't write to the microSD card", sizeof(s_status));
            ESP_LOGW(TAG, "%s: %s", s_status, path);
        }
    }
}

static bool enabled(void)
{
    return s_q && settings_get_transcripts() && storage_sd_ready();
}

static void put(char *line)
{
    if (line && xQueueSend(s_q, &line, 0) != pdTRUE) free(line);   // never block a conversation
}

esp_err_t transcripts_init(void)
{
    s_q = xQueueCreate(32, sizeof(char *));
    if (!s_q) return ESP_ERR_NO_MEM;
    // Stack in PSRAM: it only writes to the SD card (SDMMC), never to flash.
    if (xTaskCreateWithCaps(writer_task, "transcripts", 3072, NULL, 2, NULL, MALLOC_CAP_SPIRAM) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    strlcpy(s_status, !settings_get_transcripts() ? "off (setup page)"
                      : storage_sd_ready() ? "on: saved to the microSD card" : "no microSD card: not saving",
            sizeof(s_status));
    return ESP_OK;
}

void transcripts_begin(void)
{
    free(s_pending);
    s_pending = NULL;
    s_header = false;
}

void transcripts_end(void)
{
    transcripts_begin();                                // an unanswered last utterance isn't kept
}

void transcripts_user(const char *text)
{
    if (!enabled() || !text || !text[0]) return;
    if (s_pending) {                                    // several utterances before an answer: join them
        size_t n = strlen(s_pending) + strlen(text) + 2;
        char *j = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (j) snprintf(j, n, "%s %s", s_pending, text);
        free(s_pending);
        s_pending = j;
    } else {
        s_pending = dup_psram(text);
    }
}

void transcripts_assistant(const char *text)
{
    if (!enabled() || !text || !text[0]) return;
    char when[16] = "--:--:--";
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    if (tm.tm_year > 120) strftime(when, sizeof(when), "%H:%M:%S", &tm);
    if (!s_header) {
        char h[64];
        snprintf(h, sizeof(h), "\n--- Conversation at %.5s ---\n", when);
        put(dup_psram(h));
        s_header = true;
    }
    size_t n = strlen(text) + (s_pending ? strlen(s_pending) : 0) + 64;
    char *line = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (line) {
        if (s_pending) snprintf(line, n, "[%s] You: %s\n[%s] Jarvis: %s\n", when, s_pending, when, text);
        else snprintf(line, n, "[%s] Jarvis: %s\n", when, text);
        put(line);
    }
    free(s_pending);
    s_pending = NULL;
}

const char *transcripts_status(void)
{
    if (!settings_get_transcripts()) return "off (setup page)";
    if (!storage_sd_ready()) return "no microSD card: not saving";
    return s_status;
}
