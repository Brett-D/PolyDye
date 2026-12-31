// Host tests for the Klipper MCU protocol core (klipperlink).
#include <stdarg.h>
#include <stdlib.h>

#include "klipperlink.h"
#include "test_util.h"

uint16_t kl_crc16_ccitt(const uint8_t *buf, size_t len);
uint8_t *kl_encode_int(uint8_t *p, uint32_t v);
const uint8_t *kl_parse_int(const uint8_t *p, const uint8_t *end, uint32_t *out);

/* Fake port and app */

static uint64_t g_now = 1000000;
static uint8_t g_out[4096];
static size_t g_outlen;
static int g_reboots;
static bool g_soft_reset;  // fake_reboot resets in place, like the board firmware

static uint64_t fake_clock(void) { return g_now; }
static void fake_write(const uint8_t *d, size_t n)
{
    if (g_outlen + n <= sizeof(g_out)) {
        memcpy(&g_out[g_outlen], d, n);
        g_outlen += n;
    }
}
static void fake_reboot(void);
static const kl_port_t g_port = {fake_clock, fake_write, fake_reboot};

static int g_shutdowns, g_power_offs, g_cancels;
static bool g_busy, g_powered;
static uint64_t g_sched_start;
static uint32_t g_sched_period;
static uint16_t g_sched_frac, g_sched_layer, g_sched_pass;
static int g_sched_calls, g_sched_ret;

static bool app_pass_info(uint16_t layer, uint16_t pass, uint16_t *columns, uint8_t *cart)
{
    if (layer == 3 && pass == 7) {
        *columns = 1181;
        *cart = 1;
        return true;
    }
    return false;
}
static int app_schedule(uint64_t start, uint32_t period, uint16_t frac, uint16_t layer, uint16_t pass)
{
    g_sched_calls++;
    g_sched_start = start;
    g_sched_period = period;
    g_sched_frac = frac;
    g_sched_layer = layer;
    g_sched_pass = pass;
    return g_sched_ret;
}
static void app_cancel(void) { g_cancels++; }
static int app_set_mode(bool boost, bool live) { return live && !boost ? KL_STR_LIVE_REFUSED : 0; }
static void app_status(kl_pd_status_t *st)
{
    st->passes = 5;
    st->store_free = 123456;
    st->tpl = 2;
    st->pulse = 9;
    st->level_line = 6;
    st->level_state = KL_PD_LEVEL_HIGH;
    st->level_remaining = 299;
    st->bus_clock = 1;
    st->bus_hz = 5714285;
    st->measured_hz = 5600000;
    st->fire_gap = 17;
    st->reset_reason = 9;  // a brownout
    st->uptime_s = 4000000000u;
    st->boots = 3;
    st->prev_uptime_s = 2460;
    st->usb_detaches = 2;
    st->port_closes = 5;
}
static void app_shutdown(void) { g_shutdowns++; }
static bool app_busy(void) { return g_busy; }
static bool app_powered(void) { return g_powered; }
static void app_power_off(void) { g_power_offs++; g_powered = false; }
static int g_tpl = -1;
static int app_set_template(uint8_t tpl)
{
    if (g_busy) {
        return KL_STR_TEMPLATE_REFUSED;
    }
    g_tpl = tpl;
    return 0;
}
static int g_pulse = -1;
static int app_set_pulse(uint8_t words)
{
    if (g_busy) {
        return KL_STR_PULSE_REFUSED;
    }
    g_pulse = words;
    return 0;
}
static int g_level_line = -1, g_level_state = -1;
static int app_set_level(uint8_t line, uint8_t state)
{
    g_level_line = line;  // as received, also when refused
    g_level_state = state;
    return state != KL_PD_LEVEL_OFF && (g_busy || line > 9) ? KL_STR_LEVEL_REFUSED : 0;
}
static int g_spit = -1, g_spit_pattern = -1, g_spit_period = -1;
static kl_spit_t g_spit_rq;
static int app_spit(const kl_spit_t *rq)
{
    g_spit_rq = *rq;
    g_spit_period = rq->period_us;
    g_spit = rq->columns;
    g_spit_pattern = rq->pattern;
    return g_busy || rq->columns > KL_CONST_POLYDYE_SPIT_MAX ? KL_STR_SPIT_REFUSED : 0;
}
static int g_clock = -1;
static int app_set_clock(uint8_t clock)
{
    g_clock = clock;
    return g_busy ? KL_STR_CLOCK_REFUSED : clock != 1 ? KL_STR_CLOCK_REMOVED : 0;  // the stock clock only
}
static kl_pd_run_t g_run;
static void app_run_result(kl_pd_run_t *run) { *run = g_run; }
static kl_random_t g_random;
static int g_random_calls;
static int app_set_random(const kl_random_t *r)
{
    g_random = *r;
    g_random_calls++;
    return g_busy ? KL_STR_SPIT_RANDOM_REFUSED : 0;
}
static kl_prewarm_t g_prewarm;
static int g_prewarm_calls;
static int app_prewarm(const kl_prewarm_t *rq)
{
    g_prewarm = *rq;
    g_prewarm_calls++;
    return rq->period_us < 254 ? KL_STR_PREWARM_REFUSED : 0;  // standing in for the board's limits
}
static kl_prewarm_state_t g_prewarm_state;
static void app_prewarm_state(kl_prewarm_state_t *st) { *st = g_prewarm_state; }
static int g_fire_gap = -1;
static int app_set_fire_gap(uint8_t words)
{
    if (g_busy) {
        return KL_STR_FIRE_GAP_REFUSED;
    }
    g_fire_gap = words;
    return 0;
}
static const kl_app_t g_app = {app_pass_info, app_schedule, app_cancel, app_set_mode, app_status,
                               app_shutdown, app_busy, app_powered, app_power_off, app_set_template,
                               app_set_pulse, app_set_level, app_spit, app_set_clock, app_run_result,
                               app_set_random, app_prewarm, app_prewarm_state, app_set_fire_gap};

