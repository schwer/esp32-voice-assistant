// SPDX-License-Identifier: MIT
// Host stand-in (tests/host/shim) for components/storage: files go under build/fs.
#pragma once
#include <stdbool.h>
#include "esp_err.h"
#define STORAGE_ROOT    "build/fs"
#define STORAGE_SD_ROOT "build/sd"
#define STORAGE_SD_DIR  STORAGE_SD_ROOT "/jarvis"
