#include "console_cmds.h"

#include <dirent.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "board.h"
#include "boot_info.h"
#include "cart_cmds.h"
#include "cart_level.h"
#include "link_cmds.h"
#include "config_file.h"
#include "klipper_link.h"
#include "driver/gpio.h"
#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_console.h"
#include "esp_heap_caps.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lwip/inet.h"
#include "lwip/netdb.h"
#include "ping/ping_sock.h"
#include "printcart_player.h"
#include "sdcard.h"
#include "usbdev.h"
#include "wifi.h"

static app_config_t *s_cfg;

static int cmd_info(int argc, char **argv)
{
    const esp_app_desc_t *app = esp_app_get_description();
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);

    printf("PolyDye firmware %s, built %s %s, ESP-IDF %s\n", app->version, app->date, app->time, app->idf_ver);
    printf("ESP32-S3 rev v%d.%d, %d cores, MAC " MACSTR "\n", chip.revision / 100, chip.revision % 100, chip.cores,
           MAC2STR(mac));
    printf("free heap: %u KB internal, %u KB PSRAM\n", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    boot_info_t boot;
    boot_info_get(&boot);
    printf("uptime %lu s, last reset: %s, boot %lu since power-on", (unsigned long)boot.uptime_s,
           boot_info_reason_name((esp_reset_reason_t)boot.reason), (unsigned long)boot.boots);
    if (boot.prev_uptime_s) {
        printf(" (the one before ran %lu s)", (unsigned long)boot.prev_uptime_s);
    }
    printf("; USB detached %lu times\n", (unsigned long)usbdev_detach_count());
    printf("boost %s\n", board_boost_get() ? "ON" : "off");
    return 0;
}

static int cmd_gpio(int argc, char **argv)
{
    static const struct {
        const char *name;
        int gpio;
    } pins[] = {
        {"D1", BOARD_CART_D1},       {"D2", BOARD_CART_D2},     {"D3", BOARD_CART_D3},
        {"CSYNC", BOARD_CART_CSYNC}, {"S1", BOARD_CART_S1},     {"S2", BOARD_CART_S2},
        {"S3", BOARD_CART_S3},       {"S4", BOARD_CART_S4},     {"S5", BOARD_CART_S5},
        {"DCLK", BOARD_CART_DCLK},   {"F3", BOARD_CART_F3},     {"F5", BOARD_CART_F5},
        {"BOOST_EN", BOARD_BOOST_EN}, {"SD_CD", BOARD_SD_CD},   {"LED_A", BOARD_LED_A},
        {"LED_B", BOARD_LED_B},
    };
    for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
        printf("%-9s IO%-2d %d\n", pins[i].name, pins[i].gpio, gpio_get_level(pins[i].gpio));
    }
    printf("(LED pins are not driven until first used with `led`)\n");
    return 0;
}

static int cmd_boost(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "on") == 0) {
        board_boost_set(true);
        printf("Boost ON. J6 pin 1 should read about 12.6 V and pin 2 about 7.6 V (5 V when off).\n");
    } else if (argc == 2 && strcmp(argv[1], "off") == 0) {
        printcart_player_stop();  // never leave a run going with its supply removed
        cart_level_off();         // a held signal-check line goes back to LOW with the boost, as from Klipper
        board_boost_set(false);
    } else if (argc != 1) {
        printf("usage: boost [on|off]\n");
        return 1;
    }
    printf("boost %s\n", board_boost_get() ? "ON" : "off");
    return 0;
}

static int cmd_led(int argc, char **argv)
{
    if (argc != 3) {
        printf("usage: led <38|40> <on|off|blink>\n");
        return 1;
    }
    int gpio = atoi(argv[1]);
    board_led_mode_t mode;
    if (strcmp(argv[2], "on") == 0) {
        mode = BOARD_LED_ON;
    } else if (strcmp(argv[2], "off") == 0) {
        mode = BOARD_LED_OFF;
    } else if (strcmp(argv[2], "blink") == 0) {
        mode = BOARD_LED_BLINK;
    } else {
        printf("usage: led <38|40> <on|off|blink>\n");
        return 1;
    }
    esp_err_t err = board_led_set(gpio, mode);
    if (err != ESP_OK) {
        printf("led: %s (IO%d = D6, IO%d = D8)\n", esp_err_to_name(err), BOARD_LED_A, BOARD_LED_B);
        return 1;
    }
    return 0;
}