static void fake_reboot(void)
{
    g_reboots++;
    if (g_soft_reset) {
        kl_init(&g_port, &g_app);
    }
}

/* Host-side helpers */

static uint8_t g_host_seq = 0x10;

static size_t build_block(uint8_t *buf, const uint32_t *ints, int n)
{
    uint8_t *p = &buf[2];
    for (int i = 0; i < n; i++) {
        p = kl_encode_int(p, ints[i]);
    }
    size_t len = (size_t)(p - buf) + 3;
    buf[0] = (uint8_t)len;
    buf[1] = g_host_seq;
    uint16_t crc = kl_crc16_ccitt(buf, len - 3);
    buf[len - 3] = (uint8_t)(crc >> 8);
    buf[len - 2] = (uint8_t)crc;
    buf[len - 1] = 0x7e;
    g_host_seq = (uint8_t)(((g_host_seq + 1) & 0x0f) | 0x10);
    return len;
}

static void send_cmd(const uint32_t *ints, int n)
{
    uint8_t buf[64];
    kl_receive(buf, build_block(buf, ints, n));
}

typedef struct {
    int count;
    uint8_t seq[32];
    uint32_t id[32];
    uint32_t args[32][10];
    int nargs[32];
    uint8_t buf[32][64];  // raw buffer parameter, if any
    int buflen[32];
} parsed_t;

// Parses every block the MCU sent since the last call. Acks/naks are recorded with id = 0xffffffff.
static parsed_t parse_output(void)
{
    parsed_t out = {0};
    size_t pos = 0;
    while (pos < g_outlen && out.count < 32) {
        uint8_t len = g_out[pos];
        CHECK(len >= 5 && pos + len <= g_outlen);
        CHECK_INT(g_out[pos + len - 1], 0x7e);
        uint16_t crc = kl_crc16_ccitt(&g_out[pos], len - 3);
        CHECK_INT(g_out[pos + len - 3], crc >> 8);
        CHECK_INT(g_out[pos + len - 2], crc & 0xff);
        int i = out.count++;
        out.seq[i] = g_out[pos + 1];
        out.id[i] = 0xffffffff;
        const uint8_t *p = &g_out[pos + 2], *end = &g_out[pos + len - 3];
        if (p < end) {
            p = kl_parse_int(p, end, &out.id[i]);
            const kl_response_t *r = NULL;
            for (int k = 0; k < KL_NUM_RESPONSES; k++) {
                if (kl_responses[k].id == out.id[i]) {
                    r = &kl_responses[k];
                }
            }
            CHECK(r != NULL);
            for (int k = 0; r && k < r->nparams; k++) {
                if (r->ptypes[k] == KL_PARAM_BUFFER) {
                    out.buflen[i] = *p++;
                    memcpy(out.buf[i], p, out.buflen[i]);
                    p += out.buflen[i];
                    out.args[i][out.nargs[i]++] = (uint32_t)out.buflen[i];
                } else {
                    p = kl_parse_int(p, end, &out.args[i][out.nargs[i]++]);
                }
            }
            CHECK(p == end);
        }
        pos += len;
    }
    g_outlen = 0;
    return out;
}

static uint32_t cmd_id(kl_handler_fn h)
{
    for (int i = 0; i < KL_NUM_COMMANDS; i++) {
        if (kl_commands[i].handler == h) {
            return kl_commands[i].id;
        }
    }
    return 0xff;
}

static void reset_all(void)
{
    kl_init(&g_port, &g_app);
    g_outlen = 0;
    g_host_seq = 0x10;
    g_shutdowns = g_power_offs = g_cancels = g_sched_calls = g_sched_ret = 0;
    g_busy = g_powered = false;
}

/* Tests */

