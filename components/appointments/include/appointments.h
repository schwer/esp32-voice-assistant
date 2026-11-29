// SPDX-License-Identifier: MIT
//
// Calendar: appointments kept on flash (/data/calendar.json), added and changed by
// Gemini's calendar tools; the next two weeks go into every conversation's context.
#pragma once
#include <stdbool.h>
#include <time.h>
#include "esp_err.h"
#include "cJSON.h"
#include "calendar_logic.h"

#define APPOINTMENTS_MAX 200

typedef struct {
    int    id;
    char   title[96];
    time_t start;
    time_t end;          // 0 = unspecified
    bool   all_day;
    cal_repeat_t repeat;
    char   person[32];   // "" = everyone
    char   notes[160];
} appointment_t;

esp_err_t appointments_init(void);
esp_err_t appointments_add(appointment_t *a);           // assigns a->id
esp_err_t appointments_update(const appointment_t *a);
esp_err_t appointments_delete(int id);
esp_err_t appointments_get(int id, appointment_t *out);
/** Occurrences in [from,to) (repeats expanded), soonest first, optionally for one
 *  person ("" or NULL = everyone) and/or whose title/notes contain `query`. Returns count. */
int appointments_list(time_t from, time_t to, const char *person, const char *query,
                      appointment_t *out, int max);
/** The next `days` days as text for the system instruction (caller frees; NULL if empty). */
char *appointments_summary(int days);
/** The whole calendar as an iCalendar (.ics) file (caller frees). */
char *appointments_ics(void);
/** The next `days` days for the diagnostics page. */
cJSON *appointments_json(int days);
