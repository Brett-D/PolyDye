// This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).
#include "klipper_link.h"

#include <stdio.h>
#include <string.h>
#include "board.h"
#include "boot_info.h"
#include "cart_cmds.h"
#include "cart_level.h"
#include "data_port.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "klipperlink.h"
#include "passstore.h"
#include "pdclock.h"
#include "printcart_bus.h"
#include "printcart_patterns.h"
#include "printcart_player.h"
#include "usbdev.h"

static const char *TAG = "klipper";

#define QUEUE_LEN      8  // passes; bursts have BURST_QUEUE slots of their own, so they never take a pass's
#define BURST_QUEUE    2
#define PREPARE_TICKS  (50 * (PDCLOCK_HZ / 1000))  // hand a pass to the player this long before it starts
#define MIN_PREP_TICKS (2 * (PDCLOCK_HZ / 1000))   // the player needs this long to prefill its first columns

typedef struct {
    uint64_t start;
    uint32_t period;
    uint16_t frac;
    const passstore_pass_t *pass;  // NULL: a prewarm burst
    uint16_t warm_columns;         // a burst's columns and their period
    uint16_t warm_period_us;
    uint32_t seq;                  // a burst's request number (s_burst_seq)
} sched_t;

// Scheduler state. Only touched by the Klipper task, except s_active/s_active_idx, which the player task reads
// through column_source() while a run started by this task is in progress.
static sched_t s_queue[QUEUE_LEN + BURST_QUEUE];
static int s_queue_n;
static const passstore_pass_t *s_active;
static uint32_t s_active_idx;
static uint64_t s_active_end;
static uint64_t s_last_end;
static uint32_t s_passes, s_faults, s_late_max;
static bool s_live;
static bool s_mode_pending, s_pending_boost, s_pending_live;
static const char *s_last_fault;
// Spit test (polydye_spit): a free run of one repeated column (every nozzle), or of the stock or random pattern's
// columns. s_spit_left and s_spit_index are counted by the player's task once it has started.
static bool s_spitting;
static volatile uint32_t s_spit_left;
static uint8_t s_spit_pattern;
static uint32_t s_spit_index;
static uint8_t s_spit_column[PRINTCART_NOZDATA_SZ];
// polydye_spit's pattern numbers; mid (positions 14-90) and sparse were removed (KL_STR_SPIT_PATTERN_REMOVED).
enum { SPIT_ALL, SPIT_MID_REMOVED, SPIT_SPARSE_REMOVED, SPIT_STOCK, SPIT_RANDOM, SPIT_PAIR };
_Static_assert(SPIT_PAIR + 1 == KL_CONST_POLYDYE_SPIT_PATTERNS, "POLYDYE_SPIT_PATTERNS");
static const char *const SPIT_PATTERN_NAMES[] = {"all-nozzle", "removed", "removed",
                                                 "stock (random 24.9 % of positions 14-85, each column twice)",
                                                 "random (polydye_set_spit_random)",
                                                 "bank test (polydye_set_spit_random's first and last in turn)"};
// The random pattern's settings (polydye_set_spit_random): the stock pattern's until Klipper sets others or resets.
// Changed only while no spit test runs; the player's task reads it during one.
static printcart_random_plan_t s_random_plan;
// Prewarm bursts (polydye_prewarm): warm-up-only runs of the spit machinery, queued like passes, whose pulse is fixed
// at POLYDYE_PREWARM_WORDS: 1 word (0.35 us) left no mark even on a hot head, 2 words did, and a burst fires wherever
// the cartridge is during the plastic moves, over the glass bed too. A running burst is s_spitting with s_burst_running
// set; it makes way for everything: a pass or burst coming up in the queue (STOP_TICKS before it's handed over), a spit
// test, live ink going off, a cancel. Its pulse never comes from the host.
#define PREWARM_WORDS KL_CONST_POLYDYE_PREWARM_WORDS
_Static_assert(KL_CONST_POLYDYE_PREWARM_WORDS == 1, "a prewarm burst's pulse is 1 word: 2 ejected ink");
#define STOP_TICKS (20 * (PDCLOCK_HZ / 1000))  // time to stop a burst before the next run is handed over
#define BURST_SPIT_PERIOD_US (1000000 / KL_CONST_POLYDYE_SPIT_HZ)  // a burst has no spit columns: any valid period
static bool s_burst_running;
static bool s_burst_cut;
// polydye_prewarm_state reports the last burst asked for: s_burst is its record, s_burst_seq its request number, and
// only that request's start, end or skip changes it (an earlier burst still firing doesn't).
static kl_prewarm_state_t s_burst;
static uint32_t s_burst_seq, s_running_seq;

static void random_reset(void)
{
    const printcart_random_t stock = PRINTCART_RANDOM_STOCK;
    printcart_random_plan(&s_random_plan, &stock);
}

// ==== Platform port for the protocol core ====

static void port_write(const uint8_t *data, size_t len)
{
    usbdev_write(USBDEV_PORT_KLIPPER, data, len, pdMS_TO_TICKS(20));
}

// The scheduler's counters and leftovers, as after power-up. The pass store is kept: its passes come over the data
// port, which a Klipper reset doesn't touch (restarting the Klipper service never cleared them either).
static void soft_reset_state(void)
{
    s_passes = s_faults = s_late_max = 0;
    s_last_fault = NULL;
    s_last_end = 0;
    s_mode_pending = false;
    s_spit_left = 0;
    s_spit_pattern = SPIT_ALL;
    s_spit_index = 0;
    s_burst = (kl_prewarm_state_t){0};
    s_burst_seq = s_running_seq = 0;
    random_reset();
}

// Klipper's `reset` (FIRMWARE_RESTART, and klippy's automatic restart when the board's configuration no longer matches,
// e.g. after an add-on update): back to the state after power-up without leaving USB. A Raspberry Pi 3 has frozen
// when the board dropped off USB and came back (the Pi's dwc_otg USB driver), so only a firmware update or a stuck
// cartridge driver restarts the chip. The core has already run app_shutdown(): nothing queued or printing, output
// stopped, boost and live output off.
static void port_reboot(void)
{
    esp_err_t err = printcart_player_reset();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "reset requested by Klipper: cartridge driver busy (%s), restarting the board", esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(20));  // let the ack go out
        usbdev_detach_and_restart(pdMS_TO_TICKS(500));
    }
    soft_reset_state();
    kl_init(kl_port(), kl_app());
    ESP_LOGW(TAG, "reset by Klipper: back to the power-up state, still on USB");
}

static const kl_port_t s_port = {pdclock_now, port_write, port_reboot};

// ==== Scheduler ====

