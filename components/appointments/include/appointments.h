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
    int    remind;       // minutes before to remind (0 = at the start), -1 = no reminder
    int    interval;     // repeat every N periods (subscribed calendars; 1 = every)
    time_t until;        // no repeats after this (0 = forever)
    int    source;       // 0 = the board's own calendar, 1..3 = subscribed calendar (read-only)
} appointment_t;

#define APPOINTMENTS_SUBSCRIBED_MAX 400   // events kept from subscribed calendars

esp_err_t appointments_init(void);
esp_err_t appointments_add(appointment_t *a);           // assigns a->id
esp_err_t appointments_update(const appointment_t *a);
esp_err_t appointments_delete(int id);
esp_err_t appointments_get(int id, appointment_t *out);
/** Occurrences in [from,to) (repeats expanded), soonest first, optionally for one
 *  person ("" or NULL = everyone) and/or whose title/notes contain `query`. Returns count. */
int appointments_list(time_t from, time_t to, const char *person, const char *query,
                      appointment_t *out, int max);
/** Subscribed (read-only) calendars: replace the events from source 1..3. */
void appointments_set_subscribed(int source, const appointment_t *events, int n, const char *status);
/** Update a subscribed calendar's status only (its events stay as they were). */
void appointments_set_subscribed_status(int source, const char *status);
/** Plain-language status of the subscribed calendars ("" if none). */
const char *appointments_subscribed_status(void);
/** Reminder for an appointment, own or subscribed (minutes before, -1 = none). */
esp_err_t appointments_set_reminder(int id, int minutes);
/** Reminders due now (each occurrence once): calls due() with the occurrence. */
void appointments_check_reminders(void (*due)(const appointment_t *occurrence));
/** The same at a given time (for tests). */
void appointments_check_reminders_at(time_t now, void (*due)(const appointment_t *occurrence));

/** The next `days` days as text for the system instruction (caller frees; NULL if empty). */
char *appointments_summary(int days);
/** The whole calendar as an iCalendar (.ics) file (caller frees). */
char *appointments_ics(void);
/** The next `days` days for the diagnostics page. */
cJSON *appointments_json(int days);
