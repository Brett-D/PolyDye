// Host simulator of the PolyDye Klipper MCU, for testing klippy and the polydye add-on without hardware.
//
//   kl_sim <pty-symlink> [--pass LAYER:PASS:COLUMNS:CART]... [--log FILE] [--level-timeout SECONDS]
//          [--fault-file FILE] [--clock-fault-file FILE] [--noise PERMILLE [--noise-seed N]]
//
// Creates a pseudo-terminal, symlinks its slave end to <pty-symlink> (use it as `serial:` in printer.cfg) and runs
// the same protocol core as the firmware. Passes are "printed" on the host clock: the log gets one line per event,
// e.g. "PASS_START layer=3 pass=7 sched=123 actual=124".
//
// This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "klipperlink.h"
#include "printcart_clock.h"
#include "printcart_patterns.h"
#include "printcart_templates.h"

#define MAX_PASSES  64
#define QUEUE_LEN   8  // passes; bursts have BURST_QUEUE slots of their own, like the board's
#define BURST_QUEUE 2

static int g_master = -1;
static FILE *g_log;
static volatile sig_atomic_t g_stop;

typedef struct {
    uint16_t layer, pass, columns;
    uint8_t cart;
} sim_pass_t;
static sim_pass_t g_store[MAX_PASSES];
static int g_store_n;

typedef struct {
    uint64_t start;
    uint32_t period;
    uint16_t frac;
    const sim_pass_t *p;      // NULL: a prewarm burst
    uint16_t warm_columns;    // a burst's columns and their period
    uint16_t warm_period_us;
    uint32_t seq;             // a burst's request number (g_burst_seq)
} sched_t;
static sched_t g_queue[QUEUE_LEN + BURST_QUEUE];
static int g_queue_n;
static bool g_running;
static uint64_t g_run_end;
static uint64_t g_last_end;
static bool g_boost, g_live;
static uint32_t g_passes, g_late_max, g_faults;

static void logf_(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}

// CLOCK_MONOTONIC_RAW, like klippy's own clock: it isn't slewed by time synchronisation, so the simulated MCU
// behaves like a crystal (WSL slews CLOCK_MONOTONIC by up to a few tenths of a percent).
static uint64_t sim_clock(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return ((uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec) / (1000000000ULL / KL_CLOCK_FREQ);
}

// sim_clock() when the simulator started: its power-on, for polydye_boot's uptime. Klipper's in-place reset keeps it.
static uint64_t g_power_on;

// --noise PERMILLE: that many bytes in a thousand, in each direction, are dropped or have one bit flipped (half each),
// from a fixed pseudo-random sequence (--noise-seed), so real klippy has to recover from damaged, lost and
// out-of-order blocks. The counts go to the log.
static uint32_t g_noise_permille;
static uint32_t g_noise_rng = 0x2545F491u;
static uint64_t g_noise_in_drop, g_noise_in_flip, g_noise_out_drop, g_noise_out_flip;

static uint32_t noise_rand(void)
{
    g_noise_rng ^= g_noise_rng << 13;
    g_noise_rng ^= g_noise_rng >> 17;
    g_noise_rng ^= g_noise_rng << 5;
    return g_noise_rng;
}

// Applies the noise to `d` in place; returns the length left.
static size_t add_noise(uint8_t *d, size_t n, uint64_t *drops, uint64_t *flips)
{
    size_t out = 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t b = d[i];
        if (g_noise_permille && noise_rand() % 1000 < g_noise_permille) {
            if (noise_rand() & 1) {
                (*drops)++;
                continue;
            }
            b ^= (uint8_t)(1u << (noise_rand() % 8));
            (*flips)++;
        }
        d[out++] = b;
    }
    return out;
}

static void sim_write_raw(const uint8_t *d, size_t n)
{
    while (n) {
        ssize_t w = write(g_master, d, n);
        if (w < 0) {
            if (errno == EINTR || errno == EAGAIN) {
                continue;
            }
            return;
        }
        d += w;
        n -= (size_t)w;
    }
}

static void sim_write(const uint8_t *d, size_t n)
{
    if (!g_noise_permille) {
        sim_write_raw(d, n);
        return;
    }
    while (n) {
        uint8_t buf[256];
        size_t chunk = n < sizeof(buf) ? n : sizeof(buf);
        memcpy(buf, d, chunk);
        sim_write_raw(buf, add_noise(buf, chunk, &g_noise_out_drop, &g_noise_out_flip));
        d += chunk;
        n -= chunk;
    }
}

static void sim_reboot(void);
static const kl_port_t g_port = {sim_clock, sim_write, sim_reboot};

static const sim_pass_t *find_pass(uint16_t layer, uint16_t pass)
{
    for (int i = 0; i < g_store_n; i++) {
        if (g_store[i].layer == layer && g_store[i].pass == pass) {
            return &g_store[i];
        }
    }
    return NULL;
}

