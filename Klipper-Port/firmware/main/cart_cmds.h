#pragma once

#include <stdbool.h>
#include <stdint.h>

// Registers the `cart` console command (cartridge driver bring-up and tests).
void cart_cmds_register(void);

// Renders `count` columns of a `cart` test pattern (all, none, walk, checker, nozzle:<n>) for the current
// cartridge type into `out` (count * PRINTCART_NOZDATA_SZ bytes). Prints a message and returns false for an
// unknown pattern.
bool cart_pattern_render(const char *name, uint32_t count, uint8_t *out);
