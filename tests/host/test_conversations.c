// SPDX-License-Identifier: MIT
// Saved conversations (components/conversations/conversations.c, compiled with the
// stand-in headers in shim/). Study mode depends on these: "save this study session"
// stores a "Study: <topic>" entry, and continuing later loads it and saves onto it.
// Built with -D_GNU_SOURCE (see the Makefile), as the firmware is.
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "conversations.h"
#include "host_fs.h"
#include "test.h"

static const char *str(const cJSON *r, const char *k) { const char *s = cJSON_GetStringValue(cJSON_GetObjectItem(r, k)); return s ? s : ""; }
static int num(const cJSON *r, const char *k) { return (int)cJSON_GetNumberValue(cJSON_GetObjectItem(r, k)); }
static bool exists(const char *path) { struct stat st; return stat(path, &st) == 0; }

static int save(const char *title, const char *summary)
{
    cJSON *r = conversations_save(title, summary);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(r, "saved")));
    int id = num(r, "id");
    cJSON_Delete(r);
    return id;
}

static cJSON *first_listed(void)
{
    cJSON *l = conversations_list();
    cJSON *c = cJSON_Duplicate(cJSON_GetArrayItem(cJSON_GetObjectItem(l, "conversations"), 0), true);
    cJSON_Delete(l);
    return c;
}

static void study_session_saved(void)
{
    conversations_session_begin();
    conversations_add_text("user", "study mode");
    conversations_add_text("assistant", "Sure. What topic?");
    conversations_add_text("user", "photosynthesis");
    conversations_add_text("assistant", "Question one: where does photosynthesis happen? A, the roots...");
    conversations_add_text("user", "");                    // nothing heard: not kept
    int id = save("Study: photosynthesis", "Covered light and dark reactions. Score 3 of 4. Weak: the Calvin cycle.");
    CHECK(id > 0);

    cJSON *c = first_listed();
    CHECK(num(c, "number") == 1 && num(c, "id") == id && strcmp(str(c, "title"), "Study: photosynthesis") == 0);
    cJSON_Delete(c);

    cJSON *e = conversations_load(id);
    CHECK(strstr(str(e, "summary"), "Weak: the Calvin cycle") != NULL);
    const char *t = str(e, "transcript");
    CHECK(strstr(t, "user: study mode\n") == t);
    CHECK(strstr(t, "assistant: Question one") != NULL);
    CHECK(strstr(t, "user: \n") == NULL);
    CHECK(strlen(str(e, "saved")) > 10);                   // a readable date, not a number
    cJSON_Delete(e);
}

static void continuing_a_session(void)
{
    // "Let's continue my photosynthesis study": load, keep going, save again. The same
    // entry is updated and moved to the top, with both parts of the transcript.
    conversations_session_begin();
    int other = save("Shopping list", "Milk, eggs.");
    cJSON *l = conversations_list();
    int study = 0;
    const cJSON *it;
    cJSON_ArrayForEach(it, cJSON_GetObjectItem(l, "conversations")) {
        if (!strcmp(str(it, "title"), "Study: photosynthesis")) study = num(it, "id");
    }
    cJSON_Delete(l);
    CHECK(study > 0 && study != other);

    conversations_session_begin();
    cJSON_Delete(conversations_load(study));
    conversations_add_text("user", "the Calvin cycle uses ATP from the light reactions");
    conversations_add_text("assistant", "Right! Score now 4 of 5.");
    int again = save("Study: photosynthesis", "Score 4 of 5. Calvin cycle now solid.");
    CHECK(again == study);
    cJSON *c = first_listed();
    CHECK(num(c, "id") == study);
    cJSON_Delete(c);
    CHECK(conversations_count() == 2);
    cJSON *e = conversations_load(study);
    const char *t = str(e, "transcript");
    CHECK(strstr(t, "user: study mode") != NULL && strstr(t, "Score now 4 of 5") != NULL);
    CHECK(strstr(t, "study mode") < strstr(t, "Calvin cycle uses ATP"));
    CHECK(strcmp(str(e, "summary"), "Score 4 of 5. Calvin cycle now solid.") == 0);
    cJSON_Delete(e);

    conversations_session_begin();                          // a new session saves separately
    conversations_add_text("user", "study mode, French verbs");
    int fresh = save("Study: French verbs", "Started.");
    CHECK(fresh != study && fresh != other && conversations_count() == 3);
}

