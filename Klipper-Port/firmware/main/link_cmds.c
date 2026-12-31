// Console commands for the Klipper link: `klipper` (status) and `passes` (pass store).
//
// This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).
#include "link_cmds.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cart_cmds.h"
#include "esp_console.h"
#include "klipper_link.h"
#include "passstore.h"
#include "printcart_genwaveform.h"
#include "printcart_player.h"

static int cmd_klipper(int argc, char **argv)
{
    klipper_link_print_status();
    return 0;
}

static void print_passes(void)
{
    static passstore_pass_t list[16];
    int n = passstore_list(list, 16);
    uint16_t count;
    uint32_t free_bytes;
    passstore_stats(&count, &free_bytes);
    printf("%u passes stored, %lu kB PSRAM free\n", count, (unsigned long)(free_bytes / 1024));
    for (int i = 0; i < n && i < 16; i++) {
        printf("  layer %u pass %u: %u columns, %s%s\n", list[i].layer, list[i].pass, list[i].columns,
               list[i].cart == PASSSTORE_CART_BLACK ? "black" : "color",
               (list[i].flags & PASSSTORE_FLAG_ONCE) ? ", delete after printing" : "");
    }
    if (n > 16) {
        printf("  ... and %d more\n", n - 16);
    }
}

static int cmd_passes(int argc, char **argv)
{
    const char *sub = argc > 1 ? argv[1] : "list";
    if (strcmp(sub, "list") == 0) {
        print_passes();
        return 0;
    }
    if (strcmp(sub, "clear") == 0) {
        printf("deleted %d passes\n", passstore_clear());
        return 0;
    }
    if (strcmp(sub, "delete") == 0 && argc == 4) {
        esp_err_t err = passstore_delete((uint16_t)atoi(argv[2]), (uint16_t)atoi(argv[3]));
        printf("%s\n", err == ESP_OK ? "deleted" : esp_err_to_name(err));
        return err == ESP_OK ? 0 : 1;
    }
    if (strcmp(sub, "make") == 0 && argc >= 6) {
        uint16_t layer = (uint16_t)atoi(argv[2]), pass = (uint16_t)atoi(argv[3]);
        long columns = strtol(argv[5], NULL, 10);
        if (columns < 1 || columns > 65535) {
            printf("columns must be 1..65535\n");
            return 1;
        }
        uint8_t *data = passstore_alloc_buffer((size_t)columns * PRINTCART_NOZDATA_SZ);
        if (!data) {
            printf("out of PSRAM\n");
            return 1;
        }
        if (!cart_pattern_render(argv[4], (uint32_t)columns, data)) {
            passstore_free_buffer(data);
            return 1;
        }
        printcart_player_config_t cfg;
        printcart_player_get_config(&cfg);
        uint8_t cart = (cfg.tpl == PRINTCART_TPL_BLACK_A || cfg.tpl == PRINTCART_TPL_BLACK_B) ? PASSSTORE_CART_BLACK
                                                                                               : PASSSTORE_CART_COLOR;
        esp_err_t err = passstore_put(layer, pass, cart, 0, (uint16_t)columns, data);
        if (err != ESP_OK) {
            passstore_free_buffer(data);
            printf("%s\n", esp_err_to_name(err));
            return 1;
        }
        printf("stored layer %u pass %u: %ld columns of '%s'\n", layer, pass, columns, argv[4]);
        return 0;
    }
    printf("usage: passes [list]\n"
           "       passes clear\n"
           "       passes delete <layer> <pass>\n"
           "       passes make <layer> <pass> <all|none|walk|checker|nozzle:<n>> <columns>\n");
    return 1;
}

void link_cmds_register(void)
{
    const esp_console_cmd_t cmds[] = {
        {.command = "klipper", .help = "Klipper link status (USB, connection, passes)", .func = cmd_klipper},
        {.command = "passes", .help = "Pass store: list, clear, delete, make (test passes for Klipper)",
         .func = cmd_passes},
    };
    for (size_t i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
        ESP_ERROR_CHECK(esp_console_cmd_register(&cmds[i]));
    }
}