static uint8_t current_cart(void)
{
    printcart_player_config_t cfg;
    printcart_player_get_config(&cfg);
    return (cfg.tpl == PRINTCART_TPL_BLACK_A || cfg.tpl == PRINTCART_TPL_BLACK_B) ? PASSSTORE_CART_BLACK
                                                                                   : PASSSTORE_CART_COLOR;
}

static uint64_t pass_end(uint64_t start, uint32_t period, uint16_t frac, uint16_t columns)
{
    return start + (((((uint64_t)period << 16) | frac) * columns) >> 16);
}

static bool column_source(uint8_t *noz, void *ctx)
{
    const passstore_pass_t *p = s_active;
    if (!p || s_active_idx >= p->columns) {
        return false;
    }
    memcpy(noz, p->data + (size_t)s_active_idx * PRINTCART_NOZDATA_SZ, PRINTCART_NOZDATA_SZ);
    s_active_idx++;
    return true;
}

// Output for Klipper passes: live ink or a dry run with the bus running and F3/F5 held LOW. Only an explicit
// enable (apply_mode) arms the player; re-applying the output before a pass must not undo a `cart disarm`.
static esp_err_t apply_output(bool live, bool arm)
{
    printcart_player_config_t cfg;
    printcart_player_get_config(&cfg);
    printcart_output_t want = live ? PRINTCART_OUT_LIVE : PRINTCART_OUT_NOFIRE;
    if (cfg.output != want) {
        ESP_RETURN_ON_ERROR(printcart_player_set(PRINTCART_CFG_OUTPUT, want), TAG, "output");
    }
    if (live && arm) {
        printcart_player_arm_persistent();
    }
    return ESP_OK;
}

static bool player_idle(void)
{
    return !s_active && printcart_player_wait(0);
}

static bool spit_source(uint8_t *noz, void *ctx)
{
    if (!s_spit_left) {
        return false;
    }
    s_spit_left--;
    if (s_spit_pattern == SPIT_STOCK) {
        printcart_pattern_stock(noz, s_spit_index++);
    } else if (s_spit_pattern == SPIT_RANDOM) {
        printcart_pattern_random(noz, s_spit_index++, &s_random_plan);
    } else if (s_spit_pattern == SPIT_PAIR) {
        printcart_pattern_pair(noz, s_spit_index++, &s_random_plan);
    } else {
        memcpy(noz, s_spit_column, PRINTCART_NOZDATA_SZ);
    }
    return true;
}

// The Klipper shutdown reason for a cartridge driver fault.
static uint16_t fault_reason(printcart_fault_t fault)
{
    switch (fault) {
    case PRINTCART_FAULT_NOT_READY: return KL_STR_FAULT_NOT_READY;
    case PRINTCART_FAULT_BUS_BUSY: return KL_STR_FAULT_BUS_BUSY;
    case PRINTCART_FAULT_BUS_STUCK: return KL_STR_FAULT_BUS_STUCK;
    case PRINTCART_FAULT_DISARMED: return KL_STR_FAULT_DISARMED;
    case PRINTCART_FAULT_LATE: return KL_STR_FAULT_LATE;
    case PRINTCART_FAULT_CHECK: return KL_STR_FAULT_CHECK;
    case PRINTCART_FAULT_DMA: return KL_STR_FAULT_DMA;
    case PRINTCART_FAULT_ATTACH: return KL_STR_FAULT_ATTACH;
    case PRINTCART_FAULT_CLOCK: return KL_STR_FAULT_CLOCK;
    default: return KL_STR_PLAYER_FAULT;
    }
}

static void finish_spit(void)
{
    printcart_player_status_t st;
    printcart_player_get_status(&st);
    s_spitting = false;
    const bool burst = s_burst_running;
    s_burst_running = false;
    if (burst && s_running_seq == s_burst_seq) {
        s_burst.columns = st.columns_sent;
        s_burst.state = s_burst_cut ? KL_BURST_CUT : KL_BURST_DONE;
        if (s_burst_cut) {
            s_burst.end = (uint32_t)pdclock_now();
        }
    }
    if (st.last_fault) {
        s_faults++;
        s_last_fault = st.last_fault;
        ESP_LOGE(TAG, "spit test failed: %s (%lu columns, %lu warm-up columns not sent)", st.last_fault,
                 (unsigned long)st.columns_sent, (unsigned long)st.warm_left);
        kl_request_shutdown(fault_reason(st.fault));
    } else if (burst) {
        ESP_LOGI(TAG, "prewarm burst %s: %lu columns", s_burst_cut ? "made way" : "done",
                 (unsigned long)st.columns_sent);
    } else {
        ESP_LOGW(TAG, "spit test done: %lu columns, %lu underruns, %lu overruns, slowest column preparation %lu us",
                 (unsigned long)st.columns_sent, (unsigned long)st.underruns, (unsigned long)st.overruns,
                 (unsigned long)(st.fill_max_ticks / (PDCLOCK_HZ / 1000000)));
    }
}

static int apply_mode(bool boost, bool live)
{
    if (!boost || live) {
        cart_level_off();  // a signal check needs the boost on and live output off
    }
    board_boost_set(boost);
    if (apply_output(live, true) != ESP_OK) {
        return KL_STR_LIVE_REFUSED;
    }
    if (!live) {
        printcart_player_disarm();
    }
    s_live = live;
    ESP_LOGI(TAG, "boost %s, %s", boost ? "on" : "off", live ? "LIVE ink" : "dry run");
    return 0;
}

// Passes queued (not bursts).
static int queued_passes(void)
{
    int n = 0;
    for (int i = 0; i < s_queue_n; i++) {
        n += s_queue[i].pass != NULL;
    }
    return n;
}

// Where a new pass may start: after the pass printing and every pass and burst queued.
static void recompute_last_end(void)
{
    uint64_t end = s_active ? s_active_end : 0;
    for (int i = 0; i < s_queue_n; i++) {
        const sched_t *q = &s_queue[i];
        const uint64_t e = q->pass ? pass_end(q->start, q->period, q->frac, q->pass->columns) : q->start;
        if (e > end) {
            end = e;
        }
    }
    s_last_end = end;
}

// Applies a mode change that waited for the player, once it's idle. 0, or a KL_STR_* shutdown reason.
static int apply_pending_mode(void)
{
    if (!s_mode_pending || !player_idle()) {
        return 0;
    }
    s_mode_pending = false;
    return apply_mode(s_pending_boost, s_pending_live);
}

static void release_queue(void)
{
    for (int i = 0; i < s_queue_n; i++) {
        passstore_release(s_queue[i].pass, false);
    }
    s_queue_n = 0;
    if (s_burst.state == KL_BURST_QUEUED) {
        s_burst.state = KL_BURST_SKIPPED;
    }
}

