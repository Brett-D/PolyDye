#pragma once

#include "config_parse.h"
#include "esp_err.h"

// Reads SDCARD_MOUNT_POINT/config.txt into cfg (on top of its current values).
// On a missing file, read error or a file over 4 KB, returns an error and leaves cfg unchanged.
esp_err_t config_file_load(app_config_t *cfg);