static bool app_pass_info(uint16_t layer, uint16_t pass, uint16_t *columns, uint8_t *cart)
{
    const sim_pass_t *p = find_pass(layer, pass);
    if (p) {
        *columns = p->columns;
        *cart = p->cart;
    }
    return p != NULL;
}

// Signal check (polydye_set_level): the held line, or KL_PD_LEVEL_NONE.
static uint8_t g_level_line = KL_PD_LEVEL_NONE, g_level_state;
static uint64_t g_level_deadline;
static uint32_t g_level_timeout_s = KL_CONST_POLYDYE_LEVEL_TIMEOUT;

static void level_off(const char *why)
{
    if (g_level_line != KL_PD_LEVEL_NONE) {
        g_level_line = KL_PD_LEVEL_NONE;
        logf_("LEVEL off (%s)", why);
    }
}

static uint64_t pass_end(uint64_t start, uint32_t period, uint16_t frac, uint16_t columns)
{
    uint64_t q16 = ((uint64_t)period << 16) | frac;
    return start + ((q16 * columns) >> 16);
}

static bool g_spitting;
static uint64_t g_spit_end;
static uint32_t min_period_ticks(void);
// Prewarm bursts (polydye_prewarm), like the board's: queued like passes, making way (SIM_BURST_STOP_TICKS before) for
// whatever comes next in the queue, for a spit test, live ink going off or a cancel; not reported as running or queued.
#define SIM_BURST_STOP_TICKS (70 * (KL_CLOCK_FREQ / 1000))  // the board's PREPARE_TICKS + STOP_TICKS
static kl_prewarm_state_t g_burst;  // the last burst asked for (g_burst_seq): only its own events change it
static uint32_t g_burst_seq, g_running_seq;
static bool g_burst_running;
static uint64_t g_burst_start, g_burst_end, g_burst_period;
static uint32_t g_burst_columns;

static int queued_passes(void);

// Columns the running burst has fired by `now` (column k is due at its start + k periods).
static uint32_t burst_fired(uint64_t now)
{
    const uint64_t t = now > g_burst_start ? now - g_burst_start : 0;
    const uint64_t fired = (t + g_burst_period - 1) / g_burst_period;
    return (uint32_t)(fired < g_burst_columns ? fired : g_burst_columns);
}

// Ends a running burst at `now`, early if `cut`.
static void burst_end(uint64_t now, bool cut)
{
    if (!g_burst_running) {
        return;
    }
    g_burst_running = false;
    const uint32_t columns = cut ? burst_fired(now) : g_burst_columns;
    if (g_running_seq == g_burst_seq) {
        g_burst.columns = columns;
        g_burst.state = cut ? KL_BURST_CUT : KL_BURST_DONE;
        if (cut) {
            g_burst.end = (uint32_t)now;
        }
    }
    logf_("PREWARM_END %s columns=%u", cut ? "cut" : "done", columns);
}
// The random spit pattern's settings (polydye_set_spit_random), the stock pattern's after a reset.
#define SIM_RANDOM_STOCK {PRINTCART_STOCK_FIRE_PER_1024, 2, PRINTCART_RANDOM_COLORS, PRINTCART_STOCK_FIRST, \
                          PRINTCART_STOCK_LAST, 0}
static kl_random_t g_random = SIM_RANDOM_STOCK;
// The last run, for polydye_query_run. A spit test started while the --fault-file exists (which it removes) stops
// after SIM_FAULT_COLUMNS columns with a cartridge driver fault, like the board's.
#define SIM_FAULT_COLUMNS 17
#define SIM_FILL_TICKS    123  // the slowest column preparation the simulated runs report (12.3 us)
static kl_pd_run_t g_run = {.fault = KL_STR_NO_FAULT};
// A run in progress counts its columns by their times: warm-up columns every warm period from start, then the others
// every period from a warm-up period after the last warm-up column. Periods are in 1/65536 ticks, like a pass's, and
// column k of a phase is due at its start + (k * period) >> 16, like pass_end() and the board's column alarms.
static struct {
    bool active;
    uint64_t start, warm_q16, period_q16;
    uint32_t warm, columns;
} g_progress;
static const char *g_fault_file;
static const char *g_clock_fault_file;  // the next live spit measures 18.491 MHz (stock: 2.857)
static uint32_t g_measured_override;    // measured bus rate polydye_query_clock reports instead, 0 for none
static uint64_t g_spit_fault_at;  // 0: the spit runs to its end

static void run_begin(uint64_t start, uint32_t warm, uint64_t warm_q16, uint32_t columns, uint64_t period_q16)
{
    g_run = (kl_pd_run_t){.fault = KL_STR_NO_FAULT, .warm_left = warm, .fill_max = SIM_FILL_TICKS};
    g_progress.active = true;
    g_progress.start = start;
    g_progress.warm = warm;
    g_progress.warm_q16 = warm_q16;
    g_progress.columns = columns;
    g_progress.period_q16 = period_q16;
}

