// SPDX-License-Identifier: MIT
// Host stand-in (tests/host/shim): PSRAM is ordinary memory.
#pragma once
#include <stdlib.h>
#define MALLOC_CAP_SPIRAM   (1 << 10)
#define MALLOC_CAP_INTERNAL (1 << 11)
#define MALLOC_CAP_8BIT     (1 << 2)
#define heap_caps_malloc(n, caps) ((void)(caps), malloc(n))
#define heap_caps_calloc(n, size, caps) ((void)(caps), calloc((n), (size)))
#define heap_caps_realloc(p, n, caps) ((void)(caps), realloc((p), (n)))