static void test_vlq(void)
{
    const uint32_t vals[] = {0, 1, 95, 96, (uint32_t)-1, (uint32_t)-32, (uint32_t)-33, 12287, 12288, 0x7fffffff,
                             0x80000000, 0xffffffff, 1572863, 1572864, 201326591, 201326592};
    const int sizes[] = {1, 1, 1, 2, 1, 1, 2, 2, 3, 5, 5, 1, 3, 4, 4, 5};
    for (size_t i = 0; i < sizeof(vals) / sizeof(vals[0]); i++) {
        uint8_t buf[8];
        uint8_t *end = kl_encode_int(buf, vals[i]);
        CHECK_INT(end - buf, sizes[i]);
        uint32_t v = 0;
        CHECK(kl_parse_int(buf, end, &v) == end);
        CHECK_INT(v, vals[i]);
    }
    uint8_t trunc[] = {0x81};
    uint32_t v;
    CHECK(kl_parse_int(trunc, trunc + 1, &v) == NULL);
    // Same bytes as klippy's PT_uint32 encoder.
    uint8_t buf[8];
    CHECK_INT(kl_encode_int(buf, 96) - buf, 2);
    CHECK_INT(buf[0], 0x80);
    CHECK_INT(buf[1], 0x60);
}

static void test_crc(void)
{
    // klippy msgproto.crc16_ccitt(b"123456789") == [0x6f, 0x91]
    CHECK_INT(kl_crc16_ccitt((const uint8_t *)"123456789", 9), 0x6f91);
}

static void test_ids(void)
{
    CHECK_INT(KL_RSP_IDENTIFY_RESPONSE->id, 0);
    CHECK_INT(kl_commands[0].id, 1);
    for (int i = 0; i < KL_NUM_COMMANDS; i++) {
        CHECK(kl_commands[i].id < 96);
        CHECK(kl_commands[i].nparams <= 8);
        for (int k = 0; k < KL_NUM_RESPONSES; k++) {
            CHECK(kl_commands[i].id != kl_responses[k].id);
        }
    }
    CHECK_STR(kl_reason_str(KL_STR_COMMAND_REQUEST), "Command request");
}

static void test_identify(void)
{
    reset_all();
    uint8_t dict[8192];
    uint32_t got = 0;
    for (int guard = 0; guard < 400; guard++) {
        uint32_t c[] = {cmd_id(kl_cmd_identify), got, 40};
        send_cmd(c, 3);
        parsed_t o = parse_output();
        CHECK_INT(o.count, 2);  // response + ack
        CHECK_INT(o.id[0], 0);
        CHECK_INT(o.args[0][0], got);
        CHECK_INT(o.id[1], 0xffffffff);
        if (o.buflen[0] == 0) {
            break;
        }
        memcpy(&dict[got], o.buf[0], o.buflen[0]);
        got += (uint32_t)o.buflen[0];
    }
    CHECK_INT(got, kl_identify_size);
    CHECK(memcmp(dict, kl_identify_data, kl_identify_size) == 0);
    CHECK_INT(dict[0], 0x78);  // zlib header
}

static void test_sequence_and_nak(void)
{
    reset_all();
    uint32_t c[] = {cmd_id(kl_cmd_get_clock)};
    send_cmd(c, 1);
    parsed_t o = parse_output();
    CHECK_INT(o.count, 2);
    CHECK_INT(o.id[0], KL_RSP_CLOCK->id);
    CHECK_INT(o.args[0][0], (uint32_t)g_now);
    CHECK_INT(o.seq[1], 0x11);  // ack carries the next expected sequence

    // Corrupt CRC: one nak, nothing dispatched.
    uint8_t buf[64];
    size_t n = build_block(buf, c, 1);
    buf[n - 2] ^= 0xff;
    kl_receive(buf, n);
    o = parse_output();
    CHECK_INT(o.count, 1);
    CHECK_INT(o.id[0], 0xffffffff);
    CHECK_INT(o.seq[0], 0x11);

    // The host retransmits with the expected sequence (0x11), split across two reads.
    g_host_seq = 0x11;
    n = build_block(buf, c, 1);
    kl_receive(buf, 3);
    kl_receive(buf + 3, n - 3);
    o = parse_output();
    CHECK_INT(o.count, 2);
    CHECK_INT(o.id[0], KL_RSP_CLOCK->id);
    CHECK_INT(o.seq[1], 0x12);

    // Out-of-sequence block: nak with the expected sequence, not dispatched.
    g_host_seq = 0x15;
    send_cmd(c, 1);
    o = parse_output();
    CHECK_INT(o.count, 1);
    CHECK_INT(o.seq[0], 0x12);

    // Leading sync bytes are ignored silently.
    g_host_seq = 0x12;
    n = build_block(buf + 1, c, 1);
    buf[0] = 0x7e;
    kl_receive(buf, n + 1);
    o = parse_output();
    CHECK_INT(o.count, 2);
}