// Columns of a phase (`n` of them, every `q16`) due by `t` ticks after it starts: k with (k * q16) >> 16 <= t.
static uint32_t due_by(uint64_t t, uint64_t q16, uint32_t n)
{
    const uint64_t k = (((t + 1) << 16) + q16 - 1) / q16;
    return k < n ? (uint32_t)k : n;
}

// Brings g_run's counts up to `now`, and stops counting if `end` (the run finished or stopped).
static void run_update(uint64_t now, bool end)
{
    if (!g_progress.active) {
        return;
    }
    uint32_t warm = 0, rest = 0;
    if (now >= g_progress.start) {
        const uint64_t t = now - g_progress.start, warm_end = (g_progress.warm * g_progress.warm_q16) >> 16;
        if (g_progress.warm) {
            warm = due_by(t, g_progress.warm_q16, g_progress.warm);
        }
        if (t >= warm_end && g_progress.columns) {
            rest = due_by(t - warm_end, g_progress.period_q16, g_progress.columns);
        }
    }
    g_run.columns = warm + rest;
    g_run.warm_left = g_progress.warm - warm;
    g_progress.active = !end;
}

static int app_schedule(uint64_t start, uint32_t period, uint16_t frac, uint16_t layer, uint16_t pass)
{
    if (g_spitting) {
        return KL_STR_SPIT_RUNNING;
    }
    const sim_pass_t *p = find_pass(layer, pass);
    if (!p) {
        return KL_STR_PASS_MISSING;
    }
    if (period < min_period_ticks()) {
        return KL_STR_PASS_PERIOD;
    }
    if (queued_passes() >= QUEUE_LEN) {
        return KL_STR_PASS_QUEUE_FULL;
    }
    if (start < g_last_end) {
        return KL_STR_PASS_ORDER;
    }
    g_queue[g_queue_n++] = (sched_t){.start = start, .period = period, .frac = frac, .p = p};
    g_last_end = pass_end(start, period, frac, p->columns);
    level_off("pass scheduled");
    logf_("SCHEDULE layer=%u pass=%u start=%" PRIu64 " period=%u frac=%u columns=%u", layer, pass, start, period,
          frac, p->columns);
    return 0;
}

// Ends a running burst and drops queued ones.
static void bursts_drop(void)
{
    burst_end(sim_clock(), true);
    int n = 0;
    for (int i = 0; i < g_queue_n; i++) {
        if (g_queue[i].p) {
            g_queue[n++] = g_queue[i];
        }
    }
    if (n != g_queue_n) {
        if (g_burst.state == KL_BURST_QUEUED) {
            g_burst.state = KL_BURST_SKIPPED;
        }
        logf_("PREWARM_DROPPED");
        g_queue_n = n;
        // A dropped burst no longer holds passes back: after the pass printing and the passes queued.
        g_last_end = g_running ? g_run_end : 0;
        for (int i = 0; i < g_queue_n; i++) {
            const uint64_t e = pass_end(g_queue[i].start, g_queue[i].period, g_queue[i].frac, g_queue[i].p->columns);
            g_last_end = e > g_last_end ? e : g_last_end;
        }
    }
}

static int queued_passes(void)
{
    int n = 0;
    for (int i = 0; i < g_queue_n; i++) {
        n += g_queue[i].p != NULL;
    }
    return n;
}

static void app_cancel(void)
{
    bursts_drop();
    g_queue_n = 0;
    g_last_end = g_running ? g_run_end : 0;
    logf_("CANCEL");
    if (g_spitting) {
        g_spitting = false;
        run_update(sim_clock(), true);
        logf_("SPIT_END cancelled");
    }
}

static uint8_t g_tpl = 4;    // cartridge template: color_b_late, the board's (stock) default
static uint8_t g_pulse = 6;  // fire pulse in bus words, the board's default
static uint8_t g_gap;        // fire gap in bus words, 0 (stock) by default
static const uint8_t g_clock = PRINTCART_CLOCK_STOCK;  // bus clock: the stock one, the only one left
static bool g_sent_columns;    // anything sent yet (for the measured bus rate)

static uint32_t bus_hz(void)
{
    return printcart_clock_hz((printcart_clock_t)g_clock);
}

// Like the firmware: one column of the current template, pulse and gap on the bus at the current clock, plus the
// player's margin.
static int column_words(void)
{
    uint16_t tpl[PRINTCART_TEMPLATE_MAX_LEN];
    return printcart_template_build_gap(tpl, PRINTCART_TEMPLATE_MAX_LEN, (printcart_template_id_t)g_tpl, g_pulse,
                                        g_gap);
}

static uint32_t min_period_ticks(void)
{
    int len = column_words();
    return printcart_min_period_us(len, bus_hz()) * (KL_CLOCK_FREQ / 1000000);
}

