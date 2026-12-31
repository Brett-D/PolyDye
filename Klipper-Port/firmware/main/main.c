#include "board.h"
#include "boot_info.h"
#include "cart_level.h"
#include "config_file.h"
#include "console_cmds.h"
#include "esp_app_desc.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "fw_update.h"
#include "klipper_link.h"
#include "nvs_flash.h"
#include "printcart_player.h"
#include "sdcard.h"
#include "wifi.h"

static const char *TAG = "main";

static app_config_t s_cfg;

void app_main(void)
{
    // Must stay first: cartridge lines LOW and boost off before anything else runs.
    board_init_safe();

    ESP_LOGI(TAG, "PolyDye firmware %s", esp_app_get_description()->version);
    boot_info_init();

    // A freshly updated image must be confirmed by the host in time, or the board rolls back (fw_update.h).
    fw_update_init();

    // The cartridge driver starts in `sim` output with the bus detached; nothing reaches the pins until a run.
    esp_err_t err = printcart_player_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "cartridge driver init failed: %s", esp_err_to_name(err));
    }
    cart_level_init();

    // USB device on J7: the Klipper link (port 0) and the pass upload port (port 1).
    err = klipper_link_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Klipper link start failed: %s", esp_err_to_name(err));
    }

    err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    app_config_defaults(&s_cfg);
    if (sdcard_mount() == ESP_OK) {
        config_file_load(&s_cfg);
    }
    if (s_cfg.wifi_ssid[0]) {
        wifi_start(&s_cfg);
    }

    console_start(&s_cfg);
}
