// SPDX-License-Identifier: MIT
// Calendar reminders (components/appointments/appointments.c, compiled with the
// stand-in headers in shim/): when a reminder is due, that it comes once per
// occurrence, repeats, reminders on subscribed calendars, and what is saved.
// Built with -D_GNU_SOURCE (see the Makefile), as the firmware is.
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "appointments.h"
#include "host_fs.h"
#include "test.h"

static time_t local(int y, int mo, int d, int h, int mi, int s)
{
    struct tm t = { .tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = d, .tm_hour = h, .tm_min = mi, .tm_sec = s,
                    .tm_isdst = -1 };
    return mktime(&t);
}

// Reminders that came due in the last check.
static appointment_t g_due[16];
static int g_n_due;
static void on_due(const appointment_t *a) { if (g_n_due < 16) g_due[g_n_due++] = *a; }

static int check(time_t now)
{
    g_n_due = 0;
    appointments_check_reminders_at(now, on_due);
    return g_n_due;
}

static int add(const char *title, time_t start, int remind, cal_repeat_t repeat)
{
    appointment_t a;
    memset(&a, 0, sizeof(a));
    snprintf(a.title, sizeof(a.title), "%s", title);
    a.start = start;
    a.remind = remind;
    a.repeat = repeat;
    CHECK(appointments_add(&a) == ESP_OK);
    return a.id;
}

static char *read_all(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *s = malloc(n + 1);
    s[fread(s, 1, n, f)] = 0;
    fclose(f);
    return s;
}

static void reminder_comes_on_time_once(void)
{
    time_t start = local(2026, 11, 16, 10, 0, 0);
    int id = add("Dentist", start, 15, CAL_NONE);
    CHECK(check(start - 15 * 60 - 1) == 0);              // 09:44:59: not yet
    CHECK(check(start - 15 * 60) == 1);                  // 09:45
    CHECK(g_due[0].id == id && g_due[0].start == start && strcmp(g_due[0].title, "Dentist") == 0);
    CHECK(check(start - 15 * 60 + 30) == 0);             // already said: not again
    CHECK(check(start - 13 * 60) == 0);
    CHECK(check(start) == 0);
    appointments_delete(id);
}

static void missed_reminders(void)
{
    // A reminder is said up to 2 minutes late (the check runs every few seconds); after
    // that it's skipped rather than announced long after the fact.
    time_t start = local(2026, 11, 16, 11, 0, 0);
    int a = add("Call Sam", start, 0, CAL_NONE);
    CHECK(check(start + 120) == 1);
    int b = add("Call Jo", start + 3600, 0, CAL_NONE);
    CHECK(check(start + 3600 + 121) == 0);
    appointments_delete(a);
    appointments_delete(b);
}

static void no_reminder(void)
{
    time_t start = local(2026, 11, 16, 12, 0, 0);
    int id = add("Lunch", start, -1, CAL_NONE);
    for (int m = -30; m <= 2; m++) CHECK(check(start + m * 60) == 0);
    appointments_delete(id);
}

static void several_due_together(void)
{
    time_t start = local(2026, 11, 16, 14, 0, 0);
    int a = add("Piano", start, 10, CAL_NONE);
    int b = add("Pick up kids", start - 5 * 60, 5, CAL_NONE);   // both due at 13:50
    CHECK(check(start - 10 * 60) == 2);
    appointments_delete(a);
    appointments_delete(b);
}

static void repeating_reminders(void)
{
    // A weekly study session reminds every week, each occurrence once.
    time_t first = local(2026, 11, 17, 18, 0, 0);       // Tuesday
    int id = add("Study: chemistry", first, 30, CAL_WEEKLY);
    for (int w = 0; w < 3; w++) {
        time_t occ = local(2026, 11, 17 + 7 * w, 18, 0, 0);
        CHECK(check(occ - 30 * 60) == 1);
        CHECK(g_n_due == 1 && g_due[0].start == occ && g_due[0].id == id);
        CHECK(check(occ - 29 * 60) == 0);
    }
    CHECK(check(local(2026, 11, 20, 17, 30, 0)) == 0);   // not on other days
    appointments_delete(id);
}

