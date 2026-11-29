// SPDX-License-Identifier: MIT
//
// Subscribed calendars: up to 3 iCalendar links (Google Calendar's secret iCal address,
// Outlook, iCloud...), downloaded every 30 minutes and merged into the schedule, read-only.
#pragma once
#include <stdbool.h>
#include "esp_err.h"

/** Start syncing (needs Wi-Fi and the clock; it waits for both). online() says if Wi-Fi is up. */
esp_err_t calendar_sync_start(bool (*online)(void));
/** Sync now (e.g. the links changed). */
void calendar_sync_now(void);
