// Pass store: nozzle data for upcoming ink passes, held in PSRAM.
//
// A pass is identified by (layer, pass) and holds `columns` columns of PRINTCART_NOZDATA_SZ bytes each, in the
// order they are printed. Passes are uploaded over the USB data port and printed by the Klipper link.
//
// This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PASSSTORE_MAX_PASSES 1024
#define PASSSTORE_CART_COLOR 0
#define PASSSTORE_CART_BLACK 1
#define PASSSTORE_FLAG_ONCE  (1 << 0)  // delete the pass after it has been printed

typedef struct {
    uint16_t layer;
    uint16_t pass;
    uint16_t columns;
    uint8_t cart;
    uint8_t flags;
    const uint8_t *data;  // columns * PRINTCART_NOZDATA_SZ bytes
} passstore_pass_t;

esp_err_t passstore_init(void);

// PSRAM buffer for passstore_put(); free with passstore_free_buffer() if it isn't stored.
uint8_t *passstore_alloc_buffer(size_t bytes);
void passstore_free_buffer(uint8_t *buf);

// Stores a pass, taking ownership of `data` (from passstore_alloc_buffer()) on success. Replaces an existing pass
// with the same key unless that one is being printed (ESP_ERR_INVALID_STATE).
esp_err_t passstore_put(uint16_t layer, uint16_t pass, uint8_t cart, uint8_t flags, uint16_t columns, uint8_t *data);
bool passstore_info(uint16_t layer, uint16_t pass, uint16_t *columns, uint8_t *cart);
// Marks a pass as in use so it can't be deleted or replaced while printing. NULL if it doesn't exist.
const passstore_pass_t *passstore_acquire(uint16_t layer, uint16_t pass);
// Ends a use. `printed`: the pass was printed (a PASSSTORE_FLAG_ONCE pass is then deleted).
void passstore_release(const passstore_pass_t *p, bool printed);
esp_err_t passstore_delete(uint16_t layer, uint16_t pass);
// Deletes every pass that isn't in use. Returns how many were deleted.
int passstore_clear(void);
void passstore_stats(uint16_t *count, uint32_t *free_bytes);
// Copies up to `max` entries (data pointers omitted). Returns the number of passes stored.
int passstore_list(passstore_pass_t *out, int max);

#ifdef __cplusplus
}
#endif