static int app_set_mode(bool boost, bool live)
{
    if (live && !boost) {
        return KL_STR_LIVE_REFUSED;
    }
    if (!live) {
        bursts_drop();  // a burst needs live ink
    }
    g_boost = boost;
    g_live = live;
    logf_("MODE boost=%d live=%d", boost, live);
    if (!boost || live) {
        level_off("mode");
    }
    return 0;
}

static void app_status(kl_pd_status_t *st)
{
    st->flags = (uint8_t)((g_boost ? KL_PD_FLAG_BOOST : 0) | (g_live ? KL_PD_FLAG_LIVE : 0) |
                          (g_running || g_spitting ? KL_PD_FLAG_RUNNING : 0));
    st->queued = (uint8_t)queued_passes();
    st->passes = g_passes;
    st->late_max = g_late_max;
    st->faults = g_faults;
    st->store_count = (uint16_t)g_store_n;
    st->store_free = 8u * 1024 * 1024;
    st->tpl = g_tpl;
    st->pulse = g_pulse;
    st->fire_gap = g_gap;
    // Like the board's polydye_boot: a power-on reset, up since the simulator started, its first boot.
    st->reset_reason = 1;
    st->uptime_s = (uint32_t)((sim_clock() - g_power_on) / KL_CLOCK_FREQ);
    st->boots = 1;
    st->bus_clock = g_clock;
    st->bus_hz = bus_hz();
    st->measured_hz = g_measured_override ? g_measured_override : g_sent_columns ? st->bus_hz : 0;
    st->level_line = g_level_line;
    st->level_state = g_level_line == KL_PD_LEVEL_NONE ? KL_PD_LEVEL_OFF : g_level_state;
    st->level_remaining = 0;
    if (g_level_line != KL_PD_LEVEL_NONE) {
        st->flags |= KL_PD_FLAG_LEVEL;
        uint64_t now = sim_clock();
        st->level_remaining = now < g_level_deadline
                                  ? (uint16_t)((g_level_deadline - now + KL_CLOCK_FREQ - 1) / KL_CLOCK_FREQ)
                                  : 0;
    }
}

static void app_shutdown(void)
{
    burst_end(sim_clock(), true);
    if (g_burst.state == KL_BURST_QUEUED) {
        g_burst.state = KL_BURST_SKIPPED;
    }
    g_queue_n = 0;
    g_running = false;
    g_last_end = 0;
    g_boost = g_live = false;
    g_spitting = false;
    run_update(sim_clock(), true);  // a pass or spit stops where it got to
    level_off("shutdown");
    if (kl_is_shutdown()) {
        logf_("SHUTDOWN reason=%s", kl_reason_str(kl_shutdown_reason()));
    } else {
        logf_("STOP");
    }
}

static bool app_busy(void) { return queued_passes() > 0 || g_running || g_spitting; }
static bool app_powered(void) { return g_boost || g_live; }
static void app_power_off(void)
{
    bursts_drop();  // like the board's power_down()
    g_boost = g_live = false;
    level_off("power off");
    logf_("POWER_OFF");
}

static int app_set_template(uint8_t tpl)
{
    if (tpl >= PRINTCART_TEMPLATE_COUNT) {
        return KL_STR_TEMPLATE_REFUSED;
    }
    if (!printcart_template_selectable((printcart_template_id_t)tpl)) {
        return KL_STR_TEMPLATE_REMOVED;
    }
    if (tpl != g_tpl) {
        if (app_busy() || g_live) {  // like the board: the boost may be on (POLYDYE_BOOST_IDLE_S)
            return KL_STR_TEMPLATE_REFUSED;
        }
        g_tpl = tpl;
        logf_("TEMPLATE %u", tpl);
    }
    return 0;
}

// Like the firmware: a pulse longer than POLYDYE_PULSE_MAX_NS at the bus clock is refused.
static bool pulse_too_long(unsigned words, uint8_t clock)
{
    return !printcart_pulse_within_limit((int)words, printcart_clock_hz((printcart_clock_t)clock));
}

static int app_set_pulse(uint8_t words)
{
    if (words < KL_CONST_POLYDYE_PULSE_MIN || words > KL_CONST_POLYDYE_PULSE_MAX) {
        return KL_STR_PULSE_REFUSED;
    }
    if (pulse_too_long(words, g_clock)) {
        return KL_STR_PULSE_TOO_LONG;
    }
    if (words != g_pulse) {
        if (app_busy() || g_live) {  // like the board: the boost may be on (POLYDYE_BOOST_IDLE_S)
            return KL_STR_PULSE_REFUSED;
        }
        g_pulse = words;
        logf_("PULSE %u", words);
    }
    return 0;
}

// Like the board: 0..POLYDYE_FIRE_GAP_MAX, changed only while idle with live ink off.
static int app_set_fire_gap(uint8_t words)
{
    if (words > KL_CONST_POLYDYE_FIRE_GAP_MAX) {
        return KL_STR_FIRE_GAP_REFUSED;
    }
    if (words != g_gap) {
        if (app_busy() || g_live) {
            return KL_STR_FIRE_GAP_REFUSED;
        }
        g_gap = words;
        logf_("FIRE_GAP %u", words);
    }
    return 0;
}

