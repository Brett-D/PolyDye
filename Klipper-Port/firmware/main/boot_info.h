// Why the board last reset and how long it has been up, for the Klipper link (polydye_query_boot) and the console.
// This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).
#pragma once

#include <stdint.h>
#include "esp_system.h"

typedef struct {
    uint8_t reason;          // esp_reset_reason() of this boot (esp_reset_reason_t numbering)
    uint32_t uptime_s;       // since this boot
    // From RTC memory, which every reset but a power-on keeps (a brownout may lose it too): this boot's number since
    // power-on (1 after a power-on or when the record was lost), and how long the boot before it ran (to within about a
    // second; 0 if unknown).
    uint32_t boots;
    uint32_t prev_uptime_s;
} boot_info_t;

// Once at boot: reads and updates the RTC record and keeps this boot's uptime in it every second.
void boot_info_init(void);
void boot_info_get(boot_info_t *out);
// "power-on", "brownout", "task watchdog" and so on.
const char *boot_info_reason_name(esp_reset_reason_t reason);