static void test_config_and_shutdown(void)
{
    reset_all();
    uint32_t get_config[] = {cmd_id(kl_cmd_get_config)};
    send_cmd(get_config, 1);
    parsed_t o = parse_output();
    CHECK_INT(o.id[0], KL_RSP_CONFIG->id);
    CHECK_INT(o.args[0][0], 0);
    CHECK_INT(o.args[0][3], KL_MOVE_COUNT);

    uint32_t cfg[] = {cmd_id(kl_cmd_allocate_oids), 2, cmd_id(kl_cmd_config_polydye), 1,
                      cmd_id(kl_cmd_finalize_config), 0xdeadbeef};
    send_cmd(cfg, 6);
    o = parse_output();
    CHECK_INT(o.count, 1);  // just the ack
    send_cmd(get_config, 1);
    o = parse_output();
    CHECK_INT(o.args[0][0], 1);
    CHECK_INT(o.args[0][1], 0xdeadbeef);
    CHECK(kl_is_configured());

    uint32_t q[] = {cmd_id(kl_cmd_polydye_query_pass), 1, 3, 7};
    send_cmd(q, 4);
    o = parse_output();
    CHECK_INT(o.id[0], KL_RSP_POLYDYE_PASS_INFO->id);
    CHECK_INT(o.args[0][3], 1);
    CHECK_INT(o.args[0][4], 1181);
    CHECK_INT(o.args[0][5], 1);

    uint32_t estop[] = {cmd_id(kl_cmd_emergency_stop)};
    send_cmd(estop, 1);
    o = parse_output();
    CHECK_INT(o.id[0], KL_RSP_SHUTDOWN->id);
    CHECK_INT(o.args[0][1], KL_STR_COMMAND_REQUEST);
    CHECK_INT(g_shutdowns, 1);
    CHECK(kl_is_shutdown());

    // Not allowed in shutdown -> is_shutdown; allowed -> answered.
    uint32_t mode[] = {cmd_id(kl_cmd_polydye_set_mode), 1, 1, 1};
    send_cmd(mode, 4);
    o = parse_output();
    CHECK_INT(o.id[0], KL_RSP_IS_SHUTDOWN->id);
    CHECK_INT(o.args[0][0], KL_STR_COMMAND_REQUEST);
    send_cmd(get_config, 1);
    o = parse_output();
    CHECK_INT(o.args[0][2], 1);

    uint32_t reset[] = {cmd_id(kl_cmd_reset)};
    send_cmd(reset, 1);
    CHECK_INT(g_reboots, 1);
    parse_output();
}

static void configure(void)
{
    reset_all();
    uint32_t cfg[] = {cmd_id(kl_cmd_allocate_oids), 1, cmd_id(kl_cmd_config_polydye), 0,
                      cmd_id(kl_cmd_finalize_config), 1};
    send_cmd(cfg, 6);
    parse_output();
}

// The reset is acted on once its block is acknowledged: the rest of that block and of the same read is dropped. A soft
// reset (the board firmware's) then leaves the core unconfigured and ready for klippy's next session, with no restart.
static void test_soft_reset(void)
{
    configure();
    CHECK(kl_is_configured());
    g_soft_reset = true;
    int reboots = g_reboots;
    uint8_t buf[128];
    uint32_t reset_then_config[] = {cmd_id(kl_cmd_reset), cmd_id(kl_cmd_get_config)};
    uint32_t get_config[] = {cmd_id(kl_cmd_get_config)};
    size_t n = build_block(buf, reset_then_config, 2);
    n += build_block(buf + n, get_config, 1);
    kl_receive(buf, n);
    parsed_t o = parse_output();
    CHECK_INT(g_reboots, reboots + 1);
    CHECK_INT(o.count, 1);  // the reset block's ack only: neither get_config was answered
    CHECK_INT(o.id[0], 0xffffffff);
    CHECK_INT(g_shutdowns, 1);  // the app stopped everything first
    CHECK(!kl_is_configured());
    // klippy reconnects and starts again from the first sequence number.
    g_host_seq = 0x10;
    send_cmd(get_config, 1);
    o = parse_output();
    CHECK_INT(o.count, 2);
    CHECK_INT(o.id[0], KL_RSP_CONFIG->id);
    CHECK_INT(o.args[0][0], 0);  // not configured
    CHECK_INT(o.args[0][2], 0);  // not shut down
    CHECK_INT(o.seq[1], 0x11);
    g_soft_reset = false;
}