// Ends a running burst now (a spit test isn't touched).
static void burst_stop(void)
{
    if (s_spitting && s_burst_running) {
        s_burst_cut = true;
        printcart_player_stop();
        finish_spit();
    }
}

// Ends a running burst and drops queued ones: for a spit test, live ink going off, the boost or power going off.
static void bursts_drop(void)
{
    burst_stop();
    int n = 0;
    for (int i = 0; i < s_queue_n; i++) {
        if (s_queue[i].pass) {
            s_queue[n++] = s_queue[i];
        }
    }
    if (n != s_queue_n) {
        if (s_burst.state == KL_BURST_QUEUED) {
            s_burst.state = KL_BURST_SKIPPED;
        }
        s_queue_n = n;
        recompute_last_end();  // a dropped burst no longer holds passes back
    }
}

// Starts a burst that has come up in the queue, cut to end before whatever is queued after it; skipped (with the
// reason logged) if it can't run.
static void start_burst(const sched_t *w)
{
    const uint64_t now = pdclock_now();
    // A few ms from now and after the boost's settle time, like a spit test.
    int64_t wait_us = board_boost_on_since_us() + BOARD_BOOST_SETTLE_US + 2000 - esp_timer_get_time();
    if (wait_us < 3000) {
        wait_us = 3000;
    }
    const uint64_t earliest = now + (uint64_t)wait_us * (PDCLOCK_HZ / 1000000);
    const uint64_t start = w->start > earliest ? w->start : earliest;
    const uint64_t period = (uint64_t)w->warm_period_us * (PDCLOCK_HZ / 1000000);
    uint32_t columns = w->warm_columns;
    if (s_queue_n) {
        const int64_t room = (int64_t)(s_queue[0].start - start) - PREPARE_TICKS - STOP_TICKS;
        const uint64_t fit = room > 0 ? (uint64_t)room / period : 0;
        if (fit < columns) {
            columns = (uint32_t)fit;
        }
    }
    // The record follows this burst only if it's still the last one asked for.
    const bool latest = w->seq == s_burst_seq;
    if (latest) {
        s_burst = (kl_prewarm_state_t){.state = KL_BURST_SKIPPED, .start = (uint32_t)start, .end = (uint32_t)start};
    }
    const char *skip = NULL;
    esp_err_t err = ESP_OK;
    if (!s_live || !printcart_player_is_armed() || !board_boost_get()) {
        skip = "live ink off";
    } else if (!columns) {
        skip = "a pass comes first";
    } else if (apply_output(true, false) != ESP_OK) {
        skip = "live output refused";
    } else {
        s_spit_left = 0;  // no spit columns after the warm-up
        const printcart_spit_opts_t opts = {
            .warm_columns = columns,
            .warm_words = PREWARM_WORDS,
            .warm_period_ticks = (uint32_t)period,
        };
        err = printcart_player_start_spit(spit_source, NULL, start, BURST_SPIT_PERIOD_US * (PDCLOCK_HZ / 1000000),
                                          &opts);
        if (err != ESP_OK) {
            skip = esp_err_to_name(err);
        }
    }
    if (skip) {
        ESP_LOGW(TAG, "prewarm burst skipped: %s", skip);
        return;
    }
    s_spitting = s_burst_running = true;
    s_burst_cut = false;
    s_running_seq = w->seq;
    if (latest) {
        s_burst.state = KL_BURST_FIRING;
        s_burst.end = (uint32_t)(start + columns * period);
    }
    ESP_LOGI(TAG, "prewarm burst: %lu columns every %u us", (unsigned long)columns, w->warm_period_us);
}

static void finish_active(void)
{
    printcart_player_status_t st;
    printcart_player_get_status(&st);
    if (st.late_max_ticks > s_late_max) {
        s_late_max = st.late_max_ticks;
    }
    bool ok = st.last_fault == NULL && st.columns_sent == s_active->columns;
    if (ok) {
        s_passes++;
    } else {
        s_faults++;
        s_last_fault = st.last_fault ? st.last_fault : "pass ended early";
        ESP_LOGE(TAG, "layer %u pass %u failed: %s (%lu/%u columns)", s_active->layer, s_active->pass, s_last_fault,
                 (unsigned long)st.columns_sent, s_active->columns);
        kl_request_shutdown(st.last_fault ? fault_reason(st.fault) : KL_STR_PLAYER_FAULT);
    }
    passstore_release(s_active, ok);
    s_active = NULL;
}

static void sched_poll(void)
{
    if (s_active && printcart_player_wait(0)) {
        finish_active();
    }
    if (s_spitting && printcart_player_wait(0)) {
        finish_spit();
    }
    // A burst makes way, in time, for whatever comes next in the queue.
    if (s_burst_running && s_queue_n && (int64_t)(s_queue[0].start - pdclock_now()) <= PREPARE_TICKS + STOP_TICKS) {
        burst_stop();
    }
    const int mode_err = apply_pending_mode();
    if (mode_err) {
        kl_request_shutdown((uint16_t)mode_err);
    }
    if (s_active || s_spitting || !s_queue_n || s_mode_pending || kl_is_shutdown()) {
        return;
    }
    sched_t head = s_queue[0];
    int64_t lead = (int64_t)(head.start - pdclock_now());
    if (lead > PREPARE_TICKS) {
        return;
    }
    memmove(s_queue, s_queue + 1, sizeof(s_queue[0]) * (size_t)--s_queue_n);
    if (!head.pass) {
        start_burst(&head);
        return;
    }
    if (lead < MIN_PREP_TICKS) {
        passstore_release(head.pass, false);
        kl_request_shutdown(KL_STR_PASS_NOT_READY);
        return;
    }
    if (apply_output(s_live, false) != ESP_OK) {
        passstore_release(head.pass, false);
        kl_request_shutdown(KL_STR_LIVE_REFUSED);
        return;
    }
    // Checked again here: the cartridge type can change on the console after the pass was queued.
    if (head.pass->cart != current_cart()) {
        passstore_release(head.pass, false);
        kl_request_shutdown(KL_STR_CART_MISMATCH);
        return;
    }
    s_active = head.pass;
    s_active_idx = 0;
    s_active_end = pass_end(head.start, head.period, head.frac, head.pass->columns);
    esp_err_t err = printcart_player_start_at(column_source, NULL, head.start, head.period, head.frac);
    if (err != ESP_OK) {
        passstore_release(s_active, false);
        s_active = NULL;
        kl_request_shutdown(err == ESP_ERR_NOT_FINISHED       ? KL_STR_BOOST_SETTLING
                            : err == ESP_ERR_INVALID_SIZE     ? KL_STR_PULSE_TOO_LONG
                            : err == ESP_ERR_INVALID_RESPONSE ? KL_STR_BUS_CLOCK_WRONG
                            : s_live                          ? KL_STR_LIVE_REFUSED
                                                              : KL_STR_PLAYER_FAULT);
    }
}