static void changing_and_deleting(void)
{
    time_t start = local(2026, 11, 18, 9, 0, 0);
    int id = add("Standup", start, -1, CAL_NONE);
    CHECK(appointments_set_reminder(id, 5) == ESP_OK);
    CHECK(check(start - 5 * 60) == 1);
    int id2 = add("Standup 2", start + 86400, 5, CAL_NONE);
    CHECK(appointments_set_reminder(id2, -7) == ESP_OK);   // anything below -1 means off
    appointment_t got;
    CHECK(appointments_get(id2, &got) == ESP_OK && got.remind == -1);
    CHECK(check(start + 86400 - 5 * 60) == 0);
    int id3 = add("Standup 3", start + 2 * 86400, 5, CAL_NONE);
    CHECK(appointments_delete(id3) == ESP_OK);
    CHECK(check(start + 2 * 86400 - 5 * 60) == 0);       // deleted: no reminder
    CHECK(appointments_set_reminder(9999, 5) == ESP_ERR_NOT_FOUND);
    appointments_delete(id);
    appointments_delete(id2);
}

static void subscribed_calendars(void)
{
    // Events from a subscribed calendar have no reminder until one is asked for.
    time_t start = local(2026, 11, 19, 20, 0, 0);
    appointment_t ev;
    memset(&ev, 0, sizeof(ev));
    snprintf(ev.title, sizeof(ev.title), "Match");
    ev.start = start;
    ev.interval = 1;
    appointments_set_subscribed(1, &ev, 1, "1 event");
    CHECK(check(start) == 0);
    appointment_t found[4];
    int n = appointments_list(start - 60, start + 60, NULL, "match", found, 4);
    CHECK(n == 1);
    CHECK(appointments_update(&found[0]) == ESP_ERR_NOT_SUPPORTED);   // read-only
    CHECK(appointments_set_reminder(found[0].id, 10) == ESP_OK);
    CHECK(check(start - 10 * 60) == 1 && strcmp(g_due[0].title, "Match") == 0);
    // The next sync rebuilds the events; the reminder sticks to the same event.
    appointments_set_subscribed(1, &ev, 1, "1 event");
    CHECK(appointments_list(start - 60, start + 60, NULL, "match", found, 4) == 1 && found[0].remind == 10);
    char *saved = read_all("build/fs/calendar.json");
    CHECK(saved && strstr(saved, "reminders_on_subscribed") && strstr(saved, "\"remind\":10"));
    free(saved);
}

static void reminders_are_saved(void)
{
    int id = add("Exam", local(2026, 12, 1, 9, 0, 0), 60, CAL_NONE);
    char *saved = read_all("build/fs/calendar.json");
    cJSON *root = saved ? cJSON_Parse(saved) : NULL;
    free(saved);
    bool found = false;
    const cJSON *o;
    cJSON_ArrayForEach(o, cJSON_GetObjectItem(root, "appointments")) {
        if ((int)cJSON_GetNumberValue(cJSON_GetObjectItem(o, "id")) == id) {
            found = cJSON_GetNumberValue(cJSON_GetObjectItem(o, "remind")) == 60;
        }
    }
    CHECK(found);
    cJSON_Delete(root);
}

int main(void)
{
    setenv("TZ", "EST5EDT,M3.2.0,M11.1.0", 1);
    tzset();
    host_fresh_storage();
    CHECK(appointments_init() == ESP_OK);
    RUN(reminder_comes_on_time_once);
    RUN(missed_reminders);
    RUN(no_reminder);
    RUN(several_due_together);
    RUN(repeating_reminders);
    RUN(changing_and_deleting);
    RUN(subscribed_calendars);
    RUN(reminders_are_saved);
    TEST_MAIN_END("reminders");
}
