#include "config_parse.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

void app_config_defaults(app_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    strcpy(cfg->hostname, "polydye");
}

static bool is_blank(char c)
{
    return c == ' ' || c == '\t' || c == '\r';
}

static bool key_is(const char *key, size_t klen, const char *name)
{
    return strlen(name) == klen && memcmp(key, name, klen) == 0;
}

static bool copy_value(char *dst, size_t dst_size, const char *val, size_t vlen)
{
    if (vlen >= dst_size) {
        return false;
    }
    memcpy(dst, val, vlen);
    dst[vlen] = '\0';
    return true;
}

static bool valid_hostname(const char *val, size_t vlen)
{
    if (vlen == 0 || vlen > APP_CFG_HOSTNAME_MAX || val[0] == '-' || val[vlen - 1] == '-') {
        return false;
    }
    for (size_t i = 0; i < vlen; i++) {
        char c = val[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

static bool apply(app_config_t *cfg, const char *key, size_t klen, const char *val, size_t vlen)
{
    if (key_is(key, klen, "wifi_ssid")) {
        return vlen > 0 && copy_value(cfg->wifi_ssid, sizeof(cfg->wifi_ssid), val, vlen);
    }
    if (key_is(key, klen, "wifi_password")) {
        return copy_value(cfg->wifi_password, sizeof(cfg->wifi_password), val, vlen);
    }
    if (key_is(key, klen, "hostname")) {
        return valid_hostname(val, vlen) && copy_value(cfg->hostname, sizeof(cfg->hostname), val, vlen);
    }
    return false;
}

int app_config_parse(app_config_t *cfg, const char *text, size_t len)
{
    int first_bad = 0;
    int lineno = 0;
    size_t pos = 0;

    if (len >= 3 && memcmp(text, "\xEF\xBB\xBF", 3) == 0) {
        pos = 3;  // UTF-8 BOM written by some Windows editors
    }

    while (pos < len) {
        size_t start = pos;
        while (pos < len && text[pos] != '\n') {
            pos++;
        }
        size_t end = pos;
        if (pos < len) {
            pos++;
        }
        lineno++;

        while (start < end && is_blank(text[start])) {
            start++;
        }
        while (end > start && is_blank(text[end - 1])) {
            end--;
        }
        if (start == end || text[start] == '#' || text[start] == ';') {
            continue;
        }

        const char *eq = memchr(text + start, '=', end - start);
        bool ok = false;
        if (eq) {
            size_t ks = start;
            size_t ke = (size_t)(eq - text);
            size_t vs = ke + 1;
            size_t ve = end;
            while (ke > ks && is_blank(text[ke - 1])) {
                ke--;
            }
            while (vs < ve && is_blank(text[vs])) {
                vs++;
            }
            if (ve - vs >= 2 && text[vs] == '"' && text[ve - 1] == '"') {
                vs++;
                ve--;
            }
            ok = apply(cfg, text + ks, ke - ks, text + vs, ve - vs);
        }
        if (!ok && !first_bad) {
            first_bad = lineno;
        }
    }
    return first_bad;
}

app_config_read_result_t app_config_read(app_config_t *cfg, FILE *f, int *bad_line)
{
    // One spare byte tells "exactly at the limit" apart from "over it".
    char *buf = malloc(APP_CFG_FILE_MAX + 1);
    if (!buf) {
        return APP_CFG_READ_NO_MEM;
    }
    size_t len = fread(buf, 1, APP_CFG_FILE_MAX + 1, f);
    app_config_read_result_t result = APP_CFG_READ_OK;
    if (ferror(f)) {
        result = APP_CFG_READ_ERROR;
    } else if (len > APP_CFG_FILE_MAX) {
        result = APP_CFG_READ_TOO_LARGE;
    } else {
        app_config_t parsed = *cfg;
        int bad = app_config_parse(&parsed, buf, len);
        if (bad_line) {
            *bad_line = bad;
        }
        *cfg = parsed;
    }
    free(buf);
    return result;
}
