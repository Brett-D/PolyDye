// ESP32-S3 LCD_CAM i80 16-bit output for the cartridge bus, fed by GDMA.
// Each column is one transfer of a pre-mounted DMA slot, started from an ISR, so column timing comes from a
// hardware timer instead of task scheduling. Bus bit n drives LCD_DATA_OUTn, wired to BOARD_CART_PINS_INIT[n].
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "printcart_clock.h"
#include "printcart_genwaveform.h"
#include "printcart_templates.h"

#ifdef __cplusplus
extern "C" {
#endif

// PRINTCART_BUS_HZ_DEFAULT and _STOCK are in printcart_clock.h.
#define PRINTCART_BUS_HZ_MIN      2500
#define PRINTCART_BUS_SLOTS       6
#define PRINTCART_BUS_SLOT_WORDS  PRINTCART_WAVEFORM_WORDS(PRINTCART_TEMPLATE_MAX_LEN)

// Called from the LCD interrupt (IRAM) when a slot has been sent completely.
typedef void (*printcart_bus_done_cb_t)(int slot, void *arg);

// Brings the bus up with the stock firmware's clock (printcart_bus_set_clock_stock()), the board's default.
esp_err_t printcart_bus_init(printcart_bus_done_cb_t done_cb, void *arg);

// Sets the bus word rate (bus idle only). *actual_hz may be NULL. A setting other than the one in the registers resets
// the LCD peripheral and programs it in full, then reads the clock register back (printcart_lcd_clock_for_hz() works
// the setting out); the same setting again changes nothing.
esp_err_t printcart_bus_set_clock(uint32_t hz, uint32_t *actual_hz);
// The stock firmware's bus setup instead (bus idle only): XTAL, integer divider 1, pixel divider 7, and no blank
// cycles around each transfer (printcart_lcd_clock_stock()). Undone by the next printcart_bus_set_clock().
esp_err_t printcart_bus_set_clock_stock(void);
// Resets the LCD peripheral and programs the current clock setting again from scratch (bus idle only): for a clock
// that measured wrong.
esp_err_t printcart_bus_reset_clock(void);
uint32_t printcart_bus_get_clock(void);
// Bus rate measured from the last completed column transfer (words / DMA time, including a few us of start and
// interrupt latency, so slightly low), or 0 before the first one.
uint32_t printcart_bus_measured_hz(void);
// That transfer's duration in pdclock ticks and its words (0, 0 before the first one). ISR-safe.
void printcart_bus_last_transfer(uint32_t *ticks, uint32_t *words);
// Forgets that measurement, as after power-up (printcart_bus_measured_hz() returns 0 until the next transfer).
void printcart_bus_clear_measured(void);
// Measures the bus rate the clock setting really gives: times a transfer of a few hundred all-zero words with the pins
// detached (the cartridge sees nothing). Bus idle and pins detached only. The measurement is kept as the last one.
esp_err_t printcart_bus_probe(uint32_t *measured_hz);

// Routes the 12 cartridge GPIOs to the LCD outputs. First clocks a few zero words out with the pins still
// detached, so the LCD's output latch is 0 even after an aborted column; then refuses (and detaches) if any
// line reads HIGH.
esp_err_t printcart_bus_attach(void);
// Puts all 12 cartridge GPIOs back to plain GPIO outputs driven LOW, then stops any transfer.
// Register-level only, so it is also safe from an ISR.
void printcart_bus_detach(void);
bool printcart_bus_is_attached(void);

// DMA buffer of PRINTCART_BUS_SLOT_WORDS words for each slot.
uint16_t *printcart_bus_slot(int slot);
// Sets how many words of the slot are sent (task context, slot not in flight).
esp_err_t printcart_bus_mount(int slot, int words);

// Starts sending a mounted slot. Returns false if a transfer is already running. ISR- and task-safe.
bool printcart_bus_start(int slot);
bool printcart_bus_busy(void);
// Stops a running transfer immediately (lines keep their last level; detach first to force LOW).
void printcart_bus_abort(void);

#ifdef __cplusplus
}
#endif