static void bad_requests(void)
{
    cJSON *r = conversations_save("", "x");
    CHECK(cJSON_GetObjectItem(r, "error") != NULL);
    cJSON_Delete(r);
    r = conversations_save(NULL, "x");
    CHECK(cJSON_GetObjectItem(r, "error") != NULL);
    cJSON_Delete(r);
    r = conversations_save("Title", NULL);
    CHECK(cJSON_GetObjectItem(r, "error") != NULL);
    cJSON_Delete(r);
    r = conversations_load(424242);
    CHECK(cJSON_GetObjectItem(r, "error") != NULL);
    cJSON_Delete(r);
    r = conversations_delete(424242);
    CHECK(cJSON_GetObjectItem(r, "error") != NULL);
    cJSON_Delete(r);
}

static void deleting(void)
{
    conversations_session_begin();
    int id = save("Delete me", "x");
    int n = conversations_count();
    cJSON *r = conversations_delete(id);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(r, "deleted")));
    cJSON_Delete(r);
    CHECK(conversations_count() == n - 1);
    char path[64];
    snprintf(path, sizeof(path), "build/fs/convos/%d.json", id);
    CHECK(!exists(path));
}

static void long_sessions_keep_the_end(void)
{
    conversations_session_begin();
    char line[200];
    for (int i = 0; i < 200; i++) {
        snprintf(line, sizeof(line), "question %03d: what is %d times %d? Please answer out loud.", i, i, i + 1);
        conversations_add_text(i % 2 ? "assistant" : "user", line);
    }
    int id = save("Study: times tables", "Long one.");
    cJSON *e = conversations_load(id);
    const char *t = str(e, "transcript");
    CHECK(strlen(t) <= 6 * 1024);
    CHECK(strstr(t, "question 199") != NULL);              // the latest is kept
    CHECK(strstr(t, "question 000") == NULL);              // the oldest made room
    CHECK(strncmp(t, "user: ", 6) == 0 || strncmp(t, "assistant: ", 11) == 0);   // starts on a whole line
    cJSON_Delete(e);
}

static void oldest_are_dropped(void)
{
    // Only CONVERSATIONS_MAX are kept; saving more deletes the oldest (and its file).
    cJSON *l = conversations_list();
    const cJSON *arr = cJSON_GetObjectItem(l, "conversations");
    int oldest = num(cJSON_GetArrayItem(arr, cJSON_GetArraySize(arr) - 1), "id");
    cJSON_Delete(l);
    for (int i = 0; i < CONVERSATIONS_MAX; i++) {
        conversations_session_begin();
        char title[32];
        snprintf(title, sizeof(title), "Note %d", i);
        save(title, "x");
    }
    CHECK(conversations_count() == CONVERSATIONS_MAX);
    cJSON *r = conversations_load(oldest);
    CHECK(cJSON_GetObjectItem(r, "error") != NULL);
    cJSON_Delete(r);
    char path[64];
    snprintf(path, sizeof(path), "build/fs/convos/%d.json", oldest);
    CHECK(!exists(path));
    cJSON *c = first_listed();
    CHECK(strcmp(str(c, "title"), "Note 19") == 0);         // newest first
    cJSON_Delete(c);
}

int main(void)
{
    host_fresh_storage();
    CHECK(conversations_init() == ESP_OK);
    CHECK(conversations_count() == 0);
    RUN(study_session_saved);
    RUN(continuing_a_session);
    RUN(bad_requests);
    RUN(deleting);
    RUN(long_sessions_keep_the_end);
    RUN(oldest_are_dropped);
    TEST_MAIN_END("conversations");
}