static int cmd_sd(int argc, char **argv)
{
    esp_err_t err = ESP_OK;
    if (argc == 2 && strcmp(argv[1], "mount") == 0) {
        err = sdcard_mount();
    } else if (argc == 2 && strcmp(argv[1], "unmount") == 0) {
        err = sdcard_unmount();
    } else if (argc != 1) {
        printf("usage: sd [mount|unmount]\n");
        return 1;
    }
    if (err != ESP_OK) {
        printf("sd: %s\n", esp_err_to_name(err));
    }
    sdcard_print_status();
    return err == ESP_OK ? 0 : 1;
}

static int cmd_ls(int argc, char **argv)
{
    char path[128];
    if (argc < 2) {
        snprintf(path, sizeof(path), "%s", SDCARD_MOUNT_POINT);
    } else if (argv[1][0] == '/') {
        snprintf(path, sizeof(path), "%s", argv[1]);
    } else {
        snprintf(path, sizeof(path), "%s/%s", SDCARD_MOUNT_POINT, argv[1]);
    }
    DIR *dir = opendir(path);
    if (!dir) {
        printf("ls: cannot open %s%s\n", path, sdcard_is_mounted() ? "" : " (SD card not mounted)");
        return 1;
    }
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        char full[128 + 256 + 2];
        struct stat st;
        snprintf(full, sizeof(full), "%s/%s", path, ent->d_name);
        if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) {
            printf("%10s  %s/\n", "<dir>", ent->d_name);
        } else {
            printf("%10ld  %s\n", stat(full, &st) == 0 ? (long)st.st_size : -1L, ent->d_name);
        }
    }
    closedir(dir);
    return 0;
}

static int cmd_wifi(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "connect") == 0) {
        app_config_t fresh;
        app_config_defaults(&fresh);
        if (config_file_load(&fresh) != ESP_OK) {
            printf("wifi: could not read config.txt from the SD card; settings not changed\n");
            return 1;
        }
        *s_cfg = fresh;
        esp_err_t err = wifi_start(s_cfg);
        if (err != ESP_OK) {
            printf("wifi: %s\n", esp_err_to_name(err));
            return 1;
        }
    } else if (argc == 2 && strcmp(argv[1], "scan") == 0) {
        esp_err_t err = wifi_scan();
        if (err != ESP_OK) {
            printf("wifi scan: %s\n", esp_err_to_name(err));
            return 1;
        }
        return 0;
    } else if (argc != 1) {
        printf("usage: wifi [connect|scan]   (connect re-reads config.txt)\n");
        return 1;
    }
    wifi_print_status();
    return 0;
}

static void ping_on_success(esp_ping_handle_t hdl, void *args)
{
    uint16_t seqno;
    uint8_t ttl;
    uint32_t elapsed_ms, size;
    ip_addr_t addr;
    esp_ping_get_profile(hdl, ESP_PING_PROF_SEQNO, &seqno, sizeof(seqno));
    esp_ping_get_profile(hdl, ESP_PING_PROF_TTL, &ttl, sizeof(ttl));
    esp_ping_get_profile(hdl, ESP_PING_PROF_IPADDR, &addr, sizeof(addr));
    esp_ping_get_profile(hdl, ESP_PING_PROF_SIZE, &size, sizeof(size));
    esp_ping_get_profile(hdl, ESP_PING_PROF_TIMEGAP, &elapsed_ms, sizeof(elapsed_ms));
    printf("%" PRIu32 " bytes from %s: seq=%u ttl=%u time=%" PRIu32 " ms\n", size, ipaddr_ntoa(&addr), seqno, ttl,
           elapsed_ms);
}

static void ping_on_timeout(esp_ping_handle_t hdl, void *args)
{
    uint16_t seqno;
    ip_addr_t addr;
    esp_ping_get_profile(hdl, ESP_PING_PROF_SEQNO, &seqno, sizeof(seqno));
    esp_ping_get_profile(hdl, ESP_PING_PROF_IPADDR, &addr, sizeof(addr));
    printf("%s: seq=%u timed out\n", ipaddr_ntoa(&addr), seqno);
}

