/* Host-test stand-in for ESP-IDF esp_heap_caps.h. */
#pragma once

#include <stdlib.h>

#define MALLOC_CAP_SPIRAM 0
#define heap_caps_malloc(size, caps) malloc(size)