// ==== Application hooks for the protocol core ====

static bool app_pass_info(uint16_t layer, uint16_t pass, uint16_t *columns, uint8_t *cart)
{
    return passstore_info(layer, pass, columns, cart);
}

// Reserved by the data port for a firmware update or a reboot: no passes are accepted meanwhile. The mutex makes
// "idle, so reserve" and "not reserved, so queue" atomic with each other.
static SemaphoreHandle_t s_maint_mutex;
static StaticSemaphore_t s_maint_buf;
static bool s_maint;

static int schedule_locked(uint64_t start, uint32_t period, uint16_t frac, uint16_t layer, uint16_t pass)
{
    if (s_maint) {
        return KL_STR_UPDATING;  // flash writes would stall the column timing, or the board is about to restart
    }
    if (s_spitting && !s_burst_running) {
        return KL_STR_SPIT_RUNNING;
    }
    if (queued_passes() >= QUEUE_LEN) {
        return KL_STR_PASS_QUEUE_FULL;
    }
    if (start < s_last_end) {
        return KL_STR_PASS_ORDER;
    }
    if (period < printcart_player_min_period_ticks()) {
        return KL_STR_PASS_PERIOD;
    }
    const passstore_pass_t *p = passstore_acquire(layer, pass);
    if (!p) {
        return KL_STR_PASS_MISSING;
    }
    if (p->cart != current_cart()) {
        passstore_release(p, false);
        return KL_STR_CART_MISMATCH;
    }
    s_queue[s_queue_n++] = (sched_t){.start = start, .period = period, .frac = frac, .pass = p};
    s_last_end = pass_end(start, period, frac, p->columns);
    cart_level_off();  // printing ends a signal check; the bus needs every line LOW before it attaches
    return 0;
}

static int app_schedule(uint64_t start, uint32_t period, uint16_t frac, uint16_t layer, uint16_t pass)
{
    xSemaphoreTake(s_maint_mutex, portMAX_DELAY);
    int err = schedule_locked(start, period, frac, layer, pass);
    xSemaphoreGive(s_maint_mutex);
    return err;
}

static void app_cancel(void)
{
    release_queue();
    s_last_end = s_active ? s_active_end : 0;
    if (s_spitting) {
        s_burst_cut = s_burst_running;
        printcart_player_stop();  // sched_poll() then finishes it
    }
}

static int app_set_mode(bool boost, bool live)
{
    if (live && (!boost || !printcart_player_ready())) {
        return KL_STR_LIVE_REFUSED;
    }
    if (!live) {
        bursts_drop();  // a burst needs live ink: it ends at once
    }
    if (player_idle()) {
        s_mode_pending = false;  // this request is newer than any still waiting for the player
        return apply_mode(boost, live);
    }
    // A pass is printing: switch between passes.
    s_mode_pending = true;
    s_pending_boost = boost;
    s_pending_live = live;
    return 0;
}

static void app_status(kl_pd_status_t *st)
{
    // Report live only while the player is still armed: a `cart disarm` on the console revokes it.
    bool live = s_live && printcart_player_is_armed();
    // A burst isn't reported as running or queued: it makes way for anything, so nothing needs to wait for it.
    st->flags = (uint8_t)((board_boost_get() ? KL_PD_FLAG_BOOST : 0) | (live ? KL_PD_FLAG_LIVE : 0) |
                          (s_active || (s_spitting && !s_burst_running) ? KL_PD_FLAG_RUNNING : 0));
    st->queued = (uint8_t)queued_passes();
    st->passes = s_passes;
    st->late_max = s_late_max;
    st->faults = s_faults;
    passstore_stats(&st->store_count, &st->store_free);
    printcart_player_config_t cfg;
    printcart_player_get_config(&cfg);
    st->tpl = (uint8_t)cfg.tpl;
    st->pulse = (uint8_t)cfg.fire_words;
    st->fire_gap = (uint8_t)cfg.fire_gap;
    boot_info_t boot;
    boot_info_get(&boot);
    st->reset_reason = boot.reason;
    st->uptime_s = boot.uptime_s;
    st->boots = boot.boots;
    st->prev_uptime_s = boot.prev_uptime_s;
    st->usb_detaches = usbdev_detach_count();
    st->port_closes = usbdev_close_count(USBDEV_PORT_KLIPPER);
    st->bus_clock = (uint8_t)cfg.clock;
    st->bus_hz = printcart_clock_hz(cfg.clock);
    printcart_player_status_t ps;
    printcart_player_get_status(&ps);
    st->measured_hz = ps.measured_hz;
    cart_level_state_t lv;
    cart_level_get(&lv);
    if (lv.bus_bit >= 0) {
        static const uint8_t states[] = {KL_PD_LEVEL_LOW, KL_PD_LEVEL_HIGH, KL_PD_LEVEL_SLOW};
        st->flags |= KL_PD_FLAG_LEVEL;
        st->level_line = (uint8_t)lv.bus_bit;
        st->level_state = states[lv.mode];
        st->level_remaining = (uint16_t)lv.remaining_s;
    } else {
        st->level_line = KL_PD_LEVEL_NONE;
        st->level_state = KL_PD_LEVEL_OFF;
        st->level_remaining = 0;
    }
}

static void power_down(void)
{
    bursts_drop();
    cart_level_off();
    s_mode_pending = false;
    printcart_player_disarm();
    apply_output(false, false);
    board_boost_set(false);
    s_live = false;
}

static void app_shutdown(void)
{
    release_queue();
    s_last_end = 0;
    printcart_player_stop();
    if (s_burst_running && s_running_seq == s_burst_seq) {
        printcart_player_status_t ps;
        printcart_player_get_status(&ps);  // the stopped run's
        s_burst.columns = ps.columns_sent;
        s_burst.state = KL_BURST_CUT;
        s_burst.end = (uint32_t)pdclock_now();
    }
    s_spitting = s_burst_running = false;
    if (s_active) {
        passstore_release(s_active, false);
        s_active = NULL;
    }
    power_down();
    ESP_LOGE(TAG, "shutdown: %s", kl_reason_str(kl_shutdown_reason()));
}

// Passes queued or printing, or a spit test running: a burst doesn't count (it makes way for everything, and a host
// going quiet just powers it down).
static bool app_busy(void)
{
    return queued_passes() > 0 || s_active != NULL || (s_spitting && !s_burst_running);
}

static bool app_powered(void)
{
    return board_boost_get() || s_live;
}

