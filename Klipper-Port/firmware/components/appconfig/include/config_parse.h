// Parser for the SD card's config.txt. Plain C (stdio only, no ESP-IDF), so it can be unit-tested on a PC.
#pragma once

#include <stddef.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define APP_CFG_SSID_MAX     32
#define APP_CFG_PASSWORD_MAX 64
#define APP_CFG_HOSTNAME_MAX 32
#define APP_CFG_FILE_MAX     4096

typedef struct {
    char wifi_ssid[APP_CFG_SSID_MAX + 1];
    char wifi_password[APP_CFG_PASSWORD_MAX + 1];
    char hostname[APP_CFG_HOSTNAME_MAX + 1];
} app_config_t;

typedef enum {
    APP_CFG_READ_OK = 0,
    APP_CFG_READ_ERROR,      // the stream reported an I/O error
    APP_CFG_READ_TOO_LARGE,  // more than APP_CFG_FILE_MAX bytes
    APP_CFG_READ_NO_MEM,
} app_config_read_result_t;

void app_config_defaults(app_config_t *cfg);

// Parses `key = value` lines into cfg. Blank lines and lines starting with '#' or ';' are ignored.
// A value wrapped in double quotes keeps its leading/trailing spaces.
// Bad lines (no '=', unknown key, value too long, invalid hostname) are skipped and parsing continues.
// Returns 0 if every line was understood, otherwise the 1-based number of the first bad line.
int app_config_parse(app_config_t *cfg, const char *text, size_t len);

// Reads the whole stream and parses it on top of cfg. cfg is only changed when APP_CFG_READ_OK is returned,
// so a failed or truncated read can never apply a partial value. *bad_line (may be NULL) receives
// app_config_parse()'s result.
app_config_read_result_t app_config_read(app_config_t *cfg, FILE *f, int *bad_line);

#ifdef __cplusplus
}
#endif