// Same rules as the firmware: a non-fire line, the boost on, live off, nothing queued or printing.
static int app_set_level(uint8_t line, uint8_t state)
{
    if (state == KL_PD_LEVEL_OFF) {
        level_off("off");
        return 0;
    }
    if (line > 9 || (state != KL_PD_LEVEL_HIGH && state != KL_PD_LEVEL_LOW) || !g_boost || g_live || app_busy()) {
        return KL_STR_LEVEL_REFUSED;
    }
    g_level_line = line;
    g_level_state = state;
    g_level_deadline = sim_clock() + (uint64_t)g_level_timeout_s * KL_CLOCK_FREQ;
    logf_("LEVEL line=%u state=%u", line, state);
    return 0;
}

// Like the board: the removed mid and sparse patterns refused, a black template refused for the stock pattern, the
// column period long enough for the column and the spit no longer than 10 s, and a warm-up's pulse, period and length
// within theirs.
static int app_spit(const kl_spit_t *rq)
{
    const uint32_t default_us = 1000000 / KL_CONST_POLYDYE_SPIT_HZ;
    const uint16_t columns = rq->columns;
    if ((columns == 0 && !rq->warm_columns) || columns > KL_CONST_POLYDYE_SPIT_MAX ||
        rq->pattern >= KL_CONST_POLYDYE_SPIT_PATTERNS) {
        return KL_STR_SPIT_REFUSED;
    }
    if (rq->pattern == 1 || rq->pattern == 2) {
        return KL_STR_SPIT_PATTERN_REMOVED;
    }
    bursts_drop();  // a spit test takes over from prewarm bursts
    if (!g_boost || !g_live || app_busy()) {
        return KL_STR_SPIT_REFUSED;
    }
    if ((rq->pattern == 3 || rq->pattern == 4 || rq->pattern == 5) && (g_tpl == 2 || g_tpl == 3)) {
        return KL_STR_SPIT_REFUSED;
    }
    uint16_t tpl[PRINTCART_TEMPLATE_MAX_LEN];
    int len = column_words();
    const uint64_t max_us = (uint64_t)KL_CONST_POLYDYE_SPIT_MAX * default_us;
    if (len <= 0 || rq->period_us < printcart_min_period_us(len, bus_hz()) ||
        (uint64_t)columns * rq->period_us > max_us) {
        return KL_STR_SPIT_PERIOD_REFUSED;
    }
    if (rq->warm_columns) {
        int wlen = printcart_template_build_warm(tpl, PRINTCART_TEMPLATE_MAX_LEN, (printcart_template_id_t)g_tpl,
                                                 rq->warm_words);
        const uint32_t warm_ns = printcart_pulse_ns(rq->warm_words, bus_hz());
        if (wlen <= 0 || warm_ns > PRINTCART_WARM_MAX_NS || !printcart_warm_duty_ok(warm_ns, rq->warm_period_us) ||
            rq->warm_period_us < printcart_min_period_us(wlen, bus_hz()) ||
            (uint64_t)rq->warm_columns * rq->warm_period_us > (uint64_t)KL_CONST_POLYDYE_WARM_MAX_MS * 1000) {
            return KL_STR_SPIT_WARM_REFUSED;
        }
    }
    // Like the board's clock probe before a live run: a clock off its setting refuses, and nothing fires.
    if (g_clock_fault_file && !unlink(g_clock_fault_file)) {
        g_measured_override = 18491000;
        logf_("SPIT_REFUSED bus clock measured %u Hz, set %u Hz", g_measured_override, bus_hz());
        return KL_STR_BUS_CLOCK_WRONG;
    }
    g_measured_override = 0;
    g_spitting = true;
    g_sent_columns = true;
    const uint64_t now = sim_clock();
    g_spit_end = now + ((uint64_t)columns * rq->period_us + (uint64_t)rq->warm_columns * rq->warm_period_us) *
                           (KL_CLOCK_FREQ / 1000000);
    run_begin(now, rq->warm_columns, (uint64_t)rq->warm_period_us * (KL_CLOCK_FREQ / 1000000) << 16, columns,
              (uint64_t)rq->period_us * (KL_CLOCK_FREQ / 1000000) << 16);
    g_spit_fault_at = 0;
    if (g_fault_file && !unlink(g_fault_file)) {
        // The fault comes after SIM_FAULT_COLUMNS columns: in the warm-up if there is one.
        const uint32_t period_us = rq->warm_columns ? rq->warm_period_us : rq->period_us;
        g_spit_fault_at = now + (uint64_t)SIM_FAULT_COLUMNS * period_us * (KL_CLOCK_FREQ / 1000000);
    }
    char extra[96] = "";
    int n = 0;
    if (rq->period_us != default_us) {
        n += snprintf(extra + n, sizeof(extra) - n, " period=%u", rq->period_us);
    }
    if (rq->warm_columns) {
        n += snprintf(extra + n, sizeof(extra) - n, " warm=%u/%u/%u", rq->warm_columns, rq->warm_words,
                      rq->warm_period_us);
    }
    if (rq->pattern == 4) {
        n += snprintf(extra + n, sizeof(extra) - n, " random=%u/%u/%u/%u-%u/%u", g_random.density, g_random.repeat,
                      g_random.colors, g_random.first, g_random.last, g_random.per_pulse);
    } else if (rq->pattern == 5) {
        n += snprintf(extra + n, sizeof(extra) - n, " bank=%u/%u/%u/%u", g_random.first, g_random.last,
                      g_random.colors, g_random.repeat);
    }
    if (g_gap) {
        snprintf(extra + n, sizeof(extra) - n, " gap=%u", g_gap);
    }
    logf_("SPIT columns=%u pattern=%u template=%u pulse=%u clock=%u%s", columns, rq->pattern, g_tpl, g_pulse, g_clock,
          extra);
    return 0;
}

