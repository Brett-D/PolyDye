// Test patterns defined on the raw nozzle data, so they work for any cartridge type.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The stock PolyDye firmware's firing, for the stock-emulation spit test: positions PRINTCART_STOCK_FIRST to
// PRINTCART_STOCK_LAST of each colour each fire with probability PRINTCART_STOCK_FIRE_PER_1024 / 1024 (its random
// dither at full ink, 24.9 %), and every column is sent twice in a row.
#define PRINTCART_STOCK_FIRST 14
#define PRINTCART_STOCK_LAST 85
#define PRINTCART_STOCK_FIRE_PER_1024 255

// Column `k` of the stock-emulation pattern into `noz` (PRINTCART_NOZDATA_SZ bytes; cleared first). Columns 2m and
// 2m + 1 are the same random column m; the randomness comes from a hash of m, so it needs no state. The same as
// printcart_pattern_random() with PRINTCART_RANDOM_STOCK.
void printcart_pattern_stock(uint8_t *noz, uint32_t k);

// A random pattern with every knob (the stock-emulation pattern generalised), for bisecting what makes a cartridge
// eject. Colour cartridges only: positions are Sprite_tm's colour positions (printcart_fire_nozzle_color()).
#define PRINTCART_RANDOM_FULL       1024  // density: every position
#define PRINTCART_RANDOM_REPEAT_MAX 16
#define PRINTCART_RANDOM_COLORS     7     // all three: bit 0 cyan (D1), bit 1 magenta (D2), bit 2 yellow (D3)
#define PRINTCART_RANDOM_PER_PULSE_MAX 12 // every heater of a fire pulse: 4 bits x 3 data lines
typedef struct {
    uint16_t density;    // 0..PRINTCART_RANDOM_FULL: each position fires with probability density / 1024
    uint8_t repeat;      // 1..PRINTCART_RANDOM_REPEAT_MAX: every random column is sent this many times in a row
    uint8_t colors;      // 1..7: which colours fire (bit 0 cyan, 1 magenta, 2 yellow)
    uint8_t first, last; // positions first..last (0..PRINTCART_COLOR_POSITIONS - 1) of each colour
    uint8_t per_pulse;   // 0: density decides; 1..12: exactly this many heaters on every F3 and every F5 pulse,
                         // chosen at random among the selected colours' positions on it (all of them if fewer)
} printcart_random_t;
#define PRINTCART_RANDOM_STOCK                                                                                       \
    {                                                                                                                \
        .density = PRINTCART_STOCK_FIRE_PER_1024, .repeat = 2, .colors = PRINTCART_RANDOM_COLORS,                   \
        .first = PRINTCART_STOCK_FIRST, .last = PRINTCART_STOCK_LAST, .per_pulse = 0,                                \
    }

// The heaters each fire pulse can fire under `r`'s colours and positions, worked out once (printcart_random_plan()).
typedef struct {
    printcart_random_t cfg;
    uint8_t count[14][2];      // per packet, F3 (bits 0-3) and F5 (bits 4-7)
    uint8_t slot[14][2][12];   // each one's data line * 8 + bit
} printcart_random_plan_t;

// True if every field of `r` is in range.
bool printcart_random_valid(const printcart_random_t *r);
// Fills `plan` for `r` (which must be valid).
void printcart_random_plan(printcart_random_plan_t *plan, const printcart_random_t *r);
// Column `k` of the random pattern into `noz` (PRINTCART_NOZDATA_SZ bytes; cleared first): random column k / repeat.
// With per_pulse 0, each selected position of each selected colour fires with probability density / 1024, drawn in
// the same order as printcart_pattern_stock() (so the stock settings give exactly its columns, and one colour on its
// own fires exactly what it does in all three). Otherwise every fire pulse gets exactly per_pulse of its eligible
// heaters. Stateless: the randomness is a hash of k / repeat.
void printcart_pattern_random(uint8_t *noz, uint32_t k, const printcart_random_plan_t *plan);

// The bank test (a fire-bank A/B check for a scope or logic analyser): column `k` fires position `first` of each
// selected colour, then `last`, in turns of `repeat` columns (first == last: that one position every column). Every
// column fires one position of each selected colour, so each fire line pulses at most once a column per selected
// colour, in that colour's packet for the position (one colour: one pulse a column). Uses plan's
// colors, first, last and repeat; density and per_pulse don't count. Positions 0-55 (bits 0-3) fire on F3 (PWRA),
// 56-111 (bits 4-7) on F5 (PWRB); p and p + 56 share a packet (printcart_fire_nozzle_color()).
void printcart_pattern_pair(uint8_t *noz, uint32_t k, const printcart_random_plan_t *plan);

#ifdef __cplusplus
}
#endif
