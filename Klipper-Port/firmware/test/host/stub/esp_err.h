// Just enough of ESP-IDF's esp_err.h for host builds that include firmware headers.
#pragma once

typedef int esp_err_t;

#define ESP_OK 0
#define ESP_FAIL -1