// Like the board: the stock clock is the only one left, so setting it changes nothing and the others are refused.
static int app_set_clock(uint8_t clock)
{
    if (clock >= PRINTCART_CLOCK_COUNT) {
        return KL_STR_CLOCK_REFUSED;
    }
    if (clock != PRINTCART_CLOCK_STOCK) {
        logf_("CLOCK_REMOVED stock=%u (%s)", clock, printcart_clock_name((printcart_clock_t)clock));
        return KL_STR_CLOCK_REMOVED;
    }
    return pulse_too_long(g_pulse, clock) ? KL_STR_PULSE_TOO_LONG : 0;
}

static void app_run_result(kl_pd_run_t *run)
{
    run_update(sim_clock(), false);
    *run = g_run;
}

// Like the board: settings in range, and not during a spit test.
static int app_set_random(const kl_random_t *r)
{
    const printcart_random_t cfg = {r->density, r->repeat, r->colors, r->first, r->last, r->per_pulse};
    if (!printcart_random_valid(&cfg) || g_spitting) {
        return KL_STR_SPIT_RANDOM_REFUSED;
    }
    g_random = *r;
    return 0;
}

// Like the board: the 1-word pulse fits the period and the warm-up heater duty, and the burst lasts at most
// POLYDYE_WARM_MAX_MS; skipped (not refused) when it can't run.
static int app_prewarm(const kl_prewarm_t *rq)
{
    // Once per request, whatever becomes of it (queued, skipped, refused).
    logf_("PREWARM_REQUEST start=%" PRIu64 " columns=%u period=%u", rq->start, rq->columns, rq->period_us);
    uint16_t tpl[PRINTCART_TEMPLATE_MAX_LEN];
    const int len = printcart_template_build_warm(tpl, PRINTCART_TEMPLATE_MAX_LEN, (printcart_template_id_t)g_tpl,
                                                  KL_CONST_POLYDYE_PREWARM_WORDS);
    const uint32_t ns = printcart_pulse_ns(KL_CONST_POLYDYE_PREWARM_WORDS, bus_hz());
    if (!rq->columns || !rq->period_us || len <= 0 || ns > PRINTCART_WARM_MAX_NS ||
        !printcart_warm_duty_ok(ns, rq->period_us) || rq->period_us < printcart_min_period_us(len, bus_hz()) ||
        (uint64_t)rq->columns * rq->period_us > (uint64_t)KL_CONST_POLYDYE_WARM_MAX_MS * 1000) {
        return KL_STR_PREWARM_REFUSED;
    }
    const char *skip = !g_live                                    ? "live ink off"
                       : g_spitting                               ? "spit test running"
                       : g_queue_n - queued_passes() >= BURST_QUEUE ? "two bursts already queued"
                       : rq->start < g_last_end                   ? "a pass queued over its start"
                                                                  : NULL;
    const uint32_t seq = ++g_burst_seq;
    const uint64_t end = rq->start + (uint64_t)rq->columns * rq->period_us * (KL_CLOCK_FREQ / 1000000);
    g_burst = (kl_prewarm_state_t){.state = skip ? KL_BURST_SKIPPED : KL_BURST_QUEUED,
                                   .start = (uint32_t)rq->start,
                                   .end = (uint32_t)(skip ? rq->start : end)};
    if (skip) {
        logf_("PREWARM_SKIPPED %s", skip);
        return 0;
    }
    g_queue[g_queue_n++] = (sched_t){.start = rq->start, .warm_columns = rq->columns, .warm_period_us = rq->period_us,
                                     .seq = seq};
    g_last_end = rq->start;
    logf_("PREWARM_QUEUED start=%" PRIu64 " columns=%u period=%u", rq->start, rq->columns, rq->period_us);
    return 0;
}

