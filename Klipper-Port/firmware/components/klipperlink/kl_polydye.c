// The "polydye" Klipper object: pass queries, scheduling and output mode. The scheduling itself lives in the
// application (kl_app_t); this file checks the host's requests and turns problems into Klipper shutdowns.
//
// This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).
#include "klipperlink.h"

static bool s_configured;
static uint8_t s_oid;

void kl_polydye_reset(void)
{
    s_configured = false;
    s_oid = 0;
}

static bool check_oid(uint32_t oid)
{
    if (!s_configured || oid != s_oid) {
        kl_shutdown(KL_STR_NO_OBJECT);
        return false;
    }
    return true;
}

void kl_cmd_config_polydye(const uint32_t *args)
{
    uint8_t oid = (uint8_t)args[0];
    if (s_configured || !kl_oid_valid(oid)) {
        kl_shutdown(KL_STR_BAD_OID);
        return;
    }
    s_oid = oid;
    s_configured = true;
}

void kl_cmd_polydye_query(const uint32_t *args)
{
    if (!check_oid(args[0])) {
        return;
    }
    kl_pd_status_t st = {0};
    kl_app()->status(&st);
    kl_sendf(KL_RSP_POLYDYE_STATUS, (uint32_t)s_oid, (uint32_t)st.flags, (uint32_t)st.queued, st.passes,
             st.late_max, st.faults, (uint32_t)st.store_count, st.store_free);
}

void kl_cmd_polydye_query_cartridge(const uint32_t *args)
{
    if (!check_oid(args[0])) {
        return;
    }
    kl_pd_status_t st = {0};
    kl_app()->status(&st);
    kl_sendf(KL_RSP_POLYDYE_CARTRIDGE, (uint32_t)s_oid, (uint32_t)st.tpl, (uint32_t)st.pulse);
}

void kl_cmd_polydye_query_pass(const uint32_t *args)
{
    if (!check_oid(args[0])) {
        return;
    }
    uint16_t layer = (uint16_t)args[1], pass = (uint16_t)args[2];
    uint16_t columns = 0;
    uint8_t cart = 0;
    bool present = kl_app()->pass_info(layer, pass, &columns, &cart);
    kl_sendf(KL_RSP_POLYDYE_PASS_INFO, (uint32_t)s_oid, (uint32_t)layer, (uint32_t)pass, (uint32_t)present,
             (uint32_t)columns, (uint32_t)cart);
}

void kl_cmd_polydye_set_mode(const uint32_t *args)
{
    if (!check_oid(args[0])) {
        return;
    }
    int err = kl_app()->set_mode(args[1] != 0, args[2] != 0);
    if (err) {
        kl_shutdown((uint16_t)err);
    }
}

// %c arguments arrive as uint32_t. Saturate rather than wrap, so e.g. 268 can't become a valid 12: 255 is out of
// range for every setting, and the app's own range check refuses it.
static uint8_t arg_u8(uint32_t v)
{
    return v > UINT8_MAX ? UINT8_MAX : (uint8_t)v;
}

void kl_cmd_polydye_set_template(const uint32_t *args)
{
    if (!check_oid(args[0])) {
        return;
    }
    int err = kl_app()->set_template(arg_u8(args[1]));
    if (err) {
        kl_shutdown((uint16_t)err);
    }
}

void kl_cmd_polydye_set_pulse(const uint32_t *args)
{
    if (!check_oid(args[0])) {
        return;
    }
    int err = kl_app()->set_pulse(arg_u8(args[1]));
    if (err) {
        kl_shutdown((uint16_t)err);
    }
}

void kl_cmd_polydye_set_level(const uint32_t *args)
{
    if (!check_oid(args[0])) {
        return;
    }
    int err = kl_app()->set_level(arg_u8(args[1]), arg_u8(args[2]));
    if (err) {
        kl_shutdown((uint16_t)err);
    }
}

