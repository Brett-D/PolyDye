// The board's master clock: one free-running 10 MHz hardware timer.
//
// It is the clock Klipper synchronises to (CLOCK_FREQ in the Klipper link) and the time base of the cartridge
// player, so a pass scheduled for clock T starts its first column at exactly T. It never stops or reloads.
// One alarm is available; it belongs to the cartridge player.
//
// This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PDCLOCK_HZ 10000000

// Called from the timer ISR with the alarm value that fired. Return true if a higher-priority task was woken.
typedef bool (*pdclock_alarm_cb_t)(uint64_t alarm, void *arg);

esp_err_t pdclock_init(void);
// Current count. ISR-safe and in IRAM.
uint64_t pdclock_now(void);
// Single alarm owner. Must be called before the first pdclock_alarm_at().
esp_err_t pdclock_set_alarm_callback(pdclock_alarm_cb_t cb, void *arg);
// Fires the callback when the count reaches `at`, or immediately if it already has. ISR-safe and in IRAM.
void pdclock_alarm_at(uint64_t at);
void pdclock_alarm_cancel(void);

#ifdef __cplusplus
}
#endif
