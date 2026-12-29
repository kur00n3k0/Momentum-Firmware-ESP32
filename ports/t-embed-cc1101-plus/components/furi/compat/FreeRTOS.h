#pragma once

/* Furi uses the upstream FreeRTOS include style, ESP-IDF prefixes it. */
#include <freertos/FreeRTOS.h>

/* Furi tests this one in the preprocessor, so it has to be a bare number. */
#define configTICK_RATE_HZ_RAW CONFIG_FREERTOS_HZ
