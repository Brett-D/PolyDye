#include "config_file.h"

#include <stdio.h>
#include "esp_log.h"
#include "sdcard.h"

static const char *TAG = "config";

#define CONFIG_PATH SDCARD_MOUNT_POINT "/config.txt"

esp_err_t config_file_load(app_config_t *cfg)
{
    FILE *f = fopen(CONFIG_PATH, "rb");
    if (!f) {
        ESP_LOGW(TAG, "%s not found (see firmware/sdcard/config.example.txt)", CONFIG_PATH);
        return ESP_ERR_NOT_FOUND;
    }
    int bad = 0;
    app_config_read_result_t result = app_config_read(cfg, f, &bad);
    fclose(f);

    switch (result) {
    case APP_CFG_READ_OK:
        break;
    case APP_CFG_READ_ERROR:
        ESP_LOGE(TAG, "%s: read error, settings not changed", CONFIG_PATH);
        return ESP_FAIL;
    case APP_CFG_READ_TOO_LARGE:
        ESP_LOGE(TAG, "%s is larger than %d bytes, settings not changed", CONFIG_PATH, APP_CFG_FILE_MAX);
        return ESP_ERR_INVALID_SIZE;
    case APP_CFG_READ_NO_MEM:
    default:
        return ESP_ERR_NO_MEM;
    }
    if (bad) {
        ESP_LOGW(TAG, "%s line %d was not understood and was skipped", CONFIG_PATH, bad);
    }
    ESP_LOGI(TAG, "loaded: wifi_ssid=\"%s\" hostname=%s", cfg->wifi_ssid, cfg->hostname);
    return ESP_OK;
}
