#pragma once

#include "config_parse.h"
#include "esp_err.h"

// Starts (or restarts with new settings) the station connection. Never blocks on the network:
// it retries in the background with exponential backoff, and boot carries on regardless.
esp_err_t wifi_start(const app_config_t *cfg);
void wifi_print_status(void);

// Lists nearby 2.4 GHz networks (blocking, a few seconds). Works with or without a config.txt.
esp_err_t wifi_scan(void);