static void ping_on_end(esp_ping_handle_t hdl, void *args)
{
    uint32_t sent, received;
    esp_ping_get_profile(hdl, ESP_PING_PROF_REQUEST, &sent, sizeof(sent));
    esp_ping_get_profile(hdl, ESP_PING_PROF_REPLY, &received, sizeof(received));
    printf("%" PRIu32 " sent, %" PRIu32 " received\n", sent, received);
    xSemaphoreGive((SemaphoreHandle_t)args);
}

static int cmd_ping(int argc, char **argv)
{
    if (argc != 2) {
        printf("usage: ping <ip or hostname>\n");
        return 1;
    }
    const struct addrinfo hint = {.ai_family = AF_INET};
    struct addrinfo *res = NULL;
    if (getaddrinfo(argv[1], NULL, &hint, &res) != 0 || !res) {
        printf("ping: cannot resolve %s\n", argv[1]);
        return 1;
    }
    ip_addr_t target = {0};
    struct in_addr addr4 = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
    inet_addr_to_ip4addr(ip_2_ip4(&target), &addr4);
    freeaddrinfo(res);

    SemaphoreHandle_t done = xSemaphoreCreateBinary();
    if (!done) {
        return 1;
    }
    esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();
    cfg.target_addr = target;
    cfg.count = 4;
    const esp_ping_callbacks_t cbs = {
        .cb_args = done,
        .on_ping_success = ping_on_success,
        .on_ping_timeout = ping_on_timeout,
        .on_ping_end = ping_on_end,
    };
    esp_ping_handle_t ping;
    esp_err_t err = esp_ping_new_session(&cfg, &cbs, &ping);
    if (err == ESP_OK) {
        esp_ping_start(ping);
        xSemaphoreTake(done, portMAX_DELAY);
        esp_ping_delete_session(ping);
    } else {
        printf("ping: %s\n", esp_err_to_name(err));
    }
    vSemaphoreDelete(done);
    return err == ESP_OK ? 0 : 1;
}

static int cmd_reboot(int argc, char **argv)
{
    // Leave USB in an orderly way first (a Raspberry Pi 3 has frozen when the board vanished from it), with the
    // cartridge output off meanwhile.
    klipper_link_halt_for_restart();
    usbdev_detach_and_restart(pdMS_TO_TICKS(500));
    return 0;
}

void console_start(app_config_t *cfg)
{
    s_cfg = cfg;

    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t repl_cfg = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    repl_cfg.prompt = "polydye> ";
    repl_cfg.max_cmdline_length = 256;

    const esp_console_cmd_t cmds[] = {
        {.command = "info", .help = "Firmware, chip, memory and reset information", .func = cmd_info},
        {.command = "gpio", .help = "Show the level of every board pin we drive or read", .func = cmd_gpio},
        {.command = "boost", .help = "Show or switch the daughter-board boost rails (IO1)", .hint = "[on|off]",
         .func = cmd_boost},
        {.command = "led", .help = "Drive LED D6 (IO38) or D8 (IO40)", .hint = "<38|40> <on|off|blink>", .func = cmd_led},
        {.command = "sd", .help = "SD card status, or mount/unmount it", .hint = "[mount|unmount]", .func = cmd_sd},
        {.command = "ls", .help = "List a directory on the SD card", .hint = "[path]", .func = cmd_ls},
        {.command = "wifi", .help = "Wi-Fi status; `connect` re-reads config.txt, `scan` lists nearby networks",
         .hint = "[connect|scan]", .func = cmd_wifi},
        {.command = "ping", .help = "Ping a host from the board (4 packets)", .hint = "<ip or hostname>",
         .func = cmd_ping},
        {.command = "reboot", .help = "Restart the board", .func = cmd_reboot},
    };
    ESP_ERROR_CHECK(esp_console_register_help_command());
    for (size_t i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
        ESP_ERROR_CHECK(esp_console_cmd_register(&cmds[i]));
    }
    cart_cmds_register();
    link_cmds_register();

    esp_console_dev_uart_config_t uart_cfg = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_uart(&uart_cfg, &repl_cfg, &repl));
    ESP_ERROR_CHECK(esp_console_start_repl(repl));
}
