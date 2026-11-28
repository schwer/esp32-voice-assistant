// SPDX-License-Identifier: MIT
// Diagnostics: recent log capture, module status, and a JSON health snapshot.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "cJSON.h"

/** Start capturing log output into a RAM ring buffer (logs still go to serial). */
esp_err_t diag_init(void);

/** Record a module's status, e.g. diag_set_status("audio", "not implemented"). */
void diag_set_status(const char *module, const char *status);

/** Record this start (and why the board restarted) in the restart history kept in NVS. */
void diag_record_boot(void);
/** Call once the clock is set: fills in this start's time. */
void diag_boot_time_known(void);
/** Before a deliberate restart: say why, so the history can show it ("update installed"). */
void diag_note_restart(const char *why);

/** Health snapshot (caller frees). Never contains secrets. */
cJSON *diag_snapshot(void);

/** Copy recent log text into buf (NUL-terminated). Returns bytes copied. */
size_t diag_logs(char *buf, size_t len);

/**
 * Check Gemini end to end: the key and model (REST), then a real Live voice session
 * like a conversation's, with a short prompt, waiting for spoken audio back (not
 * played). {"ok":bool,"http_status":N,"step":"key|live","message":"..."}. Blocks ~2-20 s.
 */
cJSON *diag_test_gemini(void);
/** Set by the app: true while Gemini is in use (conversation, recording, intercom). */
void diag_set_busy_check(bool (*busy)(void));