static void test_schedule(void)
{
    configure();
    g_now = 0x1fffffff0ULL;  // just below a 32-bit wrap
    uint32_t start = (uint32_t)(g_now + 5000000);  // 0.5 s ahead, wraps the low 32 bits
    uint32_t s[] = {cmd_id(kl_cmd_polydye_schedule), 0, start, 8466, 43690, 3, 7};
    send_cmd(s, 7);
    parse_output();
    CHECK_INT(g_sched_calls, 1);
    CHECK_INT(g_sched_start, g_now + 5000000);
    CHECK_INT(g_sched_period, 8466);
    CHECK_INT(g_sched_frac, 43690);
    CHECK_INT(g_sched_layer, 3);
    CHECK_INT(g_sched_pass, 7);
    CHECK(!kl_is_shutdown());

    // Too late: less than 1 ms ahead.
    s[2] = (uint32_t)(g_now + 5000);
    send_cmd(s, 7);
    parsed_t o = parse_output();
    CHECK_INT(o.id[0], KL_RSP_SHUTDOWN->id);
    CHECK_INT(o.args[0][1], KL_STR_PASS_LATE);

    configure();
    s[2] = (uint32_t)(g_now - 100);  // in the past
    send_cmd(s, 7);
    CHECK_INT(kl_shutdown_reason(), KL_STR_PASS_LATE);

    configure();
    s[2] = (uint32_t)(g_now + 31ULL * 10000000);
    send_cmd(s, 7);
    CHECK_INT(kl_shutdown_reason(), KL_STR_PASS_FAR);

    configure();
    g_sched_ret = KL_STR_PASS_MISSING;
    s[2] = (uint32_t)(g_now + 5000000);
    send_cmd(s, 7);
    CHECK_INT(kl_shutdown_reason(), KL_STR_PASS_MISSING);

    configure();
    uint32_t bad_oid[] = {cmd_id(kl_cmd_polydye_cancel), 4};
    send_cmd(bad_oid, 2);
    CHECK_INT(kl_shutdown_reason(), KL_STR_NO_OBJECT);

    configure();
    uint32_t mode[] = {cmd_id(kl_cmd_polydye_set_mode), 0, 0, 1};
    send_cmd(mode, 4);
    CHECK_INT(kl_shutdown_reason(), KL_STR_LIVE_REFUSED);
    parse_output();
}

static void test_host_loss(void)
{
    configure();
    // Idle but powered: host loss only powers down, no shutdown.
    g_powered = true;
    g_now += 6ULL * KL_CLOCK_FREQ;
    kl_poll();
    CHECK_INT(g_power_offs, 1);
    CHECK(!kl_is_shutdown());

    // Busy: host loss shuts down.
    configure();
    g_busy = true;
    kl_host_closed();
    kl_poll();
    CHECK(kl_is_shutdown());
    CHECK_INT(kl_shutdown_reason(), KL_STR_HOST_LOST);

    // Requested from another task.
    configure();
    kl_request_shutdown(KL_STR_PLAYER_FAULT);
    kl_poll();
    CHECK_INT(kl_shutdown_reason(), KL_STR_PLAYER_FAULT);
    parse_output();
}

static void test_bad_input(void)
{
    configure();
    uint32_t unknown[] = {90};
    send_cmd(unknown, 1);
    CHECK_INT(kl_shutdown_reason(), KL_STR_INVALID_COMMAND);

    configure();
    uint32_t truncated[] = {cmd_id(kl_cmd_polydye_schedule), 0, 5};
    send_cmd(truncated, 3);
    CHECK_INT(kl_shutdown_reason(), KL_STR_PARSER_ERROR);

    // Garbage then a valid block: the MCU naks once and resyncs on the sync byte. Four bytes are below the
    // minimum block size, so nothing happens until more data arrives.
    configure();
    uint8_t junk[] = {0x33, 0x44, 0x55, 0x7e};
    kl_receive(junk, sizeof(junk));
    parsed_t o = parse_output();
    CHECK_INT(o.count, 0);
    uint32_t c[] = {cmd_id(kl_cmd_get_clock)};
    g_host_seq = 0x11;  // configure() used 0x10
    send_cmd(c, 1);
    o = parse_output();
    CHECK_INT(o.count, 3);
    CHECK_INT(o.id[0], 0xffffffff);
    CHECK_INT(o.id[1], KL_RSP_CLOCK->id);
    CHECK_INT(o.id[2], 0xffffffff);
}

// polydye_set_template passes the template to the app; a refusal (e.g. while busy) shuts down with its reason;
// polydye_query_cartridge reports the current template and pulse.
static void test_template(void)
{
    configure();
    g_tpl = -1;
    uint32_t t[] = {cmd_id(kl_cmd_polydye_set_template), 0, 4};
    send_cmd(t, 3);
    parse_output();
    CHECK_INT(g_tpl, 4);
    CHECK(!kl_is_shutdown());

    uint32_t q[] = {cmd_id(kl_cmd_polydye_query_cartridge), 0};
    send_cmd(q, 2);
    parsed_t o = parse_output();
    CHECK_INT(o.id[0], KL_RSP_POLYDYE_CARTRIDGE->id);
    CHECK_INT(o.args[0][1], 2);
    CHECK_INT(o.args[0][2], 9);

    g_busy = true;
    t[2] = 3;
    send_cmd(t, 3);
    parse_output();
    CHECK_INT(kl_shutdown_reason(), KL_STR_TEMPLATE_REFUSED);
    CHECK_INT(g_tpl, 4);
    g_busy = false;

    // Values above 255 saturate (out of range) instead of wrapping to a valid template.
    configure();
    t[2] = 256;
    send_cmd(t, 3);
    parse_output();
    CHECK_INT(g_tpl, 255);
}

