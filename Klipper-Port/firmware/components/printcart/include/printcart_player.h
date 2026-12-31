// Column player: turns a stream of nozzle columns into timed cartridge bus transfers.
//
// A filler task generates each column's waveform into a free DMA slot and runs the safety check on it.
// Columns are then sent in order by alarms on the board clock (pdclock) or by an external clock tick, from ISR
// context, so their timing doesn't depend on task scheduling. A sent slot is only reused after it has been
// refilled, so a column can never be repeated.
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

typedef enum {
    PRINTCART_OUT_SIM,     // nothing leaves the chip: waveforms are generated and checked only
    PRINTCART_OUT_NOFIRE,  // full-speed bus with F3/F5 forced LOW
    PRINTCART_OUT_SLOW,    // slowed bus clock (for the Arduino probe), F3/F5 forced LOW
    PRINTCART_OUT_LIVE,    // full waveform including fire pulses; needs boost on and an armed player
} printcart_output_t;

typedef enum {
    PRINTCART_TIMING_FREE_RUN,   // one column every period_us from the start of the run
    PRINTCART_TIMING_TRIGGERED,  // wait for printcart_player_trigger(), then one column every period_us
    PRINTCART_TIMING_EXT_CLOCK,  // one column per printcart_player_clock_tick()
    PRINTCART_TIMING_SCHEDULED,  // first column at a pdclock count, then a fixed (fractional) period
} printcart_timing_t;

// Fills nozdata (PRINTCART_NOZDATA_SZ bytes, already zeroed) with the next column.
// Returns false when there are no more columns.
typedef bool (*printcart_column_source_t)(uint8_t *nozdata, void *ctx);

typedef struct {
    printcart_template_id_t tpl;  // color_b_late, black_a or black_b (printcart_template_selectable())
    int fire_words;         // F3/F5 pulse length in bus words (PRINTCART_MIN_FIRE_WORDS..PRINTCART_MAX_FIRE_WORDS)
    printcart_output_t output;
    uint32_t slow_hz;       // bus clock in PRINTCART_OUT_SLOW
    printcart_clock_t clock; // NOFIRE/LIVE bus clock: PRINTCART_CLOCK_STOCK, the only one left
    int fire_gap;           // idle words from F3's end to S5/F5 (printcart_template_add_gap()), 0 (stock) to
                            // PRINTCART_FIRE_GAP_MAX_WORDS; passes and spits, not warm-ups
} printcart_player_config_t;

typedef enum {
    PRINTCART_CFG_TEMPLATE,    // printcart_template_id_t
    PRINTCART_CFG_FIRE_WORDS,  // int
    PRINTCART_CFG_OUTPUT,      // printcart_output_t
    PRINTCART_CFG_SLOW_HZ,     // uint32_t
    PRINTCART_CFG_CLOCK,       // printcart_clock_t
    PRINTCART_CFG_FIRE_GAP,    // int
} printcart_config_field_t;

// Why a run stopped early (printcart_player_status_t.fault).
typedef enum {
    PRINTCART_FAULT_NONE,
    PRINTCART_FAULT_NOT_READY,  // a pass's column wasn't ready at its time: columns were prepared too slowly
    PRINTCART_FAULT_BUS_BUSY,   // a pass's column was due while the bus was still sending the previous one
    PRINTCART_FAULT_BUS_STUCK,  // the bus was still busy at MAX_CONSECUTIVE_OVERRUNS column times in a row
    PRINTCART_FAULT_DISARMED,   // live output was disarmed (or its arming ran out) during the run
    PRINTCART_FAULT_LATE,       // a pass's column started more than a quarter period late
    PRINTCART_FAULT_CHECK,      // a column failed the waveform safety check
    PRINTCART_FAULT_DMA,        // a column couldn't be set up for DMA
    PRINTCART_FAULT_ATTACH,     // the bus couldn't be attached (busy, its zero flush failed, or a cartridge line read HIGH)
    PRINTCART_FAULT_CLOCK,      // a live column took noticeably longer or shorter than its clock setting says
} printcart_fault_t;