// The add-on keeps the boost on between tests, with live output off, the way the stock firmware keeps it on from boot.
// Left like that and unused, it goes off after POLYDYE_BOOST_IDLE_S; a shutdown or the host going away turns it off
// at once (app_shutdown(), app_power_off()).
static void boost_idle_poll(void)
{
    static int64_t idle_since;
    const int64_t now = esp_timer_get_time();
    cart_level_state_t lv;
    cart_level_get(&lv);
    if (!board_boost_get() || s_live || app_busy() || !player_idle() || lv.bus_bit >= 0) {
        idle_since = now;
    } else if (now - idle_since > (int64_t)KL_CONST_POLYDYE_BOOST_IDLE_S * 1000000) {
        ESP_LOGW(TAG, "boost on and unused for %d s: boost off", (int)KL_CONST_POLYDYE_BOOST_IDLE_S);
        power_down();
        idle_since = now;
    }
}

bool klipper_link_reserve(void)
{
    xSemaphoreTake(s_maint_mutex, portMAX_DELAY);
    bool ok = !s_maint && !app_busy() && !app_powered();
    if (ok) {
        s_maint = true;
    }
    xSemaphoreGive(s_maint_mutex);
    return ok;
}

void klipper_link_halt_for_restart(void)
{
    // The Klipper task shuts the link down (queue released, nothing starts any more); a run started on the console is
    // stopped here. Disarming first ends live firing before the next column.
    kl_request_shutdown(KL_STR_BOARD_RESTART);
    printcart_player_disarm();
    board_boost_set(false);
    cart_level_off();
    printcart_player_stop();
}

void klipper_link_release(void)
{
    xSemaphoreTake(s_maint_mutex, portMAX_DELAY);
    s_maint = false;
    xSemaphoreGive(s_maint_mutex);
}

static void app_power_off(void)
{
    ESP_LOGW(TAG, "host went quiet: boost and live output off");
    power_down();
}

// Changing the template, the fire pulse or the fire gap rebuilds the waveform and disarms the player, so it is only
// allowed while nothing is queued or printing, live output is off, and no firmware update holds the board; the boost
// may be on (the add-on keeps it on between tests, as the stock firmware keeps it on from boot). Setting the value the
// player already uses is always accepted: the add-on re-sends them on every Klipper connect.
// The pulse and the clock are checked against the live pulse limit in the same locked step that changes them, so a
// console change in between can't slip an over-limit combination through.
static int app_set_cart(printcart_config_field_t field, int value, int current, int refused)
{
    const bool limited = field == PRINTCART_CFG_FIRE_WORDS || field == PRINTCART_CFG_CLOCK;
    xSemaphoreTake(s_maint_mutex, portMAX_DELAY);
    int err = 0;
    if (value == current) {
        // Nothing to change, but an unchanged pulse or clock is still only accepted within the limit (the console may
        // have set an over-limit combination for its diagnostics).
        if (limited && printcart_player_check_limit() != ESP_OK) {
            err = KL_STR_PULSE_TOO_LONG;
        }
    } else if (s_maint || app_busy() || s_live) {
        err = refused;
    } else {
        esp_err_t e = limited ? printcart_player_set_limited(field, (uint32_t)value)
                              : printcart_player_set(field, (uint32_t)value);
        if (e == ESP_ERR_INVALID_SIZE) {
            err = KL_STR_PULSE_TOO_LONG;
        } else if (e != ESP_OK) {
            err = refused;
        }
    }
    xSemaphoreGive(s_maint_mutex);
    return err;
}

static int app_set_template(uint8_t tpl)
{
    if (tpl >= PRINTCART_TEMPLATE_COUNT) {
        return KL_STR_TEMPLATE_REFUSED;
    }
    if (!printcart_template_selectable((printcart_template_id_t)tpl)) {
        return KL_STR_TEMPLATE_REMOVED;
    }
    printcart_player_config_t cfg;
    printcart_player_get_config(&cfg);
    int err = app_set_cart(PRINTCART_CFG_TEMPLATE, tpl, cfg.tpl, KL_STR_TEMPLATE_REFUSED);
    if (!err && cfg.tpl != tpl) {
        ESP_LOGI(TAG, "cartridge template set to %s by Klipper", printcart_templates[tpl].name);
    }
    return err;
}

_Static_assert(KL_CONST_POLYDYE_PULSE_MIN == PRINTCART_MIN_FIRE_WORDS &&
               KL_CONST_POLYDYE_PULSE_MAX <= PRINTCART_MAX_FIRE_WORDS, "polydye_set_pulse range");
_Static_assert(KL_CONST_POLYDYE_BUS_HZ == PRINTCART_BUS_HZ_DEFAULT, "POLYDYE_BUS_HZ");
_Static_assert(KL_CONST_POLYDYE_PULSE_MAX_NS == PRINTCART_MAX_FIRE_NS, "POLYDYE_PULSE_MAX_NS");
_Static_assert(KL_CONST_POLYDYE_WARM_MAX_NS == PRINTCART_WARM_MAX_NS &&
                   KL_CONST_POLYDYE_WARM_MAX_WORDS == PRINTCART_WARM_MAX_WORDS &&
                   KL_CONST_POLYDYE_WARM_MAX_DUTY_PPM == PRINTCART_WARM_MAX_DUTY_PPM,
               "POLYDYE_WARM_MAX_NS");
_Static_assert(PRINTCART_RANDOM_FULL <= UINT16_MAX && PRINTCART_RANDOM_PER_PULSE_MAX <= UINT8_MAX,
               "polydye_set_spit_random field widths");
_Static_assert(KL_CONST_POLYDYE_BUS_HZ_FAST_PCT == PRINTCART_BUS_HZ_FAST_PCT &&
                   KL_CONST_POLYDYE_BUS_HZ_SLOW_PCT == PRINTCART_BUS_HZ_SLOW_PCT,
               "POLYDYE_BUS_HZ_FAST_PCT/SLOW_PCT");
_Static_assert(KL_CONST_POLYDYE_STOCK_ONLY == 1, "POLYDYE_STOCK_ONLY");
_Static_assert(PRINTCART_CLOCK_COUNT == 3 && PRINTCART_CLOCK_OURS == 0 && PRINTCART_CLOCK_STOCK == 1 &&
                   PRINTCART_CLOCK_HALF == 2,
               "polydye_set_clock numbering");
_Static_assert(PRINTCART_TEMPLATE_COUNT == 6 && PRINTCART_TPL_COLOR_A == 0 && PRINTCART_TPL_COLOR_B == 1 &&
                   PRINTCART_TPL_BLACK_A == 2 && PRINTCART_TPL_BLACK_B == 3 && PRINTCART_TPL_COLOR_B_LATE == 4 &&
                   PRINTCART_TPL_DESKJET == 5,
               "polydye_set_template numbering");

// Would `words` at this clock make a pulse longer than the live limit?
static bool pulse_too_long(int words, printcart_clock_t clock)
{
    return !printcart_pulse_within_limit(words, printcart_clock_hz(clock));
}

