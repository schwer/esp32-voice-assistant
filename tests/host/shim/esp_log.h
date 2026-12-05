// SPDX-License-Identifier: MIT
// Host stand-in (tests/host/shim): log lines are dropped.
#pragma once
#define ESP_LOG_QUIET(tag, ...) ((void)(tag))
#define ESP_LOGE ESP_LOG_QUIET
#define ESP_LOGW ESP_LOG_QUIET
#define ESP_LOGI ESP_LOG_QUIET
#define ESP_LOGD ESP_LOG_QUIET
#define ESP_LOGV ESP_LOG_QUIET