typedef struct {
    bool running;
    bool waiting_for_trigger;
    uint32_t columns_sent;
    uint32_t underruns;     // a column tick found no column ready (nothing was sent)
    uint32_t overruns;      // a column tick found the previous column still being sent
    uint32_t checks_failed;
    const char *last_fault; // NULL if none
    printcart_fault_t fault; // the same as a code, PRINTCART_FAULT_NONE if none
    uint32_t warm_left;     // warm-up columns of the current or last spit test not completed (yet)
    uint32_t fill_max_ticks; // slowest column preparation (render, safety check, DMA setup) of the run, pdclock ticks
    int column_words;
    uint32_t column_us;     // time one column takes on the bus
    uint32_t bus_hz;
    uint32_t measured_hz;   // bus rate measured from the last column transfer, 0 before the first one
    bool armed;
    uint32_t armed_left_s;
    uint32_t late_max_ticks; // worst lateness of a timed column (pdclock ticks) in the current/last run
    uint32_t clock_outliers; // live columns of the current/last run measured outside the clock bounds (interrupt
                             // latency, or a wrong clock if PRINTCART_COLUMN_CLOCK_RUN came in a row)
    // Bus clock checks before live runs since power-up: probes made, clock set-ups redone after a probe measured it
    // off, and checks that found it still off (nothing fired).
    uint32_t clock_probes;
    uint32_t clock_resets;
    uint32_t clock_refused;
    uint32_t clock_probe_hz;  // the last probe's measurement, 0 before the first
} printcart_player_status_t;

esp_err_t printcart_player_init(void);

// False if printcart_player_init() failed (or wasn't called); every other call then refuses or does nothing.
bool printcart_player_ready(void);

// Changes take effect on the next run (player idle only).
esp_err_t printcart_player_configure(const printcart_player_config_t *cfg);
// Changes one setting, keeping the others, as a single locked read-modify-write: callers in different tasks (the
// console and the Klipper link) can't undo each other's changes. Same rules as printcart_player_configure().
esp_err_t printcart_player_set(printcart_config_field_t field, uint32_t value);
void printcart_player_get_config(printcart_player_config_t *cfg);
// Back to the state after power-up: the default configuration (color_b_late, 6-word pulse, stock clock, simulated output),
// disarmed, and the last run's counters, fault and measured bus rate forgotten. Refused (ESP_ERR_INVALID_STATE) while
// a run is active or the self-test holds the bus.
esp_err_t printcart_player_reset(void);

// Arming for PRINTCART_OUT_LIVE: printcart_player_arm_request() returns a token that must be passed to
// printcart_player_arm_confirm() within 15 s. Arming lasts 5 minutes, and is cleared by a fault,
// printcart_player_disarm(), or a configuration change. It is checked before every live column, so disarming
// or running out of time stops a live run that is already going.
uint32_t printcart_player_arm_request(void);
esp_err_t printcart_player_arm_confirm(uint32_t token);
// For the Klipper link, where the user enables live ink explicitly (POLYDYE_ENABLE LIVE=1): arms without the token
// step or the 5-minute limit. Still cleared by a fault, printcart_player_disarm() or a configuration change.
void printcart_player_arm_persistent(void);
void printcart_player_disarm(void);

// PRINTCART_MAX_FIRE_NS, the longest F3/F5 pulse a live run may use whatever the bus clock, is in printcart_clock.h.
// Bus clock a configuration runs at, in Hz (its slow clock in PRINTCART_OUT_SLOW).
uint32_t printcart_player_bus_hz(const printcart_player_config_t *cfg);
// Pulse length of a configuration in ns, at its bus clock.
uint32_t printcart_player_pulse_ns(const printcart_player_config_t *cfg);
// printcart_player_set() that also refuses (ESP_ERR_INVALID_SIZE), in the same locked step, a change that would make
// the live pulse longer than PRINTCART_MAX_FIRE_NS. For the Klipper link; the console may set anything for its
// diagnostics, and live runs check the limit again when they start.
esp_err_t printcart_player_set_limited(printcart_config_field_t field, uint32_t value);
// ESP_OK if the current configuration's live pulse is within PRINTCART_MAX_FIRE_NS, else ESP_ERR_INVALID_SIZE
// (checked under the same lock as the setters; changes nothing).
esp_err_t printcart_player_check_limit(void);