// The player's safety check limits each F3/F5 pulse to the configured length, so it follows this setting.
static int app_set_pulse(uint8_t words)
{
    if (words < KL_CONST_POLYDYE_PULSE_MIN || words > KL_CONST_POLYDYE_PULSE_MAX) {
        return KL_STR_PULSE_REFUSED;
    }
    printcart_player_config_t cfg;
    printcart_player_get_config(&cfg);
    int err = app_set_cart(PRINTCART_CFG_FIRE_WORDS, words, cfg.fire_words, KL_STR_PULSE_REFUSED);
    if (!err && cfg.fire_words != words) {
        ESP_LOGI(TAG, "fire pulse set to %u words (%lu ns at the %s clock) by Klipper", words,
                 (unsigned long)printcart_pulse_ns(words, printcart_clock_hz(cfg.clock)),
                 printcart_clock_name(cfg.clock));
    }
    return err;
}

_Static_assert(KL_CONST_POLYDYE_FIRE_GAP_MAX == PRINTCART_FIRE_GAP_MAX_WORDS, "POLYDYE_FIRE_GAP_MAX");

// The fire gap delays F5 after F3 in passes and spit tests (the player's template; warm-ups and prewarm bursts keep
// the stock timing). The pass and spit periods are checked against the column with the gap.
static int app_set_fire_gap(uint8_t words)
{
    if (words > KL_CONST_POLYDYE_FIRE_GAP_MAX) {
        return KL_STR_FIRE_GAP_REFUSED;
    }
    printcart_player_config_t cfg;
    printcart_player_get_config(&cfg);
    int err = app_set_cart(PRINTCART_CFG_FIRE_GAP, words, cfg.fire_gap, KL_STR_FIRE_GAP_REFUSED);
    if (!err && cfg.fire_gap != words) {
        ESP_LOGI(TAG, "fire gap set to %u words (%lu ns at the %s clock) by Klipper", words,
                 (unsigned long)printcart_pulse_ns(words, printcart_clock_hz(cfg.clock)),
                 printcart_clock_name(cfg.clock));
    }
    return err;
}

_Static_assert(KL_CONST_POLYDYE_LEVEL_TIMEOUT == CART_LEVEL_TIMEOUT_S, "POLYDYE_LEVEL_TIMEOUT");
_Static_assert(CART_LEVEL_LOW == 0 && CART_LEVEL_HIGH == 1 && CART_LEVEL_SLOW == 2, "app_status level states");

// Signal check with the cartridge out: holds one non-fire line so a multimeter can find where it lands. Only with the
// boost on (so a HIGH line reads its rail), live output off, and nothing queued or printing. Scheduling a pass,
// switching the boost off or live on, a shutdown and losing the host all end it, as does the 5-minute timeout.
static int app_set_level(uint8_t line, uint8_t state)
{
    if (state == KL_PD_LEVEL_OFF) {
        cart_level_off();
        return 0;
    }
    if (line >= CART_LEVEL_LINES || (state != KL_PD_LEVEL_HIGH && state != KL_PD_LEVEL_LOW)) {
        return KL_STR_LEVEL_REFUSED;
    }
    xSemaphoreTake(s_maint_mutex, portMAX_DELAY);
    int err = 0;
    if (s_maint || app_busy() || s_mode_pending || !board_boost_get() || s_live ||
        cart_level_set(line, state == KL_PD_LEVEL_HIGH ? CART_LEVEL_HIGH : CART_LEVEL_LOW) != ESP_OK) {
        err = KL_STR_LEVEL_REFUSED;
    }
    xSemaphoreGive(s_maint_mutex);
    if (!err) {
        ESP_LOGI(TAG, "signal check: %s (IO%d) held %s", cart_level_name(line), cart_level_gpio(line),
                 state == KL_PD_LEVEL_HIGH ? "HIGH" : "LOW");
    }
    return err;
}

_Static_assert(PDCLOCK_HZ % KL_CONST_POLYDYE_SPIT_HZ == 0 && PDCLOCK_HZ % 1000000 == 0, "POLYDYE_SPIT_HZ");
#define SPIT_DEFAULT_PERIOD_US (1000000 / KL_CONST_POLYDYE_SPIT_HZ)

// A spit's column period is long enough for its column on the bus (the configured template, pulse and gap) plus the
// player's margin, and the whole spit no longer than POLYDYE_SPIT_MAX columns at POLYDYE_SPIT_HZ: 10 s.
static bool spit_period_ok(uint16_t columns, uint16_t period_us, const printcart_player_config_t *cfg)
{
    const uint64_t max_us = (uint64_t)KL_CONST_POLYDYE_SPIT_MAX * SPIT_DEFAULT_PERIOD_US;
    if ((uint64_t)columns * period_us > max_us) {
        return false;
    }
    uint16_t tpl[PRINTCART_TEMPLATE_MAX_LEN];
    int len = printcart_template_build_gap(tpl, PRINTCART_TEMPLATE_MAX_LEN, cfg->tpl, cfg->fire_words, cfg->fire_gap);
    return len > 0 && period_us >= printcart_min_period_us(len, printcart_clock_hz(cfg->clock));
}

// Spit test: repeats one column (every nozzle), or runs the stock or random pattern, with no motion, for a firing
// check into a paper towel and a steady load to measure. It goes through the same waveform, pulse
// limit and safety check as a pass. At the default POLYDYE_SPIT_HZ its column rate is no higher than a normal pass's;
// polydye_spit_run can ask for a shorter period, down to the column's time on the bus plus the margin, which raises
// the heater duty (the column limit still bounds the total). It starts at least BOARD_BOOST_SETTLE_US after the boost
// turned on. Only with live ink on (armed) and nothing queued or printing. The column period is within
// spit_period_ok(). A warm-up (warm_columns != 0) fires every nozzle with a pulse within warm_ok() first, in the same
// run, so the spit's first column follows the last warm-up column by one warm period.
static bool warm_ok(const kl_spit_t *rq, const printcart_player_config_t *cfg)
{
    const uint32_t warm_ns = printcart_pulse_ns(rq->warm_words, printcart_clock_hz(cfg->clock));
    if (rq->warm_words < 1 || rq->warm_words > PRINTCART_WARM_MAX_WORDS || warm_ns > PRINTCART_WARM_MAX_NS ||
        !printcart_warm_duty_ok(warm_ns, rq->warm_period_us) ||
        (uint64_t)rq->warm_columns * rq->warm_period_us > (uint64_t)KL_CONST_POLYDYE_WARM_MAX_MS * 1000) {
        return false;
    }
    uint16_t tpl[PRINTCART_TEMPLATE_MAX_LEN];
    int len = printcart_template_build_warm(tpl, PRINTCART_TEMPLATE_MAX_LEN, cfg->tpl, rq->warm_words);
    return len > 0 && rq->warm_period_us >= printcart_min_period_us(len, printcart_clock_hz(cfg->clock));
}