static void app_prewarm_state(kl_prewarm_state_t *st)
{
    *st = g_burst;
    if (g_burst_running && g_running_seq == g_burst_seq) {
        st->columns = burst_fired(sim_clock());  // the columns fired so far
    }
}

static const kl_app_t g_app = {app_pass_info, app_schedule, app_cancel, app_set_mode, app_status,
                               app_shutdown, app_busy, app_powered, app_power_off, app_set_template,
                               app_set_pulse, app_set_level, app_spit, app_set_clock, app_run_result,
                               app_set_random, app_prewarm, app_prewarm_state, app_set_fire_gap};

// Like the board firmware: Klipper's reset puts everything back as after power-up, in place (the port stays open).
// The core calls this once the reset's block is acknowledged, and returns straight after.
static void sim_reboot(void)
{
    logf_("REBOOT");
    g_queue_n = 0;
    g_running = false;
    g_last_end = 0;
    g_boost = g_live = false;
    g_tpl = 4;  // the board doesn't keep the template, pulse or gap across a restart: back to stock's
    g_pulse = 6;
    g_gap = 0;
    g_level_line = KL_PD_LEVEL_NONE;
    g_spitting = false;
    g_sent_columns = false;  // no column measured since the restart
    g_passes = g_late_max = g_faults = 0;
    g_run = (kl_pd_run_t){.fault = KL_STR_NO_FAULT};
    g_progress.active = false;
    g_spit_fault_at = 0;
    g_random = (kl_random_t)SIM_RANDOM_STOCK;
    g_measured_override = 0;
    g_burst = (kl_prewarm_state_t){0};
    g_burst_seq = g_running_seq = 0;
    g_burst_running = false;
    kl_init(&g_port, &g_app);
}

