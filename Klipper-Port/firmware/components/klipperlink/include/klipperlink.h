// Klipper MCU protocol for the PolyDye board: lets Klipper use the ESP32-S3 as a secondary MCU ("[mcu polydye]")
// so ink passes are scheduled on Klipper's synchronised clock.
//
// The core is plain C with no ESP-IDF dependency: the platform supplies a clock, a byte sink and a reboot hook
// (kl_port_t), and the application supplies the pass scheduler (kl_app_t). All kl_* calls except
// kl_request_shutdown() must come from one task.
//
// This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "kl_generated.h"

#ifdef __cplusplus
extern "C" {
#endif

#define KL_CLOCK_FREQ ((uint32_t)KL_CONST_CLOCK_FREQ)
#define KL_HOST_TIMEOUT_S 5        // host silence that counts as "host lost"
#define KL_MIN_LEAD_US    1000     // a pass must be scheduled at least this far in the future
#define KL_MAX_AHEAD_S    30       // ... and at most this far
#define KL_MOVE_COUNT     16       // reported to klippy; this MCU has no stepper queue

typedef struct {
    uint64_t (*clock_now)(void);                       // free-running clock at KL_CLOCK_FREQ, never wraps
    void (*write)(const uint8_t *data, size_t len);    // send bytes to the host
    // "reset" command: restart the MCU (doesn't return), or reset the application in place and call kl_init() again
    // (a soft reset). Called by kl_receive() once the block with the reset is acknowledged; kl_receive() then
    // returns at once and drops the rest of its input, which belonged to the session that was reset.
    void (*reboot)(void);
} kl_port_t;

// polydye_status flags
#define KL_PD_FLAG_BOOST   (1 << 0)
#define KL_PD_FLAG_LIVE    (1 << 1)
#define KL_PD_FLAG_RUNNING (1 << 2)
#define KL_PD_FLAG_LEVEL   (1 << 3)   // a signal-check line is held (polydye_query_level has the details)

// polydye_set_level states
#define KL_PD_LEVEL_OFF  0
#define KL_PD_LEVEL_HIGH 1
#define KL_PD_LEVEL_LOW  2
#define KL_PD_LEVEL_SLOW 3            // polydye_level only: toggling once a second (console `cart level slow`)
#define KL_PD_LEVEL_NONE 255          // polydye_level line when nothing is held

typedef struct {
    uint8_t flags;
    uint8_t queued;           // passes scheduled, not started
    uint32_t passes;          // passes completed since boot
    uint32_t late_max;        // worst first-column lateness seen, in clock ticks
    uint32_t faults;
    uint16_t store_count;     // passes held in the pass store
    uint32_t store_free;      // free pass-store memory, bytes
    uint8_t tpl;              // cartridge waveform template (polydye_set_template numbering), sent by polydye_cartridge
    uint8_t pulse;            // F3/F5 fire pulse in bus words, sent by polydye_cartridge
    uint8_t level_line;       // signal check, sent by polydye_level: held bus bit or KL_PD_LEVEL_NONE
    uint8_t level_state;      // KL_PD_LEVEL_HIGH, _LOW or _SLOW while a line is held
    uint16_t level_remaining; // seconds until the held line goes back to LOW
    uint8_t bus_clock;        // bus clock, sent by polydye_clock as stock: 1, the stock firmware's (the only one)
    uint32_t bus_hz;          // nominal bus rate
    uint32_t measured_hz;     // measured from the last column sent, 0 before the first
    uint8_t fire_gap;         // idle bus words from F3's end to F5, sent by polydye_fire_gap; 0 is stock
    // Sent by polydye_boot: esp_reset_reason(), uptime, boots since power-on and the boot before's uptime (RTC memory),
    // USB detaches and Klipper port closes since this boot.
    uint8_t reset_reason;
    uint32_t uptime_s;
    uint32_t boots;
    uint32_t prev_uptime_s;
    uint32_t usb_detaches;
    uint32_t port_closes;
} kl_pd_status_t;

// A spit test request: polydye_spit or polydye_spit_run.
typedef struct {
    uint16_t columns;         // spit columns; 0 only after a warm-up (a warm-up alone)
    uint8_t pattern;          // polydye_spit's pattern number
    uint16_t period_us;       // column period
    uint16_t warm_columns;    // all-nozzle warm-up columns before the spit, 0 for none
    uint8_t warm_words;       // their pulse in words
    uint16_t warm_period_us;  // their column period
} kl_spit_t;

// The random spit pattern's settings (polydye_set_spit_random); the meaning of each is printcart_random_t's.
typedef struct {
    uint16_t density;
    uint8_t repeat, colors, first, last, per_pulse;
} kl_random_t;

// The last (or current) column run, for polydye_run.
typedef struct {
    uint16_t fault;           // KL_STR_* reason it stopped early, KL_STR_NO_FAULT if it didn't
    uint32_t columns;         // columns sent, warm-up columns included
    uint32_t warm_left;       // warm-up columns not sent
    uint32_t underruns;       // column times with no column ready
    uint32_t overruns;        // column times with the bus still busy
    uint32_t late_max;        // worst column lateness, clock ticks
    uint32_t fill_max;        // slowest column preparation, clock ticks
} kl_pd_run_t;

// A prewarm burst (polydye_prewarm): warm columns of POLYDYE_PREWARM_WORDS every period_us, the first due at start.
typedef struct {
    uint64_t start;           // clock ticks; may be in the past (it then starts at once)
    uint16_t columns;
    uint16_t period_us;
} kl_prewarm_t;

// polydye_prewarm_state's states.
enum {
    KL_BURST_NONE,
    KL_BURST_QUEUED,
    KL_BURST_FIRING,
    KL_BURST_DONE,
    KL_BURST_CUT,      // ended early, making way for a pass, a spit test or live ink going off
    KL_BURST_SKIPPED,  // never fired: live ink off, a spit test, a firmware update, or a pass queued over its start
};

// The last prewarm burst, for polydye_prewarm_state.
typedef struct {
    uint8_t state;                 // KL_BURST_*
    uint32_t start, end;           // its first column's clock, its last column's (planned, or when it ended early)
    uint32_t columns;              // columns it fired
} kl_prewarm_state_t;

typedef struct {
    bool (*pass_info)(uint16_t layer, uint16_t pass, uint16_t *columns, uint8_t *cart);
    // Queue a pass whose first column is due at `start` (clock ticks). Column period = period + frac/65536 ticks.
    // Returns 0 or a KL_STR_* shutdown reason.
    int (*schedule)(uint64_t start, uint32_t period, uint16_t frac, uint16_t layer, uint16_t pass);
    void (*cancel)(void);                     // drop queued passes (a running pass finishes)
    int (*set_mode)(bool boost, bool live);   // returns 0 or a KL_STR_* shutdown reason
    void (*status)(kl_pd_status_t *st);
    void (*shutdown)(void);                   // stop now: player off, F3/F5 LOW, live off, boost off
    bool (*busy)(void);                       // passes queued or running
    bool (*powered)(void);                    // boost or live output on
    void (*power_off)(void);                  // boost off, live off
    int (*set_template)(uint8_t tpl);         // cartridge waveform template; 0 or a KL_STR_* shutdown reason
    int (*set_pulse)(uint8_t words);          // fire pulse in bus words; 0 or a KL_STR_* shutdown reason
    int (*set_level)(uint8_t line, uint8_t state);  // signal check (polydye_set_level); 0 or a KL_STR_* reason
    int (*spit)(const kl_spit_t *spit);       // spit test; 0 or a KL_STR_* shutdown reason
    int (*set_clock)(uint8_t clock);          // bus clock (polydye_set_clock, stock only); 0 or a KL_STR_* reason
    void (*run_result)(kl_pd_run_t *run);     // the last column run (polydye_query_run)
    int (*set_random)(const kl_random_t *r);  // random spit pattern settings; 0 or a KL_STR_* shutdown reason
    // A prewarm burst: 0, or a KL_STR_* shutdown reason for one outside the limits (one that can't run now is
    // skipped, not refused).
    int (*prewarm)(const kl_prewarm_t *rq);
    void (*prewarm_state)(kl_prewarm_state_t *st);
    int (*set_fire_gap)(uint8_t words);       // fire gap in bus words; 0 or a KL_STR_* shutdown reason
} kl_app_t;

void kl_init(const kl_port_t *port, const kl_app_t *app);
// Feed bytes received from the host.
void kl_receive(const uint8_t *data, size_t len);
// Call every few milliseconds: handles requested shutdowns, host loss and stats.
void kl_poll(void);
// The host closed the port (USB disconnect or DTR dropped).
void kl_host_closed(void);
// Safe from any task (not ISRs): shuts down at the next kl_poll().
void kl_request_shutdown(uint16_t reason);

bool kl_is_shutdown(void);
uint16_t kl_shutdown_reason(void);
const char *kl_reason_str(uint16_t reason);
bool kl_is_configured(void);
bool kl_host_seen(void);

// Encode and send a response. Integer parameters are passed as uint32_t, KL_PARAM_STRING as const char *,
// KL_PARAM_BUFFER as (uint32_t len, const uint8_t *data).
void kl_sendf(const kl_response_t *r, ...);

// Internal, shared with kl_polydye.c.
void kl_shutdown(uint16_t reason);
const kl_port_t *kl_port(void);
const kl_app_t *kl_app(void);
bool kl_oid_valid(uint8_t oid);
void kl_polydye_reset(void);

#ifdef __cplusplus
}
#endif