static int app_spit(const kl_spit_t *rq)
{
    const uint8_t pattern = rq->pattern;
    const uint16_t columns = rq->columns;
    if ((columns == 0 && !rq->warm_columns) || columns > KL_CONST_POLYDYE_SPIT_MAX ||
        pattern >= KL_CONST_POLYDYE_SPIT_PATTERNS) {
        return KL_STR_SPIT_REFUSED;
    }
    if (pattern == SPIT_MID_REMOVED || pattern == SPIT_SPARSE_REMOVED) {
        return KL_STR_SPIT_PATTERN_REMOVED;
    }
    bursts_drop();  // a spit test (the add-on's warm-up at the sponge, say) takes over from prewarm bursts
    // A mode change that waited for the burst (a repeated live-enable while it fired) goes through now, so the spit
    // isn't refused for it.
    const int mode_err = apply_pending_mode();
    if (mode_err) {
        return mode_err;
    }
    xSemaphoreTake(s_maint_mutex, portMAX_DELAY);
    int err = 0;
    printcart_player_config_t cfg;
    printcart_player_get_config(&cfg);
    if (s_maint || app_busy() || s_mode_pending || !board_boost_get() || !s_live || !printcart_player_is_armed() ||
        !printcart_player_wait(0) || apply_output(true, false) != ESP_OK) {
        err = KL_STR_SPIT_REFUSED;
    } else if (pulse_too_long(cfg.fire_words, cfg.clock)) {
        err = KL_STR_PULSE_TOO_LONG;
    } else if ((pattern == SPIT_STOCK || pattern == SPIT_RANDOM || pattern == SPIT_PAIR) &&
               current_cart() == PASSSTORE_CART_BLACK) {
        err = KL_STR_SPIT_REFUSED;  // the stock firmware's firing, and its knobs, are defined on the colour nozzles
    } else if (!spit_period_ok(columns, rq->period_us, &cfg)) {
        err = KL_STR_SPIT_PERIOD_REFUSED;
    } else if (rq->warm_columns && !warm_ok(rq, &cfg)) {
        err = KL_STR_SPIT_WARM_REFUSED;
    } else {
        cart_level_off();
        memset(s_spit_column, pattern == SPIT_ALL ? 0xFF : 0, sizeof(s_spit_column));
        s_spit_pattern = pattern;
        s_spit_index = 0;
        s_spit_left = columns;
        // A few ms from now, and no sooner than the boost settle time.
        int64_t wait_us = board_boost_on_since_us() + BOARD_BOOST_SETTLE_US + 2000 - esp_timer_get_time();
        if (wait_us < 3000) {
            wait_us = 3000;
        }
        uint64_t start = pdclock_now() + (uint64_t)wait_us * (PDCLOCK_HZ / 1000000);
        const printcart_spit_opts_t opts = {
            .warm_columns = rq->warm_columns,
            .warm_words = rq->warm_words,
            .warm_period_ticks = (uint32_t)rq->warm_period_us * (PDCLOCK_HZ / 1000000),
        };
        const esp_err_t started = printcart_player_start_spit(spit_source, NULL, start,
                                                              (uint32_t)rq->period_us * (PDCLOCK_HZ / 1000000), &opts);
        if (started == ESP_ERR_INVALID_RESPONSE) {
            err = KL_STR_BUS_CLOCK_WRONG;
        } else if (started != ESP_OK) {
            err = rq->warm_columns ? KL_STR_SPIT_WARM_REFUSED : KL_STR_SPIT_REFUSED;
        } else {
            s_spitting = true;
            const uint32_t hz = printcart_clock_hz(cfg.clock);
            if (rq->warm_columns) {
                ESP_LOGW(TAG, "warm-up: %u all-nozzle columns every %u us, %u-word pulse (%lu ns)", rq->warm_columns,
                         rq->warm_period_us, rq->warm_words, (unsigned long)printcart_pulse_ns(rq->warm_words, hz));
            }
            if (columns) {
                ESP_LOGW(TAG, "spit test: %u %s columns every %u us", columns, SPIT_PATTERN_NAMES[pattern],
                         rq->period_us);
            }
            if (columns && pattern == SPIT_PAIR) {
                const printcart_random_t *r = &s_random_plan.cfg;
                const int words = cfg.fire_words;
                ESP_LOGW(TAG, "bank test: positions %u (%s) and %u (%s) in turns of %u columns, colours mask %u, "
                         "template %d, %d-word pulse (%lu ns) at %lu Hz", r->first,
                         r->first < 56 ? "F3/PWRA" : "F5/PWRB", r->last, r->last < 56 ? "F3/PWRA" : "F5/PWRB",
                         r->repeat, r->colors, (int)cfg.tpl, words, (unsigned long)printcart_pulse_ns(words, hz),
                         (unsigned long)hz);
            }
        }
    }
    xSemaphoreGive(s_maint_mutex);
    return err;
}

// The bus clock: only the stock firmware's is left, set once at boot, so this accepts it (the add-on sends it on
// every connect) and refuses the removed ones.
static int app_set_clock(uint8_t clock)
{
    if (clock >= PRINTCART_CLOCK_COUNT) {
        return KL_STR_CLOCK_REFUSED;
    }
    if (clock != PRINTCART_CLOCK_STOCK) {
        return KL_STR_CLOCK_REMOVED;
    }
    printcart_player_config_t cfg;
    printcart_player_get_config(&cfg);
    int err = app_set_cart(PRINTCART_CFG_CLOCK, clock, cfg.clock, KL_STR_CLOCK_REFUSED);
    if (!err && cfg.clock != clock) {
        ESP_LOGI(TAG, "bus clock set to %s (%lu Hz) by Klipper", printcart_clock_name((printcart_clock_t)clock),
                 (unsigned long)printcart_clock_hz((printcart_clock_t)clock));
    }
    return err;
}

// The player's last run, also after a shutdown: what stopped it and how it went.
static void app_run_result(kl_pd_run_t *r)
{
    printcart_player_status_t st;
    printcart_player_get_status(&st);
    *r = (kl_pd_run_t){
        .fault = st.last_fault ? fault_reason(st.fault) : KL_STR_NO_FAULT,
        .columns = st.columns_sent,
        .warm_left = st.warm_left,
        .underruns = st.underruns,
        .overruns = st.overruns,
        .late_max = st.late_max_ticks,
        .fill_max = st.fill_max_ticks,
    };
}

