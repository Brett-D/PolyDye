// This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).
#include "fw_update.h"

#include <string.h>
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "mbedtls/sha256.h"
#include "klipper_link.h"
#include "printcart_player.h"
#include "usbdev.h"

static const char *TAG = "fwupdate";

static const esp_partition_t *s_target;
static esp_ota_handle_t s_handle;
static bool s_active;
static uint32_t s_size, s_written;
static uint32_t s_last_offset, s_last_len;  // the last chunk written, to recognise a resend
static char s_done_version[32];             // set by a successful finish, for a resent FW_END
static uint8_t s_expect_sha[32];
static mbedtls_sha256_context s_sha;
static esp_timer_handle_t s_confirm_timer;
static char s_invalid_version[32];
// Confirmation and the rollback deadline race; whichever takes the verdict first wins.
typedef enum { VERDICT_OPEN, VERDICT_CONFIRMED, VERDICT_EXPIRED } verdict_t;
static portMUX_TYPE s_verdict_lock = portMUX_INITIALIZER_UNLOCKED;
static verdict_t s_verdict = VERDICT_OPEN;
static int64_t s_deadline_us;  // when the rollback deadline expires (esp_timer time)

static bool take_verdict(verdict_t v)
{
    portENTER_CRITICAL(&s_verdict_lock);
    bool won = s_verdict == VERDICT_OPEN;
    if (won) {
        s_verdict = v;
    }
    portEXIT_CRITICAL(&s_verdict_lock);
    return won;
}

static void confirm_deadline(void *arg)
{
    if (!take_verdict(VERDICT_EXPIRED)) {
        return;  // confirmed meanwhile
    }
    ESP_LOGE(TAG, "the host didn't confirm this firmware within %d s: rolling back", FW_UPDATE_CONFIRM_TIMEOUT_S);
    klipper_link_halt_for_restart();  // no cartridge output while it leaves USB
    usbdev_detach(pdMS_TO_TICKS(500));  // an orderly unplug first; the restart is abrupt otherwise
    esp_ota_mark_app_invalid_rollback_and_reboot();
}

void fw_update_init(void)
{
    const esp_partition_t *invalid = esp_ota_get_last_invalid_partition();
    esp_app_desc_t desc;
    if (invalid && esp_ota_get_partition_description(invalid, &desc) == ESP_OK) {
        strlcpy(s_invalid_version, desc.version, sizeof(s_invalid_version));
        ESP_LOGW(TAG, "firmware %s in %s was rolled back", s_invalid_version, invalid->label);
    }
    if (strcmp(fw_update_state(), "pending") != 0) {
        return;
    }
    const esp_timer_create_args_t args = {.callback = confirm_deadline, .name = "fw_confirm"};
    s_deadline_us = esp_timer_get_time() + FW_UPDATE_CONFIRM_TIMEOUT_S * 1000000LL;
    if (esp_timer_create(&args, &s_confirm_timer) == ESP_OK &&
        esp_timer_start_once(s_confirm_timer, FW_UPDATE_CONFIRM_TIMEOUT_S * 1000000LL) == ESP_OK) {
        ESP_LOGW(TAG, "new firmware: waiting up to %d s for the host to confirm it", FW_UPDATE_CONFIRM_TIMEOUT_S);
    } else {
        // Without a deadline a broken image could stay; roll back now rather than risk it.
        esp_ota_mark_app_invalid_rollback_and_reboot();
    }
}

const char *fw_update_state(void)
{
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) != ESP_OK) {
        return "unknown";
    }
    switch (state) {
    case ESP_OTA_IMG_VALID:
        return "valid";
    case ESP_OTA_IMG_PENDING_VERIFY:
        return "pending";
    default:
        return "unknown";
    }
}

const char *fw_update_running_partition(void)
{
    return esp_ota_get_running_partition()->label;
}

const char *fw_update_last_invalid_version(void)
{
    return s_invalid_version[0] ? s_invalid_version : NULL;
}

bool fw_update_in_progress(void)
{
    return s_active;
}

static esp_err_t fail(const char **err, const char *why, esp_err_t code)
{
    *err = why;
    return code;
}

esp_err_t fw_update_begin(uint32_t size, const uint8_t sha256[32], const char **err)
{
    fw_update_abort();
    if (!strcmp(fw_update_state(), "pending")) {
        return fail(err, "this firmware isn't confirmed yet; confirm or reboot first", ESP_ERR_INVALID_STATE);
    }
    s_target = esp_ota_get_next_update_partition(NULL);
    if (!s_target) {
        return fail(err, "no spare firmware slot", ESP_ERR_NOT_FOUND);
    }
    if (size < 1024 || size > s_target->size) {
        return fail(err, "image size doesn't fit the firmware slot", ESP_ERR_INVALID_SIZE);
    }
    esp_err_t e = esp_ota_begin(s_target, size, &s_handle);
    if (e != ESP_OK) {
        return fail(err, "couldn't erase the firmware slot", e);
    }
    s_size = size;
    s_written = 0;
    s_last_offset = s_last_len = 0;
    s_done_version[0] = '\0';
    memcpy(s_expect_sha, sha256, sizeof(s_expect_sha));
    mbedtls_sha256_init(&s_sha);
    mbedtls_sha256_starts(&s_sha, 0);
    s_active = true;
    ESP_LOGW(TAG, "receiving %lu bytes into %s", (unsigned long)size, s_target->label);
    return ESP_OK;
}

