// SPDX-License-Identifier: MIT
//
// Conversation transcripts on the microSD card, as plain text: one file per day in
// /sdcard/jarvis/conversations/YYYY-MM-DD.txt. Only speech Jarvis answered is kept
// (what he ignored as not meant for him, e.g. the TV, isn't). Nothing is written
// without a card, or when the setting is off.
#pragma once
#include <stdbool.h>
#include "esp_err.h"

esp_err_t transcripts_init(void);
/** A conversation starts / ends (an unanswered last utterance is dropped). */
void transcripts_begin(void);
void transcripts_end(void);
/** What the user said in this turn, then what Jarvis answered. */
void transcripts_user(const char *text);
void transcripts_assistant(const char *text);
/** Plain-language status for diagnostics. */
const char *transcripts_status(void);