// The random spit pattern's settings: only while no spit test runs (the player's task reads them during one).
static int app_set_random(const kl_random_t *r)
{
    const printcart_random_t cfg = {r->density, r->repeat, r->colors, r->first, r->last, r->per_pulse};
    if (!printcart_random_valid(&cfg) || s_spitting) {
        return KL_STR_SPIT_RANDOM_REFUSED;
    }
    printcart_random_plan(&s_random_plan, &cfg);
    ESP_LOGI(TAG, "random spit pattern: density %u/1024, repeat %u, colours %u, positions %u-%u, %u per pulse",
             cfg.density, cfg.repeat, cfg.colors, cfg.first, cfg.last, cfg.per_pulse);
    return 0;
}

// A burst's pulse (PREWARM_WORDS, fixed) fits its period and the warm-up heater duty, and the burst lasts at most
// POLYDYE_WARM_MAX_MS, all in whole us like a spit test's warm-up.
static bool burst_ok(const kl_prewarm_t *rq)
{
    printcart_player_config_t cfg;
    printcart_player_get_config(&cfg);
    const uint32_t hz = printcart_clock_hz(cfg.clock);
    const uint32_t ns = printcart_pulse_ns(PREWARM_WORDS, hz);
    uint16_t tpl[PRINTCART_TEMPLATE_MAX_LEN];
    const int len = printcart_template_build_warm(tpl, PRINTCART_TEMPLATE_MAX_LEN, cfg.tpl, PREWARM_WORDS);
    return rq->columns && rq->period_us && ns <= PRINTCART_WARM_MAX_NS && printcart_warm_duty_ok(ns, rq->period_us) &&
           (uint64_t)rq->columns * rq->period_us <= (uint64_t)KL_CONST_POLYDYE_WARM_MAX_MS * 1000 && len > 0 &&
           rq->period_us >= printcart_min_period_us(len, hz);
}

static int app_prewarm(const kl_prewarm_t *rq)
{
    if (!burst_ok(rq)) {
        return KL_STR_PREWARM_REFUSED;
    }
    xSemaphoreTake(s_maint_mutex, portMAX_DELAY);
    const char *skip = s_maint                                    ? "firmware update"
                       : !s_live                                  ? "live ink off"
                       : s_spitting && !s_burst_running           ? "spit test running"
                       : s_queue_n - queued_passes() >= BURST_QUEUE ? "two bursts already queued"
                       : rq->start < s_last_end                   ? "a pass queued over its start"
                                                                  : NULL;
    const uint32_t seq = ++s_burst_seq;
    const uint64_t end = rq->start + (uint64_t)rq->columns * rq->period_us * (PDCLOCK_HZ / 1000000);
    s_burst = (kl_prewarm_state_t){.state = skip ? KL_BURST_SKIPPED : KL_BURST_QUEUED,
                                   .start = (uint32_t)rq->start,
                                   .end = (uint32_t)(skip ? rq->start : end)};
    if (!skip) {
        s_queue[s_queue_n++] = (sched_t){.start = rq->start, .warm_columns = rq->columns,
                                         .warm_period_us = rq->period_us, .seq = seq};
        s_last_end = rq->start;  // passes may come while it fires: they cut it short
    }
    xSemaphoreGive(s_maint_mutex);
    if (skip) {
        ESP_LOGW(TAG, "prewarm burst skipped: %s", skip);
    }
    return 0;
}

static void app_prewarm_state(kl_prewarm_state_t *st)
{
    *st = s_burst;
    if (s_burst_running && s_running_seq == s_burst_seq) {
        printcart_player_status_t ps;
        printcart_player_get_status(&ps);  // the columns fired so far
        st->columns = ps.columns_sent;
    }
}

static const kl_app_t s_app = {app_pass_info, app_schedule, app_cancel, app_set_mode, app_status,
                               app_shutdown, app_busy, app_powered, app_power_off, app_set_template,
                               app_set_pulse, app_set_level, app_spit, app_set_clock, app_run_result,
                               app_set_random, app_prewarm, app_prewarm_state, app_set_fire_gap};

// ==== Task ====

static void klipper_task(void *arg)
{
    uint8_t buf[256];
    uint32_t closes = usbdev_close_count(USBDEV_PORT_KLIPPER);
    for (;;) {
        size_t n = usbdev_read(USBDEV_PORT_KLIPPER, buf, sizeof(buf), pdMS_TO_TICKS(2));
        if (n) {
            kl_receive(buf, n);
        }
        uint32_t c = usbdev_close_count(USBDEV_PORT_KLIPPER);
        if (c != closes) {
            closes = c;
            kl_host_closed();
        }
        sched_poll();
        boost_idle_poll();
        kl_poll();
    }
}

esp_err_t klipper_link_start(void)
{
    s_maint_mutex = xSemaphoreCreateMutexStatic(&s_maint_buf);
    random_reset();
    ESP_RETURN_ON_ERROR(pdclock_init(), TAG, "clock");
    ESP_RETURN_ON_ERROR(passstore_init(), TAG, "pass store");
    ESP_RETURN_ON_ERROR(usbdev_init(), TAG, "usb");
    kl_init(&s_port, &s_app);
    ESP_RETURN_ON_FALSE(xTaskCreatePinnedToCore(klipper_task, "klipper", 6144, NULL, 15, NULL, 0) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "task");
    return data_port_start();
}

void klipper_link_print_status(void)
{
    printf("USB: klipper port %s, data port %s\n", usbdev_connected(USBDEV_PORT_KLIPPER) ? "open" : "closed",
           usbdev_connected(USBDEV_PORT_DATA) ? "open" : "closed");
    printf("Klipper: %s, %s", kl_host_seen() ? "connected" : "not connected",
           kl_is_configured() ? "configured" : "not configured");
    if (kl_is_shutdown()) {
        printf(", SHUT DOWN: %s", kl_reason_str(kl_shutdown_reason()));
    }
    printf("\npasses: %lu printed, %d queued, %s, %lu faults%s%s, worst column lateness %lu.%lu us\n",
           (unsigned long)s_passes, s_queue_n, s_active ? "one printing" : "none printing", (unsigned long)s_faults,
           s_last_fault ? ", last: " : "", s_last_fault ? s_last_fault : "", (unsigned long)(s_late_max / 10),
           (unsigned long)(s_late_max % 10));
    printf("mode: boost %s, %s\n", board_boost_get() ? "on" : "off", s_live ? "LIVE ink" : "dry run");
    static const char *const burst[] = {"none yet", "queued", "firing", "done", "made way", "skipped"};
    printf("prewarm burst: %s, %lu columns\n", s_burst.state < sizeof(burst) / sizeof(burst[0]) ? burst[s_burst.state]
                                                                                               : "?",
           (unsigned long)s_burst.columns);
}