// polydye_set_pulse passes the pulse length to the app; a refusal shuts down with its reason.
static void test_pulse(void)
{
    configure();
    g_pulse = -1;
    uint32_t c[] = {cmd_id(kl_cmd_polydye_set_pulse), 0, 10};
    send_cmd(c, 3);
    parse_output();
    CHECK_INT(g_pulse, 10);
    CHECK(!kl_is_shutdown());

    g_busy = true;
    c[2] = 8;
    send_cmd(c, 3);
    parse_output();
    CHECK_INT(kl_shutdown_reason(), KL_STR_PULSE_REFUSED);
    CHECK_INT(g_pulse, 10);
    g_busy = false;

    // 268 would wrap to 12, a valid pulse; it must reach the app as out of range.
    configure();
    c[2] = 268;
    send_cmd(c, 3);
    parse_output();
    CHECK_INT(g_pulse, 255);
}

// polydye_set_fire_gap passes the gap to the app (above 255 saturates); a refusal shuts down with its reason;
// polydye_query_fire_gap reports the app's.
static void test_fire_gap(void)
{
    configure();
    g_fire_gap = -1;
    uint32_t c[] = {cmd_id(kl_cmd_polydye_set_fire_gap), 0, 20};
    send_cmd(c, 3);
    parse_output();
    CHECK_INT(g_fire_gap, 20);
    CHECK(!kl_is_shutdown());

    uint32_t q[] = {cmd_id(kl_cmd_polydye_query_fire_gap), 0};
    send_cmd(q, 2);
    parsed_t o = parse_output();
    CHECK_INT(o.id[0], KL_RSP_POLYDYE_FIRE_GAP->id);
    CHECK_INT(o.args[0][0], 0);
    CHECK_INT(o.args[0][1], 17);

    g_busy = true;
    c[2] = 0;
    send_cmd(c, 3);
    parse_output();
    CHECK_INT(kl_shutdown_reason(), KL_STR_FIRE_GAP_REFUSED);
    CHECK_INT(g_fire_gap, 20);
    g_busy = false;

    configure();
    c[2] = 276;  // would wrap to 20
    send_cmd(c, 3);
    parse_output();
    CHECK_INT(g_fire_gap, 255);
}

// polydye_query_boot reports the app's reset reason, uptime, boots, the boot before's uptime and the USB counts
// in full 32 bits, also after a shutdown.
static void test_boot(void)
{
    configure();
    g_busy = true;  // a refused fire gap shuts down
    uint32_t c[] = {cmd_id(kl_cmd_polydye_set_fire_gap), 0, 0};
    send_cmd(c, 3);
    parse_output();
    g_busy = false;
    CHECK(kl_is_shutdown());
    uint32_t b[] = {cmd_id(kl_cmd_polydye_query_boot), 0};
    send_cmd(b, 2);
    parsed_t o = parse_output();
    CHECK_INT(o.id[0], KL_RSP_POLYDYE_BOOT->id);
    CHECK_INT(o.args[0][1], 9);
    CHECK(o.args[0][2] == 4000000000u);
    CHECK_INT(o.args[0][3], 3);
    CHECK_INT(o.args[0][4], 2460);
    CHECK_INT(o.args[0][5], 2);
    CHECK_INT(o.args[0][6], 5);
}

// polydye_set_level passes line and state to the app (arguments above 255 saturate); a refusal shuts down with its
// reason; polydye_query_level reports the held line.
static void test_level(void)
{
    configure();
    uint32_t c[] = {cmd_id(kl_cmd_polydye_set_level), 0, 6, KL_PD_LEVEL_HIGH};
    send_cmd(c, 4);
    parse_output();
    CHECK_INT(g_level_line, 6);
    CHECK_INT(g_level_state, KL_PD_LEVEL_HIGH);
    CHECK(!kl_is_shutdown());

    uint32_t q[] = {cmd_id(kl_cmd_polydye_query_level), 0};
    send_cmd(q, 2);
    parsed_t o = parse_output();
    CHECK_INT(o.id[0], KL_RSP_POLYDYE_LEVEL->id);
    CHECK_INT(o.args[0][1], 6);
    CHECK_INT(o.args[0][2], KL_PD_LEVEL_HIGH);
    CHECK_INT(o.args[0][3], 299);

    c[2] = 262;  // would wrap to 6 (S1), a valid line; saturates to 255, which the app refuses
    c[3] = KL_PD_LEVEL_LOW;
    send_cmd(c, 4);
    parse_output();
    CHECK_INT(g_level_line, 255);
    CHECK_INT(kl_shutdown_reason(), KL_STR_LEVEL_REFUSED);

    configure();
    g_busy = true;
    c[2] = 0;
    c[3] = KL_PD_LEVEL_OFF;  // off is always accepted
    send_cmd(c, 4);
    parse_output();
    CHECK(!kl_is_shutdown());
    CHECK_INT(g_level_state, KL_PD_LEVEL_OFF);
    c[3] = KL_PD_LEVEL_HIGH;
    send_cmd(c, 4);
    parse_output();
    CHECK_INT(kl_shutdown_reason(), KL_STR_LEVEL_REFUSED);  // busy
    g_busy = false;
}

