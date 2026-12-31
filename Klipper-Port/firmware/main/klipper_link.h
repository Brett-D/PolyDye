// Klipper link: runs the Klipper MCU protocol on USB port 0 and prints the passes Klipper schedules.
//
// This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).
#pragma once

#include <stdbool.h>
#include "esp_err.h"

// Starts the USB device, the Klipper link task and the data port.
esp_err_t klipper_link_start(void);
// Prints link and scheduler state to the console.
void klipper_link_print_status(void);
// Reserves the board for a firmware update or a reboot: succeeds only while Klipper has no passes queued or
// printing and the boost and live output are off, and then refuses new passes until klipper_link_release().
bool klipper_link_reserve(void);
void klipper_link_release(void);
// Before the board restarts (it first leaves USB, which takes a moment): stops any cartridge output at once, from any
// task, and shuts the Klipper link down so no queued pass starts meanwhile.
void klipper_link_halt_for_restart(void);
