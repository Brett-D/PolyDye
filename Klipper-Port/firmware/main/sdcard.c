#include "sdcard.h"

#include <stdio.h>
#include "board.h"
#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"

static const char *TAG = "sdcard";

static sdmmc_card_t *s_card;
static int s_width;

static sdmmc_slot_config_t slot_config(int width)
{
    // Every pin is set explicitly: IDF's default S3 slot pins (IO12-14) are cartridge lines on this board.
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = width;
    slot.clk = BOARD_SD_CLK;
    slot.cmd = BOARD_SD_CMD;
    slot.d0 = BOARD_SD_D0;
    slot.d1 = width == 4 ? BOARD_SD_D1 : GPIO_NUM_NC;
    slot.d2 = width == 4 ? BOARD_SD_D2 : GPIO_NUM_NC;
    slot.d3 = width == 4 ? BOARD_SD_D3 : GPIO_NUM_NC;
    slot.d4 = GPIO_NUM_NC;
    slot.d5 = GPIO_NUM_NC;
    slot.d6 = GPIO_NUM_NC;
    slot.d7 = GPIO_NUM_NC;
    slot.cd = SDMMC_SLOT_NO_CD;
    slot.wp = SDMMC_SLOT_NO_WP;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    return slot;
}

esp_err_t sdcard_mount(void)
{
    if (s_card) {
        return ESP_OK;
    }
    ESP_LOGI(TAG, "card-detect IO%d level %d", BOARD_SD_CD, board_sd_cd_level());

    const esp_vfs_fat_sdmmc_mount_config_t mount_cfg = {
        .format_if_mount_failed = false,
        .max_files = 8,
        .allocation_unit_size = 16 * 1024,
    };
    const int widths[] = {4, 1};
    esp_err_t err = ESP_FAIL;
    for (size_t i = 0; i < sizeof(widths) / sizeof(widths[0]); i++) {
        sdmmc_host_t host = SDMMC_HOST_DEFAULT();
        sdmmc_slot_config_t slot = slot_config(widths[i]);
        err = esp_vfs_fat_sdmmc_mount(SDCARD_MOUNT_POINT, &host, &slot, &mount_cfg, &s_card);
        if (err == ESP_OK) {
            s_width = widths[i];
            ESP_LOGI(TAG, "mounted at %s (%d-bit)", SDCARD_MOUNT_POINT, s_width);
            return ESP_OK;
        }
        s_card = NULL;
        ESP_LOGW(TAG, "%d-bit mount failed: %s", widths[i], esp_err_to_name(err));
    }
    return err;
}

esp_err_t sdcard_unmount(void)
{
    if (!s_card) {
        return ESP_OK;
    }
    esp_err_t err = esp_vfs_fat_sdcard_unmount(SDCARD_MOUNT_POINT, s_card);
    if (err == ESP_OK) {
        s_card = NULL;
        s_width = 0;
    }
    return err;
}

bool sdcard_is_mounted(void)
{
    return s_card != NULL;
}

void sdcard_print_status(void)
{
    printf("card-detect IO%d: %d\n", BOARD_SD_CD, board_sd_cd_level());
    if (!s_card) {
        printf("not mounted\n");
        return;
    }
    printf("mounted at %s, %d-bit\n", SDCARD_MOUNT_POINT, s_width);
    sdmmc_card_print_info(stdout, s_card);
    uint64_t total = 0, free_bytes = 0;
    if (esp_vfs_fat_info(SDCARD_MOUNT_POINT, &total, &free_bytes) == ESP_OK) {
        printf("FAT: %llu MB total, %llu MB free\n", total / (1024 * 1024), free_bytes / (1024 * 1024));
    }
}
