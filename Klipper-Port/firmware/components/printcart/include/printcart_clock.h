// Cartridge bus clocks, the live fire-pulse limit and the column-period limit. No hardware dependencies: the host
// tests and the Klipper link simulator use the same code as the board.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Sprite_tm's bus rate, one template word every 300 ns: no longer a run clock (the stock clock is the only one), but
// the top of the console's slow-mode range and the base of the pulse ranges.
#define PRINTCART_BUS_HZ_DEFAULT 3333333
// The stock PolyDye firmware's clock, the only run clock: 40 MHz XTAL, integer divider 1, pixel divider 7. On paper
// 5.714 MHz, but the LCD treats the divider of 1 as 2 (the HAL only allows 2 and up): the board measures 2.82-2.83 MHz,
// so 2.857 MHz. Set once at boot.
#define PRINTCART_BUS_HZ_STOCK 2857142

// Longest F3/F5 pulse a live run may use, whatever the bus clock: 100 % of the heater energy of Sprite_tm's 1.8 us at
// the cartridge's 16 V, at the 12.6 V the PolyDye high rail measures (16^2 x 1.8 / 12.6^2 = 2.9 us).
#define PRINTCART_MAX_FIRE_NS 2900
// Head warm-up before a spit test (printcart_player_start_spit()): every nozzle fired, PRINTCART_WARM_MAX_WORDS words
// at most and no longer than a live pulse. With 12 heaters on every F3/F5 pulse an all-nozzle column heats the head
// rather than spits at the PolyDye's 12.6 V; pulses up to 0.75 us are too short to boil ink anyway. Before 2.9 us the
// warm-up was limited to 0.75 us.
#define PRINTCART_WARM_MAX_NS PRINTCART_MAX_FIRE_NS
// A warm-up's heater duty, pulse / column period, is at most this many millionths: 2.9 us every 500 us (2 kHz), the
// all-nozzle heating that worked on hardware (2.7 us every 508 us).
#define PRINTCART_WARM_MAX_DUTY_PPM 5800
// Time the player adds to a column's time on the bus for the shortest column period it accepts.
#define PRINTCART_PERIOD_MARGIN_US 20

// The numbering is the Klipper link's (polydye_set_clock). Only the stock clock is left; ours (3.333 MHz) and half
// (1.667 MHz) were removed with runtime clock switching.
typedef enum {
    PRINTCART_CLOCK_OURS,   // removed
    PRINTCART_CLOCK_STOCK,  // the stock firmware's bus setup (PRINTCART_BUS_HZ_STOCK, no blank cycles)
    PRINTCART_CLOCK_HALF,   // removed
    PRINTCART_CLOCK_COUNT,
} printcart_clock_t;

// Nominal word rate of a bus clock: PRINTCART_BUS_HZ_STOCK for the stock clock, 0 for a removed or unknown one.
uint32_t printcart_clock_hz(printcart_clock_t clock);
// "ours", "stock", "half" (or "?").
const char *printcart_clock_name(printcart_clock_t clock);
// Length of a `words`-word fire pulse at `hz`, in ns, rounded up.
uint32_t printcart_pulse_ns(int words, uint32_t hz);
// True if a `words`-word pulse at `hz` is within PRINTCART_MAX_FIRE_NS.
bool printcart_pulse_within_limit(int words, uint32_t hz);
// Time one column of a `tpl_len`-word template takes on the bus at `hz`, in us, rounded up.
uint32_t printcart_column_us(int tpl_len, uint32_t hz);
// Shortest column period the player accepts for that column, in us.
uint32_t printcart_min_period_us(int tpl_len, uint32_t hz);
// True if a warm-up pulse of `pulse_ns` every `period_us` is within PRINTCART_WARM_MAX_DUTY_PPM.
bool printcart_warm_duty_ok(uint32_t pulse_ns, uint32_t period_us);

// The ESP32-S3 LCD_CAM clock: source / integer divider / pixel divider. Worked out here (host-tested) and programmed
// in full by printcart_bus.c after resetting the peripheral, so no field of an earlier setting carries over: a run at
// the (removed) ours clock once left the stock setting without its pixel divider (lcd_clk_equ_sysclk), 20 MHz instead
// of 2.857. The console's slow mode still sets other rates.
#define PRINTCART_LCD_PLL160M_HZ 160000000u
#define PRINTCART_LCD_XTAL_HZ    40000000u
#define PRINTCART_LCD_DIV_MAX    256  // integer divider
#define PRINTCART_LCD_PIXEL_DIV_MAX 64
typedef enum { PRINTCART_LCD_SRC_PLL160M, PRINTCART_LCD_SRC_XTAL } printcart_lcd_src_t;
typedef struct {
    printcart_lcd_src_t src;
    uint16_t div_num;   // 2..256; 1 only in the stock setting, which the hardware runs as 2
    uint8_t pixel_div;  // 1 (lcd_clk_equ_sysclk) or 2..64 (lcd_clkcnt_n = pixel_div - 1)
    bool no_blank;      // the stock setting: no blank cycles around a transfer
} printcart_lcd_clock_t;
// The setting closest to `hz` (PLL160M on a tie), as printcart_bus_set_clock() programs it.
printcart_lcd_clock_t printcart_lcd_clock_for_hz(uint32_t hz);
// The stock firmware's setting: XTAL, integer divider 1, pixel divider 7, no blank cycles (2.857 MHz).
printcart_lcd_clock_t printcart_lcd_clock_stock(void);
// The word rate the hardware makes of a setting.
uint32_t printcart_lcd_clock_hz(const printcart_lcd_clock_t *c);
// A live run's bus rate must measure within these of the setting before (and while) it fires. A measurement is
// slightly low (a few us of start and interrupt latency per transfer), so slow has more room than fast.
#define PRINTCART_BUS_HZ_FAST_PCT 5
#define PRINTCART_BUS_HZ_SLOW_PCT 8
bool printcart_bus_hz_ok(uint32_t measured_hz, uint32_t nominal_hz);

// Each live column's measured time on the bus, against its clock setting. A transfer's end is stamped in an interrupt,
// so other interrupts can make one column look tens to hundreds of us long (-16 % to -20 % on single stock columns,
// 2026-11-24), never short. So a column outside [lo, hi] is only an outlier; the run stops (FAULT) after
// PRINTCART_COLUMN_CLOCK_RUN of them in a row, or at once for a column no longer than gross_lo (1.5 times too fast or
// more: only a wrong clock does that, as the 18.49 MHz stock-clock failure did). *run counts outliers in a row.
#define PRINTCART_COLUMN_CLOCK_RUN 3
typedef enum {
    PRINTCART_COLUMN_CLOCK_OK,
    PRINTCART_COLUMN_CLOCK_OUTLIER,
    PRINTCART_COLUMN_CLOCK_FAULT,
} printcart_column_clock_t;
static inline __attribute__((always_inline)) printcart_column_clock_t printcart_column_clock(
    uint32_t ticks, uint32_t lo, uint32_t hi, uint32_t gross_lo, uint8_t *run)
{
    if (ticks <= gross_lo) {
        return PRINTCART_COLUMN_CLOCK_FAULT;
    }
    if (ticks >= lo && ticks <= hi) {
        *run = 0;
        return PRINTCART_COLUMN_CLOCK_OK;
    }
    if (*run < PRINTCART_COLUMN_CLOCK_RUN) {
        (*run)++;
    }
    return *run >= PRINTCART_COLUMN_CLOCK_RUN ? PRINTCART_COLUMN_CLOCK_FAULT : PRINTCART_COLUMN_CLOCK_OUTLIER;
}

#ifdef __cplusplus
}
#endif