void kl_cmd_polydye_query_level(const uint32_t *args)
{
    if (!check_oid(args[0])) {
        return;
    }
    kl_pd_status_t st = {0};
    st.level_line = KL_PD_LEVEL_NONE;
    kl_app()->status(&st);
    kl_sendf(KL_RSP_POLYDYE_LEVEL, (uint32_t)s_oid, (uint32_t)st.level_line, (uint32_t)st.level_state,
             (uint32_t)st.level_remaining);
}

#define SPIT_DEFAULT_PERIOD_US (1000000 / KL_CONST_POLYDYE_SPIT_HZ)

static void spit(const kl_spit_t *rq)
{
    int err = kl_app()->spit(rq);
    if (err) {
        kl_shutdown((uint16_t)err);
    }
}

void kl_cmd_polydye_spit(const uint32_t *args)
{
    if (!check_oid(args[0])) {
        return;
    }
    const kl_spit_t rq = {.columns = args[1] > UINT16_MAX ? UINT16_MAX : (uint16_t)args[1],
                          .pattern = arg_u8(args[2]),
                          .period_us = SPIT_DEFAULT_PERIOD_US};
    spit(&rq);
}

void kl_cmd_polydye_spit_run(const uint32_t *args)
{
    if (!check_oid(args[0])) {
        return;
    }
    // ext_words was the removed extended spit test's own pulse: only 0 is left.
    if (args[3]) {
        kl_shutdown(KL_STR_SPIT_EXT_REMOVED);
        return;
    }
    // Counts and periods over the format's 16 bits are refused, not clamped: a clamped period would fire faster than
    // asked. A period of 0 is refused too, and a warm-up needs a pulse and a period.
    if (args[1] > UINT16_MAX || args[4] == 0 || args[4] > UINT16_MAX) {
        kl_shutdown(KL_STR_SPIT_PERIOD_REFUSED);
        return;
    }
    if (args[5] > UINT16_MAX || (args[5] && (args[6] == 0 || args[7] == 0 || args[7] > UINT16_MAX))) {
        kl_shutdown(KL_STR_SPIT_WARM_REFUSED);
        return;
    }
    const kl_spit_t rq = {.columns = (uint16_t)args[1],
                          .pattern = arg_u8(args[2]),
                          .period_us = (uint16_t)args[4],
                          .warm_columns = (uint16_t)args[5],
                          .warm_words = arg_u8(args[6]),
                          .warm_period_us = (uint16_t)args[7]};
    spit(&rq);
}

void kl_cmd_polydye_set_clock(const uint32_t *args)
{
    if (!check_oid(args[0])) {
        return;
    }
    int err = kl_app()->set_clock(arg_u8(args[1]));
    if (err) {
        kl_shutdown((uint16_t)err);
    }
}

void kl_cmd_polydye_query_clock(const uint32_t *args)
{
    if (!check_oid(args[0])) {
        return;
    }
    kl_pd_status_t st = {0};
    kl_app()->status(&st);
    kl_sendf(KL_RSP_POLYDYE_CLOCK, (uint32_t)s_oid, (uint32_t)st.bus_clock, st.bus_hz, st.measured_hz);
}

void kl_cmd_polydye_schedule(const uint32_t *args)
{
    if (!check_oid(args[0])) {
        return;
    }
    // Extend the 32-bit clock to 64 bits around "now". Klipper only schedules within a few seconds.
    uint64_t now = kl_port()->clock_now();
    int32_t delta = (int32_t)(args[1] - (uint32_t)now);
    if ((int64_t)delta < (int64_t)KL_MIN_LEAD_US * (KL_CLOCK_FREQ / 1000000)) {
        kl_shutdown(KL_STR_PASS_LATE);
        return;
    }
    if ((int64_t)delta > (int64_t)KL_MAX_AHEAD_S * KL_CLOCK_FREQ) {
        kl_shutdown(KL_STR_PASS_FAR);
        return;
    }
    int err = kl_app()->schedule(now + (uint64_t)delta, args[2], (uint16_t)args[3], (uint16_t)args[4],
                                 (uint16_t)args[5]);
    if (err) {
        kl_shutdown((uint16_t)err);
    }
}