// Starts a run in the background. period_us is ignored for PRINTCART_TIMING_EXT_CLOCK.
// Use printcart_player_start_at() for PRINTCART_TIMING_SCHEDULED.
// A live run whose first column would come less than BOARD_BOOST_SETTLE_US after the boost turned on is refused
// with ESP_ERR_NOT_FINISHED, and one whose pulse is longer than PRINTCART_MAX_FIRE_NS with ESP_ERR_INVALID_SIZE.
// Before a live run the bus clock is measured (printcart_bus_probe(), nothing reaches the cartridge); if it is off
// its setting by more than printcart_bus_hz_ok() allows even after setting it up again, the run is refused with
// ESP_ERR_INVALID_RESPONSE and nothing fires. Each live column is timed too: PRINTCART_COLUMN_CLOCK_RUN in a row outside
// the bounds, or one 1.5 times too fast, is a fault (printcart_column_clock()).
esp_err_t printcart_player_start(printcart_column_source_t source, void *ctx, printcart_timing_t timing,
                                 uint32_t period_us);
// Starts a scheduled run: the first column is sent at pdclock count `start`, column k at
// start + k * (period_ticks + period_frac / 65536). A column that starts more than a quarter period late, or misses
// its time (not ready, or the bus still busy), is a fault, so a pass is either printed on time or stopped.
esp_err_t printcart_player_start_at(printcart_column_source_t source, void *ctx, uint64_t start,
                                    uint32_t period_ticks, uint16_t period_frac);
// Options of a spit test run (printcart_player_start_spit()).
typedef struct {
    // Head warm-up: this many all-nozzle columns first, with pulses of warm_words (1..PRINTCART_WARM_MAX_WORDS, at most
    // PRINTCART_WARM_MAX_NS) every warm_period_ticks, then the source's columns, the first one a warm period after the
    // last warm-up column. 0 for none.
    uint32_t warm_columns;
    int warm_words;
    uint32_t warm_period_ticks;
} printcart_spit_opts_t;
// A scheduled spit test run: printcart_player_start_at() with the options above, with the configured template and
// pulse. ESP_ERR_INVALID_SIZE for a warm-up pulse over its limit, ESP_ERR_INVALID_ARG for one the builder refuses or a
// period shorter than its column. A spit has no position to keep: a late column or
// a missed column time doesn't stop it, the column just goes at the next one (counted as an underrun or overrun), and
// each column comes a whole period after the previous column's alarm actually fired, so tolerating a late one never
// brings columns closer together than the period (they can come a few us slower than asked). A bus stuck for three
// column times in a row still stops it.
esp_err_t printcart_player_start_spit(printcart_column_source_t source, void *ctx, uint64_t start,
                                      uint32_t period_ticks, const printcart_spit_opts_t *opts);
// Shortest column period the current configuration allows, in pdclock ticks.
uint32_t printcart_player_min_period_ticks(void);
// Stops the run, waits for the bus to go idle and returns all cartridge lines to GPIO LOW.
void printcart_player_stop(void);
// Blocks until the current run has finished (or timeout_ms elapses). Returns true if idle.
bool printcart_player_wait(uint32_t timeout_ms);

// Exclusive use of the cartridge bus outside the player (the self-test): fails while a run is active, and until
// printcart_player_release() no run can start and the configuration can't change. Meanwhile the player reports
// itself busy (printcart_player_wait() returns false).
esp_err_t printcart_player_reserve(void);
void printcart_player_release(void);

// ISR-safe inputs for the triggered and external-clock timing modes.
void printcart_player_trigger(void);
void printcart_player_clock_tick(void);

void printcart_player_get_status(printcart_player_status_t *st);

// True while the player is armed for live output (and the arming hasn't expired).
bool printcart_player_is_armed(void);

// Generates one column with the current template and pulse length (no bus). With fire == false the F3/F5
// bits are cleared. Returns the word count, or -1.
int printcart_player_render(const uint8_t *nozdata, bool fire, uint16_t *out, int out_max);

#ifdef __cplusplus
}
#endif