esp_err_t fw_update_write(uint32_t offset, const uint8_t *data, size_t len, const char **err)
{
    if (!s_active) {
        return fail(err, "no update in progress", ESP_ERR_INVALID_STATE);
    }
    if (len && offset == s_last_offset && len == s_last_len && offset + len == s_written) {
        return ESP_OK;  // resent because our reply was lost; already written (the final SHA-256 check covers it)
    }
    if (offset != s_written || len > s_size - s_written) {
        return fail(err, "chunk out of order or past the end", ESP_ERR_INVALID_ARG);
    }
    esp_err_t e = esp_ota_write(s_handle, data, len);
    if (e != ESP_OK) {
        fw_update_abort();
        return fail(err, e == ESP_ERR_OTA_VALIDATE_FAILED ? "not an ESP32-S3 app image" : "flash write failed", e);
    }
    mbedtls_sha256_update(&s_sha, data, len);
    s_last_offset = offset;
    s_last_len = len;
    s_written += len;
    return ESP_OK;
}

esp_err_t fw_update_finish(char *version, size_t version_len, const char **err)
{
    if (!s_active && s_done_version[0]) {
        strlcpy(version, s_done_version, version_len);  // resent FW_END after a lost reply
        return ESP_OK;
    }
    if (!s_active) {
        return fail(err, "no update in progress", ESP_ERR_INVALID_STATE);
    }
    if (s_written != s_size) {
        fw_update_abort();
        return fail(err, "image incomplete", ESP_ERR_INVALID_SIZE);
    }
    uint8_t sha[32];
    mbedtls_sha256_finish(&s_sha, sha);
    mbedtls_sha256_free(&s_sha);
    if (memcmp(sha, s_expect_sha, sizeof(sha)) != 0) {
        esp_ota_abort(s_handle);
        s_active = false;
        return fail(err, "SHA-256 mismatch", ESP_ERR_INVALID_CRC);
    }
    s_active = false;
    esp_err_t e = esp_ota_end(s_handle);  // checks the image format and its own appended hash
    if (e != ESP_OK) {
        return fail(err, "the image failed the bootloader's checks", e);
    }
    esp_app_desc_t desc;
    if (esp_ota_get_partition_description(s_target, &desc) != ESP_OK ||
        strcmp(desc.project_name, esp_app_get_description()->project_name) != 0) {
        return fail(err, "not a PolyDye firmware image", ESP_ERR_INVALID_VERSION);
    }
    e = esp_ota_set_boot_partition(s_target);
    if (e != ESP_OK) {
        return fail(err, "couldn't select the new firmware", e);
    }
    strlcpy(version, desc.version, version_len);
    strlcpy(s_done_version, desc.version, sizeof(s_done_version));
    ESP_LOGW(TAG, "firmware %s written to %s; it runs after a reboot", desc.version, s_target->label);
    return ESP_OK;
}

void fw_update_abort(void)
{
    if (s_active) {
        esp_ota_abort(s_handle);
        mbedtls_sha256_free(&s_sha);
        s_active = false;
        ESP_LOGW(TAG, "update aborted");
    }
}

esp_err_t fw_update_confirm(const char **err)
{
    if (strcmp(fw_update_state(), "pending") != 0) {
        return ESP_OK;  // nothing to confirm
    }
    if (!printcart_player_ready()) {
        return fail(err, "the cartridge driver didn't start; not confirming this firmware", ESP_ERR_INVALID_STATE);
    }
    if (!take_verdict(VERDICT_CONFIRMED)) {
        return fail(err, "too late: the confirmation deadline passed and the board is rolling back",
                    ESP_ERR_TIMEOUT);
    }
    esp_err_t e = esp_ota_mark_app_valid_cancel_rollback();
    if (e != ESP_OK) {
        // Still unconfirmed: the deadline applies again. The timer may have fired (and stood down) meanwhile.
        portENTER_CRITICAL(&s_verdict_lock);
        s_verdict = VERDICT_OPEN;
        portEXIT_CRITICAL(&s_verdict_lock);
        int64_t left = s_deadline_us - esp_timer_get_time();
        if (s_confirm_timer) {
            esp_timer_stop(s_confirm_timer);
        }
        if (left <= 0 || !s_confirm_timer || esp_timer_start_once(s_confirm_timer, left) != ESP_OK) {
            confirm_deadline(NULL);  // rolls back now
        }
        return fail(err, "couldn't mark the firmware valid", e);
    }
    if (s_confirm_timer) {
        esp_timer_stop(s_confirm_timer);
    }
    ESP_LOGW(TAG, "firmware confirmed by the host");
    return ESP_OK;
}