// polydye_spit passes the column count to the app; a refusal shuts down with its reason. polydye_spit_run adds the
// column period and an optional warm-up; a period of 0 or over 16 bits, or a warm-up without a pulse or a period, is
// refused before it reaches the app, as is a nonzero ext_words (the removed extended spit test's pulse).
static void test_spit(void)
{
    configure();
    uint32_t c[] = {cmd_id(kl_cmd_polydye_spit), 0, 2000, 3};
    send_cmd(c, 4);
    parse_output();
    CHECK_INT(g_spit, 2000);
    CHECK_INT(g_spit_pattern, 3);
    CHECK_INT(g_spit_period, 1000);
    CHECK_INT(g_spit_rq.warm_columns, 0);
    CHECK(!kl_is_shutdown());

    c[2] = 20000;
    send_cmd(c, 4);
    parse_output();
    CHECK_INT(g_spit, 20000);
    CHECK_INT(kl_shutdown_reason(), KL_STR_SPIT_REFUSED);

    configure();
    uint32_t p[] = {cmd_id(kl_cmd_polydye_spit_run), 0, 5906, 3, 0, 508, 0, 0, 0};
    send_cmd(p, 9);
    parse_output();
    CHECK_INT(g_spit, 5906);
    CHECK_INT(g_spit_pattern, 3);
    CHECK_INT(g_spit_period, 508);
    CHECK(!kl_is_shutdown());

    p[6] = 19685;  // the 10 s hardware warm-up: every 508 us, 8-word pulses
    p[7] = 8;
    p[8] = 508;
    send_cmd(p, 9);
    parse_output();
    CHECK_INT(g_spit_period, 508);
    CHECK_INT(g_spit_rq.warm_columns, 19685);
    CHECK_INT(g_spit_rq.warm_words, 8);
    CHECK_INT(g_spit_rq.warm_period_us, 508);
    CHECK(!kl_is_shutdown());

    g_spit = -1;
    p[4] = 11;
    send_cmd(p, 9);
    parse_output();
    CHECK_INT(g_spit, -1);
    CHECK_INT(kl_shutdown_reason(), KL_STR_SPIT_EXT_REMOVED);

    configure();
    p[4] = 0;
    g_spit = -1;
    p[5] = 0;
    send_cmd(p, 9);
    parse_output();
    CHECK_INT(g_spit, -1);
    CHECK_INT(kl_shutdown_reason(), KL_STR_SPIT_PERIOD_REFUSED);

    // Over 16 bits: refused, not clamped to 65535 us.
    configure();
    p[5] = 1000000;
    send_cmd(p, 9);
    parse_output();
    CHECK_INT(g_spit, -1);
    CHECK_INT(kl_shutdown_reason(), KL_STR_SPIT_PERIOD_REFUSED);

    // A warm-up without its period is refused.
    configure();
    p[5] = 508;
    p[8] = 0;
    send_cmd(p, 9);
    parse_output();
    CHECK_INT(g_spit, -1);
    CHECK_INT(kl_shutdown_reason(), KL_STR_SPIT_WARM_REFUSED);
}

// polydye_set_clock passes the choice to the app; polydye_query_clock reports it with the nominal and measured rates.
static void test_clock(void)
{
    configure();
    uint32_t c[] = {cmd_id(kl_cmd_polydye_set_clock), 0, 1};
    send_cmd(c, 3);
    parse_output();
    CHECK_INT(g_clock, 1);
    CHECK(!kl_is_shutdown());

    uint32_t q[] = {cmd_id(kl_cmd_polydye_query_clock), 0};
    send_cmd(q, 2);
    parsed_t o = parse_output();
    CHECK_INT(o.id[0], KL_RSP_POLYDYE_CLOCK->id);
    CHECK_INT(o.args[0][1], 1);
    CHECK_INT(o.args[0][2], 5714285);
    CHECK_INT(o.args[0][3], 5600000);

    c[2] = 2;  // the removed half clock: the app's reason
    send_cmd(c, 3);
    parse_output();
    CHECK_INT(g_clock, 2);
    CHECK_INT(kl_shutdown_reason(), KL_STR_CLOCK_REMOVED);

    configure();
    g_busy = true;
    c[2] = 0;
    send_cmd(c, 3);
    parse_output();
    CHECK_INT(kl_shutdown_reason(), KL_STR_CLOCK_REFUSED);
    g_busy = false;
}

