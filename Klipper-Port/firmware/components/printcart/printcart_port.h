// Lets the pure-C printcart files build both in ESP-IDF and on a PC (host unit tests).
#pragma once

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define IRAM_ATTR
#endif
