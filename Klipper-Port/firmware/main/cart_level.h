// Static levels on the cartridge's non-fire lines, for tracing the wiring with a multimeter (cartridge out).
// Shared by the console (`cart level`) and the Klipper link (polydye_set_level).
//
// This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define CART_LEVEL_TIMEOUT_S 300  // a held line goes back to LOW after this long
#define CART_LEVEL_LINES     10   // bus bits 0..9; F3/F5 (bits 10 and 11) are never driven statically

typedef enum {
    CART_LEVEL_LOW,
    CART_LEVEL_HIGH,
    CART_LEVEL_SLOW,  // toggles once a second
} cart_level_mode_t;

typedef struct {
    int bus_bit;              // -1 when no line is held
    cart_level_mode_t mode;
    bool high;                // the line's level right now
    uint32_t remaining_s;     // until it goes back to LOW
} cart_level_state_t;

// Call once at boot, before the console or the Klipper link can use the other functions.
void cart_level_init(void);

// Holds one line (bus bit 0..9: D1, D2, D3, CSYNC, S2, S4, S1, S5, DCLK, S3) and releases any other.
// ESP_ERR_INVALID_ARG for F3/F5 or an unknown bit, ESP_ERR_INVALID_STATE while the cartridge driver is running.
esp_err_t cart_level_set(int bus_bit, cart_level_mode_t mode);
// Back to LOW. Safe to call when nothing is held.
void cart_level_off(void);
void cart_level_get(cart_level_state_t *st);

// Console names (d1, csync, s3, dclk, ...): the bus bit, or -1 if unknown or a fire line.
int cart_level_bit_by_name(const char *name);
const char *cart_level_name(int bus_bit);
int cart_level_gpio(int bus_bit);
