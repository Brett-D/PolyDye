// Board firmware updates over the data port, with automatic rollback.
//
// The host streams a new app image into the spare OTA slot (fw_update_begin/write/finish), then reboots the board.
// The new image boots "pending verify": the host must confirm it (fw_update_confirm) within
// FW_UPDATE_CONFIRM_TIMEOUT_S, which proves USB and the data port work. Otherwise, or if the board resets first,
// the bootloader goes back to the previous image (CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE).
//
// This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define FW_UPDATE_CONFIRM_TIMEOUT_S 120
#define FW_UPDATE_CHUNK_MAX         4096

// Call early in app_main. If this image is pending verification, starts the confirm deadline.
void fw_update_init(void);

// "valid", "pending" (waiting for the host's confirmation), or "unknown" (e.g. flashed by esptool).
const char *fw_update_state(void);
// Label of the running app partition ("ota_0" / "ota_1").
const char *fw_update_running_partition(void);
// Version of an image the bootloader rejected or rolled back from, or NULL.
const char *fw_update_last_invalid_version(void);
bool fw_update_in_progress(void);

// Each returns ESP_OK, or an error with *err set to a readable reason.
esp_err_t fw_update_begin(uint32_t size, const uint8_t sha256[32], const char **err);
esp_err_t fw_update_write(uint32_t offset, const uint8_t *data, size_t len, const char **err);
// Checks the image (format, SHA-256, project) and makes it the boot image. Copies its version to `version`.
esp_err_t fw_update_finish(char *version, size_t version_len, const char **err);
void fw_update_abort(void);
esp_err_t fw_update_confirm(const char **err);