// polydye_query_run reports the app's last run, also once a cartridge driver fault has shut the link down.
static void test_run_result(void)
{
    configure();
    g_run = (kl_pd_run_t){.fault = KL_STR_FAULT_NOT_READY, .columns = 17, .warm_left = 33096, .underruns = 1,
                          .overruns = 2, .late_max = 31, .fill_max = 2546};
    kl_request_shutdown(KL_STR_FAULT_NOT_READY);
    kl_poll();
    parse_output();
    CHECK(kl_is_shutdown());
    CHECK_INT(kl_shutdown_reason(), KL_STR_FAULT_NOT_READY);
    CHECK(strstr(kl_reason_str(KL_STR_FAULT_NOT_READY), "cartridge driver fault: ") != NULL);

    uint32_t q[] = {cmd_id(kl_cmd_polydye_query_run), 0};
    send_cmd(q, 2);
    parsed_t o = parse_output();
    CHECK_INT(o.id[0], KL_RSP_POLYDYE_RUN->id);
    const uint32_t want[] = {0, KL_STR_FAULT_NOT_READY, 17, 33096, 1, 2, 31, 2546};
    CHECK_INT(o.nargs[0], 8);
    for (int i = 0; i < 8; i++) {
        CHECK_INT(o.args[0][i], want[i]);
    }
}

// polydye_set_spit_random hands every field to the app; values wider than a field are refused, not truncated.
static void test_set_random(void)
{
    configure();
    g_random_calls = 0;
    uint32_t c[] = {cmd_id(kl_cmd_polydye_set_spit_random), 0, 512, 3, 2, 10, 90, 4};
    send_cmd(c, 8);
    parse_output();
    CHECK(!kl_is_shutdown());
    CHECK_INT(g_random_calls, 1);
    CHECK_INT(g_random.density, 512);
    CHECK_INT(g_random.repeat, 3);
    CHECK_INT(g_random.colors, 2);
    CHECK_INT(g_random.first, 10);
    CHECK_INT(g_random.last, 90);
    CHECK_INT(g_random.per_pulse, 4);

    c[3] = 258;  // repeat 258 would be 2 in a byte
    send_cmd(c, 8);
    parse_output();
    CHECK_INT(g_random_calls, 1);
    CHECK_INT(kl_shutdown_reason(), KL_STR_SPIT_RANDOM_REFUSED);

    configure();
    g_busy = true;
    c[3] = 3;
    send_cmd(c, 8);
    parse_output();
    CHECK_INT(kl_shutdown_reason(), KL_STR_SPIT_RANDOM_REFUSED);
    g_busy = false;
}

// polydye_prewarm hands the burst to the app, its clock extended around now; a late one starts now rather than
// shutting down. No columns, a period of 0 or over 16 bits is refused before it reaches the app, a refusal by the app
// shuts down with its reason. polydye_query_prewarm reports the app's last burst.
static void test_prewarm(void)
{
    configure();
    g_prewarm_calls = 0;
    uint32_t c[] = {cmd_id(kl_cmd_polydye_prewarm), 0, (uint32_t)(g_now + 2000000), 39370, 254};
    send_cmd(c, 5);
    parse_output();
    CHECK(!kl_is_shutdown());
    CHECK_INT(g_prewarm_calls, 1);
    CHECK(g_prewarm.start == g_now + 2000000);
    CHECK_INT(g_prewarm.columns, 39370);
    CHECK_INT(g_prewarm.period_us, 254);

    c[2] = (uint32_t)(g_now - 5000);  // the host's lookahead ran late
    send_cmd(c, 5);
    parse_output();
    CHECK(!kl_is_shutdown());
    CHECK(g_prewarm.start == g_now);

    for (int k = 0; k < 3; k++) {
        configure();
        uint32_t bad[] = {cmd_id(kl_cmd_polydye_prewarm), 0, (uint32_t)g_now, k == 0 ? 0 : 100,
                          k == 1 ? 0 : 70000};
        send_cmd(bad, 5);
        parse_output();
        CHECK_INT(g_prewarm_calls, 2);
        CHECK_INT(kl_shutdown_reason(), KL_STR_PREWARM_REFUSED);
    }
    configure();
    c[4] = 200;
    send_cmd(c, 5);
    parse_output();
    CHECK_INT(g_prewarm_calls, 3);
    CHECK_INT(kl_shutdown_reason(), KL_STR_PREWARM_REFUSED);

    g_prewarm_state = (kl_prewarm_state_t){.state = KL_BURST_CUT, .start = 123, .end = 456, .columns = 789};
    uint32_t q[] = {cmd_id(kl_cmd_polydye_query_prewarm), 0};
    send_cmd(q, 2);
    parsed_t o = parse_output();
    CHECK_INT(o.id[0], KL_RSP_POLYDYE_PREWARM_STATE->id);
    const uint32_t want[] = {0, KL_BURST_CUT, 123, 456, 789};
    CHECK_INT(o.nargs[0], 5);
    for (int i = 0; i < 5; i++) {
        CHECK_INT(o.args[0][i], want[i]);
    }
}

int main(void)
{
    test_vlq();
    test_crc();
    test_ids();
    test_identify();
    test_sequence_and_nak();
    test_config_and_shutdown();
    test_soft_reset();
    test_schedule();
    test_template();
    test_pulse();
    test_fire_gap();
    test_boot();
    test_level();
    test_spit();
    test_clock();
    test_run_result();
    test_set_random();
    test_prewarm();
    test_host_loss();
    test_bad_input();
    return test_report();
}