void kl_cmd_polydye_cancel(const uint32_t *args)
{
    if (!check_oid(args[0])) {
        return;
    }
    kl_app()->cancel();
}

void kl_cmd_polydye_query_run(const uint32_t *args)
{
    if (!check_oid(args[0])) {
        return;
    }
    kl_pd_run_t r = {.fault = KL_STR_NO_FAULT};
    kl_app()->run_result(&r);
    kl_sendf(KL_RSP_POLYDYE_RUN, (uint32_t)s_oid, (uint32_t)r.fault, r.columns, r.warm_left, r.underruns, r.overruns,
             r.late_max, r.fill_max);
}

void kl_cmd_polydye_prewarm(const uint32_t *args)
{
    if (!check_oid(args[0])) {
        return;
    }
    if (args[2] == 0 || args[2] > UINT16_MAX || args[3] == 0 || args[3] > UINT16_MAX) {
        kl_shutdown(KL_STR_PREWARM_REFUSED);
        return;
    }
    // Extend the 32-bit clock around "now", like a pass's. Late (the host's lookahead ran behind) only means it starts
    // at once: a burst has no position to keep.
    const uint64_t now = kl_port()->clock_now();
    const int32_t delta = (int32_t)(args[1] - (uint32_t)now);
    const kl_prewarm_t rq = {.start = delta < 0 ? now : now + (uint64_t)delta,
                             .columns = (uint16_t)args[2],
                             .period_us = (uint16_t)args[3]};
    int err = kl_app()->prewarm(&rq);
    if (err) {
        kl_shutdown((uint16_t)err);
    }
}

void kl_cmd_polydye_query_prewarm(const uint32_t *args)
{
    if (!check_oid(args[0])) {
        return;
    }
    kl_prewarm_state_t st = {0};
    kl_app()->prewarm_state(&st);
    kl_sendf(KL_RSP_POLYDYE_PREWARM_STATE, (uint32_t)s_oid, (uint32_t)st.state, st.start, st.end, st.columns);
}

void kl_cmd_polydye_set_fire_gap(const uint32_t *args)
{
    if (!check_oid(args[0])) {
        return;
    }
    int err = kl_app()->set_fire_gap(arg_u8(args[1]));
    if (err) {
        kl_shutdown((uint16_t)err);
    }
}

void kl_cmd_polydye_query_fire_gap(const uint32_t *args)
{
    if (!check_oid(args[0])) {
        return;
    }
    kl_pd_status_t st = {0};
    kl_app()->status(&st);
    kl_sendf(KL_RSP_POLYDYE_FIRE_GAP, (uint32_t)s_oid, (uint32_t)st.fire_gap);
}

void kl_cmd_polydye_query_boot(const uint32_t *args)
{
    if (!check_oid(args[0])) {
        return;
    }
    kl_pd_status_t st = {0};
    kl_app()->status(&st);
    kl_sendf(KL_RSP_POLYDYE_BOOT, (uint32_t)s_oid, (uint32_t)st.reset_reason, st.uptime_s, st.boots, st.prev_uptime_s,
             st.usb_detaches, st.port_closes);
}

void kl_cmd_polydye_set_spit_random(const uint32_t *args)
{
    if (!check_oid(args[0])) {
        return;
    }
    // Wider values than the fields hold are refused, not truncated.
    if (args[1] > UINT16_MAX || args[2] > UINT8_MAX || args[3] > UINT8_MAX || args[4] > UINT8_MAX ||
        args[5] > UINT8_MAX || args[6] > UINT8_MAX) {
        kl_shutdown(KL_STR_SPIT_RANDOM_REFUSED);
        return;
    }
    const kl_random_t r = {(uint16_t)args[1], (uint8_t)args[2], (uint8_t)args[3], (uint8_t)args[4], (uint8_t)args[5],
                           (uint8_t)args[6]};
    int err = kl_app()->set_random(&r);
    if (err) {
        kl_shutdown((uint16_t)err);
    }
}
