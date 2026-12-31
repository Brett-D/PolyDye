#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config_parse.h"
#include "test_util.h"

static int parse(app_config_t *cfg, const char *text)
{
    app_config_defaults(cfg);
    return app_config_parse(cfg, text, strlen(text));
}

static void test_basic_keys(void)
{
    app_config_t cfg;
    int bad = parse(&cfg,
                    "\xEF\xBB\xBF# comment\r\n"
                    "\n"
                    "  wifi_ssid = My Network  \r\n"
                    "; another comment\n"
                    "wifi_password=\" spaced pass \"\n"
                    "hostname=polydye-2");
    CHECK_INT(bad, 0);
    CHECK_STR(cfg.wifi_ssid, "My Network");
    CHECK_STR(cfg.wifi_password, " spaced pass ");
    CHECK_STR(cfg.hostname, "polydye-2");
}

static void test_defaults(void)
{
    app_config_t cfg;
    CHECK_INT(parse(&cfg, ""), 0);
    CHECK_STR(cfg.wifi_ssid, "");
    CHECK_STR(cfg.hostname, "polydye");
}

static void test_bad_lines_reported_and_skipped(void)
{
    app_config_t cfg;
    int bad = parse(&cfg,
                    "wifi_ssid=net\n"
                    "no equals sign\n"
                    "colour=blue\n"
                    "hostname=bad_name\n"
                    "wifi_password=pw\n");
    CHECK_INT(bad, 2);
    CHECK_STR(cfg.wifi_ssid, "net");
    CHECK_STR(cfg.wifi_password, "pw");
    CHECK_STR(cfg.hostname, "polydye");

    CHECK_INT(parse(&cfg, "colour=blue\n"), 1);
    CHECK_INT(parse(&cfg, "hostname=-x\n"), 1);
    CHECK_INT(parse(&cfg, "wifi_ssid=\n"), 1);
}

static void test_length_limits(void)
{
    app_config_t cfg;
    char line[128];

    snprintf(line, sizeof(line), "wifi_ssid=%s", "0123456789012345678901234567890X");  // 32 chars
    CHECK_INT(parse(&cfg, line), 0);
    CHECK_INT((int)strlen(cfg.wifi_ssid), 32);

    snprintf(line, sizeof(line), "wifi_ssid=%s", "0123456789012345678901234567890XY");  // 33 chars
    CHECK_INT(parse(&cfg, line), 1);
    CHECK_STR(cfg.wifi_ssid, "");

    memset(line, 'p', sizeof(line));
    memcpy(line, "wifi_password=", 14);
    line[14 + 64] = '\0';
    CHECK_INT(parse(&cfg, line), 0);
    line[14 + 64] = 'p';
    line[14 + 65] = '\0';
    CHECK_INT(parse(&cfg, line), 1);
}

static FILE *stream_with(const char *data, size_t len)
{
    FILE *f = tmpfile();
    CHECK(f != NULL);
    fwrite(data, 1, len, f);
    rewind(f);
    return f;
}

static void preset(app_config_t *cfg)
{
    app_config_defaults(cfg);
    strcpy(cfg->wifi_ssid, "old-net");
    strcpy(cfg->wifi_password, "old-pass");
}

static void test_read_file(void)
{
    app_config_t cfg;
    preset(&cfg);
    const char *text = "wifi_ssid=new-net\nwifi_password=new-pass\nbogus line\n";
    FILE *f = stream_with(text, strlen(text));
    int bad = -1;
    CHECK_INT(app_config_read(&cfg, f, &bad), APP_CFG_READ_OK);
    fclose(f);
    CHECK_INT(bad, 3);
    CHECK_STR(cfg.wifi_ssid, "new-net");
    CHECK_STR(cfg.wifi_password, "new-pass");
}

// Builds a file of exactly `size` bytes: comment padding, then a wifi_password line ending at the last byte.
static char *file_of_size(size_t size)
{
    static const char tail[] = "\nwifi_password=0123456789";
    char *buf = malloc(size);
    CHECK(buf != NULL);
    memset(buf, 'x', size);
    buf[0] = '#';
    memcpy(buf + size - (sizeof(tail) - 1), tail, sizeof(tail) - 1);
    return buf;
}

static void test_read_size_limit(void)
{
    app_config_t cfg;
    char *buf = file_of_size(APP_CFG_FILE_MAX);
    preset(&cfg);
    FILE *f = stream_with(buf, APP_CFG_FILE_MAX);
    CHECK_INT(app_config_read(&cfg, f, NULL), APP_CFG_READ_OK);
    fclose(f);
    CHECK_STR(cfg.wifi_password, "0123456789");
    free(buf);

    // One byte over: the password line would straddle the limit. Nothing may be applied.
    buf = file_of_size(APP_CFG_FILE_MAX + 1);
    preset(&cfg);
    f = stream_with(buf, APP_CFG_FILE_MAX + 1);
    CHECK_INT(app_config_read(&cfg, f, NULL), APP_CFG_READ_TOO_LARGE);
    fclose(f);
    CHECK_STR(cfg.wifi_ssid, "old-net");
    CHECK_STR(cfg.wifi_password, "old-pass");
    free(buf);
}

static void test_read_error_leaves_config_unchanged(void)
{
    app_config_t cfg;
    preset(&cfg);
    // Reading from a write-only stream sets its error indicator.
    const char *path = "config_read_error.tmp";
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    CHECK_INT(app_config_read(&cfg, f, NULL), APP_CFG_READ_ERROR);
    fclose(f);
    remove(path);
    CHECK_STR(cfg.wifi_ssid, "old-net");
    CHECK_STR(cfg.wifi_password, "old-pass");
}

int main(void)
{
    test_basic_keys();
    test_defaults();
    test_bad_lines_reported_and_skipped();
    test_length_limits();
    test_read_file();
    test_read_size_limit();
    test_read_error_leaves_config_unchanged();
    return test_report();
}