static void run_passes(void)
{
    uint64_t now = sim_clock();
    if (g_level_line != KL_PD_LEVEL_NONE && now >= g_level_deadline) {
        level_off("timeout");
    }
    if (g_spitting && g_spit_fault_at && now >= g_spit_fault_at) {
        g_spitting = false;
        g_spit_fault_at = 0;
        g_faults++;
        run_update(now, true);
        g_run.columns = SIM_FAULT_COLUMNS;  // the one due at the fault time didn't go
        g_run.warm_left = g_progress.warm > SIM_FAULT_COLUMNS ? g_progress.warm - SIM_FAULT_COLUMNS : 0;
        g_run.underruns = 1;
        g_run.fault = KL_STR_FAULT_NOT_READY;
        logf_("SPIT_FAULT columns=%u warm_left=%u", g_run.columns, g_run.warm_left);
        kl_request_shutdown(KL_STR_FAULT_NOT_READY);
    }
    if (g_spitting && now >= g_spit_end) {
        g_spitting = false;
        run_update(g_spit_end, true);
        logf_("SPIT_END");
    }
    if (g_running && now >= g_run_end) {
        g_running = false;
        g_passes++;
        run_update(g_run_end, true);
        logf_("PASS_END");
    }
    if (g_burst_running && now >= g_burst_end) {
        burst_end(g_burst_end, false);
    }
    if (g_burst_running && g_queue_n && now + SIM_BURST_STOP_TICKS >= g_queue[0].start) {
        burst_end(now, true);  // makes way for what comes next
    }
    if (!g_running && !g_burst_running && g_queue_n && !g_queue[0].p && now >= g_queue[0].start) {
        sched_t s = g_queue[0];
        memmove(g_queue, g_queue + 1, sizeof(g_queue[0]) * (size_t)--g_queue_n);
        g_burst_period = (uint64_t)s.warm_period_us * (KL_CLOCK_FREQ / 1000000);
        uint64_t columns = s.warm_columns;
        if (g_queue_n) {
            const int64_t room = (int64_t)(g_queue[0].start - now) - SIM_BURST_STOP_TICKS;
            const uint64_t fit = room > 0 ? (uint64_t)room / g_burst_period : 0;
            columns = fit < columns ? fit : columns;
        }
        const bool latest = s.seq == g_burst_seq;
        if (latest) {
            g_burst = (kl_prewarm_state_t){.state = KL_BURST_SKIPPED, .start = (uint32_t)now, .end = (uint32_t)now};
        }
        if (!g_live || !columns) {
            logf_("PREWARM_SKIPPED %s", !g_live ? "live ink off" : "a pass comes first");
        } else {
            g_burst_running = true;
            g_running_seq = s.seq;
            g_burst_start = now;
            g_burst_columns = (uint32_t)columns;
            g_burst_end = now + columns * g_burst_period;
            if (latest) {
                g_burst.state = KL_BURST_FIRING;
                g_burst.end = (uint32_t)g_burst_end;
            }
            g_sent_columns = true;
            logf_("PREWARM_START sched=%" PRIu64 " actual=%" PRIu64 " columns=%u period=%u words=%u", s.start, now,
                  g_burst_columns, s.warm_period_us, (unsigned)KL_CONST_POLYDYE_PREWARM_WORDS);
        }
    }
    if (!g_running && !g_burst_running && g_queue_n && g_queue[0].p && now >= g_queue[0].start) {
        sched_t s = g_queue[0];
        memmove(g_queue, g_queue + 1, sizeof(g_queue[0]) * (size_t)--g_queue_n);
        uint32_t late = (uint32_t)(now - s.start);
        if (late > g_late_max) {
            g_late_max = late;
        }
        g_running = true;
        g_sent_columns = true;
        g_run_end = pass_end(s.start, s.period, s.frac, s.p->columns);
        run_begin(s.start, 0, 0, s.p->columns, ((uint64_t)s.period << 16) | s.frac);
        char gap[16] = "";
        if (g_gap) {
            snprintf(gap, sizeof(gap), " gap=%u", g_gap);
        }
        logf_("PASS_START layer=%u pass=%u sched=%" PRIu64 " actual=%" PRIu64
              " live=%d template=%u pulse=%u clock=%u%s",
              s.p->layer, s.p->pass, s.start, now, g_live, g_tpl, g_pulse, g_clock, gap);
    }
}

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <pty-symlink> [--pass L:P:COLUMNS:CART]... [--log FILE] [--level-timeout S]\n",
                argv[0]);
        return 2;
    }
    const char *link = argv[1];
    g_power_on = sim_clock();
    g_log = stderr;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--pass") && i + 1 < argc && g_store_n < MAX_PASSES) {
            unsigned l, p, c, k;
            if (sscanf(argv[++i], "%u:%u:%u:%u", &l, &p, &c, &k) != 4) {
                fprintf(stderr, "bad --pass %s\n", argv[i]);
                return 2;
            }
            g_store[g_store_n++] = (sim_pass_t){(uint16_t)l, (uint16_t)p, (uint16_t)c, (uint8_t)k};
        } else if (!strcmp(argv[i], "--level-timeout") && i + 1 < argc) {
            g_level_timeout_s = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if (!strcmp(argv[i], "--fault-file") && i + 1 < argc) {
            g_fault_file = argv[++i];
        } else if (!strcmp(argv[i], "--clock-fault-file") && i + 1 < argc) {
            g_clock_fault_file = argv[++i];
        } else if (!strcmp(argv[i], "--noise") && i + 1 < argc) {
            g_noise_permille = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if (!strcmp(argv[i], "--noise-seed") && i + 1 < argc) {
            g_noise_rng = (uint32_t)strtoul(argv[++i], NULL, 10) | 1u;
        } else if (!strcmp(argv[i], "--log") && i + 1 < argc) {
            g_log = fopen(argv[++i], "w");
            if (!g_log) {
                perror("log");
                return 1;
            }
        } else {
            fprintf(stderr, "unknown argument %s\n", argv[i]);
            return 2;
        }
    }

    g_master = posix_openpt(O_RDWR | O_NOCTTY);
    if (g_master < 0 || grantpt(g_master) || unlockpt(g_master)) {
        perror("pty");
        return 1;
    }
    const char *slave_name = ptsname(g_master);
    int slave = open(slave_name, O_RDWR | O_NOCTTY);  // kept open so reads don't fail while klippy reconnects
    struct termios t;
    tcgetattr(slave, &t);
    cfmakeraw(&t);
    tcsetattr(slave, TCSANOW, &t);
    fcntl(g_master, F_SETFL, fcntl(g_master, F_GETFL) | O_NONBLOCK);
    unlink(link);
    if (symlink(slave_name, link)) {
        perror("symlink");
        return 1;
    }
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);

    kl_init(&g_port, &g_app);
    logf_("READY %s -> %s", link, slave_name);
    while (!g_stop) {
        struct pollfd pfd = {.fd = g_master, .events = POLLIN};
        int r = poll(&pfd, 1, 1);
        if (r > 0 && (pfd.revents & POLLIN)) {
            uint8_t buf[512];
            ssize_t n = read(g_master, buf, sizeof(buf));
            if (n > 0) {
                size_t len = g_noise_permille ? add_noise(buf, (size_t)n, &g_noise_in_drop, &g_noise_in_flip)
                                              : (size_t)n;
                kl_receive(buf, len);
            }
        }
        if (g_noise_permille) {
            static uint64_t last_log, last_total;
            uint64_t total = g_noise_in_drop + g_noise_in_flip + g_noise_out_drop + g_noise_out_flip;
            if (total != last_total && sim_clock() - last_log > KL_CLOCK_FREQ) {
                logf_("NOISE in drop=%llu flip=%llu out drop=%llu flip=%llu", (unsigned long long)g_noise_in_drop,
                      (unsigned long long)g_noise_in_flip, (unsigned long long)g_noise_out_drop,
                      (unsigned long long)g_noise_out_flip);
                last_log = sim_clock();
                last_total = total;
            }
        }
        kl_poll();
        run_passes();
    }
    unlink(link);
    close(slave);
    return 0;
}
