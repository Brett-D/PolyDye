#pragma once

#include <stdbool.h>
#include "esp_err.h"

#define SDCARD_MOUNT_POINT "/sdcard"

// Mounts the card as FAT at /sdcard, trying 4-bit mode first and then 1-bit.
esp_err_t sdcard_mount(void);
esp_err_t sdcard_unmount(void);
bool sdcard_is_mounted(void);
void sdcard_print_status(void);
