// Host-test harness implementation: fakes, capture and host-side helpers.
#include "harness.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

long g_checks;
long g_failures;
static long s_tests, s_tests_failed;
static const char *s_current_test = "";

void check_failed(const char *file, int line, const char *fmt, ...)
{
    g_failures++;
    fprintf(stderr, "  FAIL [%s] %s:%d: ", s_current_test, file, line);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

void run_test(const char *name, test_fn fn)
{
    long before = g_failures;
    s_current_test = name;
    fn();
    s_tests++;
    if (g_failures != before) {
        s_tests_failed++;
        printf("FAIL %s\n", name);
    } else {
        printf("ok   %s\n", name);
    }
}

long tests_run(void) { return s_tests; }
long tests_failed(void) { return s_tests_failed; }

// ---- capture ----

#define CAP_BYTES (1u << 20)
#define CAP_BLOCKS 16384u
#define MAX_EVENTS 65536u

static uint8_t s_cap[CAP_BYTES];
static size_t s_cap_used;
static size_t s_cap_off[CAP_BLOCKS];
static size_t s_cap_len[CAP_BLOCKS];
static size_t s_cap_n;
static size_t s_cap_cursor;

char fake_events[MAX_EVENTS + 1];
size_t fake_events_len;

static void event(char c)
{
    if (fake_events_len < MAX_EVENTS) {
        fake_events[fake_events_len++] = c;
        fake_events[fake_events_len] = '\0';
    }
}

size_t out_count(void) { return s_cap_n; }

const uint8_t *out_block(size_t i, size_t *len)
{
    if (i >= s_cap_n) {
        *len = 0;
        return NULL;
    }
    *len = s_cap_len[i];
    return s_cap + s_cap_off[i];
}

size_t out_bytes(uint8_t *buf, size_t max)
{
    size_t n = s_cap_used < max ? s_cap_used : max;
    memcpy(buf, s_cap, n);
    return n;
}

void out_clear(void)
{
    s_cap_used = 0;
    s_cap_n = 0;
    s_cap_cursor = 0;
    fake_events_len = 0;
    fake_events[0] = '\0';
}

// ---- fake port ----

uint64_t fake_clock;
uint64_t fake_clock_step;
uint64_t fake_write_advance;
long fake_clock_reads;
bool fake_soft_reset = true;
int fake_reboots;

static uint64_t port_clock_now(void)
{
    fake_clock_reads++;
    uint64_t now = fake_clock;
    fake_clock += fake_clock_step;
    return now;
}

static void hex_dump(const char *what, const uint8_t *b, size_t n)
{
    fprintf(stderr, "      %s:", what);
    for (size_t i = 0; i < n; i++)
        fprintf(stderr, " %02X", b[i]);
    fputc('\n', stderr);
}

// Every block the core writes must be one complete, valid block.
static void port_write(const uint8_t *data, size_t len)
{
    g_checks++;
    bool ok = len >= 5 && len <= 64 && data[0] == len && (data[1] & 0xF0u) == 0x10u && data[len - 1] == 0x7E
              && kl_crc16_ccitt(data, len - 3) == (uint16_t)((data[len - 3] << 8) | data[len - 2]);
    if (!ok) {
        check_failed(__FILE__, __LINE__, "invalid block written (len %zu)", len);
        hex_dump("block", data, len < 80 ? len : 80);
    }
    if (s_cap_n < CAP_BLOCKS && s_cap_used + len <= CAP_BYTES) {
        memcpy(s_cap + s_cap_used, data, len);
        s_cap_off[s_cap_n] = s_cap_used;
        s_cap_len[s_cap_n] = len;
        s_cap_n++;
        s_cap_used += len;
    } else {
        check_failed(__FILE__, __LINE__, "capture buffer full");
    }
    event('W');
    fake_clock += fake_write_advance;
}

static void port_reboot(void)
{
    fake_reboots++;
    event('R');
    if (fake_soft_reset)
        kl_init(&fake_port, &fake_app);
}

const kl_port_t fake_port = {
    .clock_now = port_clock_now,
    .write = port_write,
    .reboot = port_reboot,
};

// ---- fake app ----

int fake_app_shutdowns;
int fake_power_offs;
int fake_app_other_calls;
bool fake_busy, fake_powered;
bool fake_seen_shutdown_flag;
uint16_t fake_seen_shutdown_reason;
uint16_t fake_request_in_shutdown;

static void app_shutdown(void)
{
    fake_app_shutdowns++;
    fake_seen_shutdown_flag = kl_is_shutdown();
    fake_seen_shutdown_reason = kl_shutdown_reason();
    event('S');
    if (fake_request_in_shutdown != 0) {
        uint16_t r = fake_request_in_shutdown;
        fake_request_in_shutdown = 0;
        kl_request_shutdown(r);
    }
}

static bool app_busy(void) { return fake_busy; }
static bool app_powered(void) { return fake_powered; }

static void app_power_off(void)
{
    fake_power_offs++;
    event('P');
}

static bool app_pass_info(uint16_t layer, uint16_t pass, uint16_t *columns, uint8_t *cart)
{
    (void)layer, (void)pass, (void)columns, (void)cart;
    fake_app_other_calls++;
    return false;
}
static int app_schedule(uint64_t start, uint32_t period, uint16_t frac, uint16_t layer, uint16_t pass)
{
    (void)start, (void)period, (void)frac, (void)layer, (void)pass;
    fake_app_other_calls++;
    return 0;
}
static void app_cancel(void) { fake_app_other_calls++; }
static int app_set_mode(bool boost, bool live)
{
    (void)boost, (void)live;
    fake_app_other_calls++;
    return 0;
}
static void app_status(kl_pd_status_t *st)
{
    (void)st;
    fake_app_other_calls++;
}
static int app_u8(uint8_t v)
{
    (void)v;
    fake_app_other_calls++;
    return 0;
}
static int app_set_level(uint8_t line, uint8_t state)
{
    (void)line, (void)state;
    fake_app_other_calls++;
    return 0;
}
static int app_spit(const kl_spit_t *s)
{
    (void)s;
    fake_app_other_calls++;
    return 0;
}
static void app_run_result(kl_pd_run_t *r)
{
    (void)r;
    fake_app_other_calls++;
}
static int app_set_random(const kl_random_t *r)
{
    (void)r;
    fake_app_other_calls++;
    return 0;
}
static int app_prewarm(const kl_prewarm_t *r)
{
    (void)r;
    fake_app_other_calls++;
    return 0;
}
static void app_prewarm_state(kl_prewarm_state_t *st)
{
    (void)st;
    fake_app_other_calls++;
}

const kl_app_t fake_app = {
    .pass_info = app_pass_info,
    .schedule = app_schedule,
    .cancel = app_cancel,
    .set_mode = app_set_mode,
    .status = app_status,
    .shutdown = app_shutdown,
    .busy = app_busy,
    .powered = app_powered,
    .power_off = app_power_off,
    .set_template = app_u8,
    .set_pulse = app_u8,
    .set_level = app_set_level,
    .spit = app_spit,
    .set_clock = app_u8,
    .run_result = app_run_result,
    .set_random = app_set_random,
    .prewarm = app_prewarm,
    .prewarm_state = app_prewarm_state,
    .set_fire_gap = app_u8,
};

// ---- host side ----

uint8_t h_seq;

void h_init(uint64_t clock)
{
    out_clear();
    fake_clock = clock;
    fake_clock_step = 0;
    fake_write_advance = 0;
    fake_clock_reads = 0;
    fake_soft_reset = true;
    fake_reboots = 0;
    fake_app_shutdowns = 0;
    fake_power_offs = 0;
    fake_app_other_calls = 0;
    fake_busy = false;
    fake_powered = false;
    fake_seen_shutdown_flag = false;
    fake_seen_shutdown_reason = 0;
    fake_request_in_shutdown = 0;
    h_seq = 0;
    kl_init(&fake_port, &fake_app);
}

void feed(const uint8_t *data, size_t len)
{
    kl_receive(data, len);
}

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

size_t hex_parse(const char *hex, uint8_t *out, size_t max)
{
    size_t n = 0;
    while (*hex != '\0') {
        if (*hex == ' ') {
            hex++;
            continue;
        }
        int hi = hex_digit(hex[0]);
        int lo = hi >= 0 ? hex_digit(hex[1]) : -1;
        if (lo < 0 || n >= max) {
            check_failed(__FILE__, __LINE__, "bad hex string \"%s\"", hex);
            return n;
        }
        out[n++] = (uint8_t)(hi * 16 + lo);
        hex += 2;
    }
    return n;
}

void feed_hex(const char *hex)
{
    uint8_t buf[1024];
    size_t n = hex_parse(hex, buf, sizeof(buf));
    feed(buf, n);
}

size_t make_block(uint8_t seq, const uint32_t *ints, size_t n, uint8_t *out)
{
    uint8_t *p = out + 2;
    for (size_t i = 0; i < n; i++)
        p = kl_encode_int(p, ints[i]);
    size_t len = (size_t)(p - out) + 3;
    out[0] = (uint8_t)len;
    out[1] = (uint8_t)(0x10u | (seq & 0x0Fu));
    uint16_t crc = kl_crc16_ccitt(out, len - 3);
    out[len - 3] = (uint8_t)(crc >> 8);
    out[len - 2] = (uint8_t)crc;
    out[len - 1] = 0x7E;
    return len;
}

void send_ints(const uint32_t *ints, size_t n)
{
    uint8_t blk[512];
    size_t len = make_block(h_seq, ints, n, blk);
    h_seq = (uint8_t)((h_seq + 1u) & 0x0Fu);
    feed(blk, len);
}

static void dump_capture(void)
{
    for (size_t i = 0; i < s_cap_n; i++) {
        char what[32];
        snprintf(what, sizeof(what), "out[%zu]", i);
        hex_dump(what, s_cap + s_cap_off[i], s_cap_len[i]);
    }
}

void expect_out(const char *file, int line, ...)
{
    va_list ap;
    va_start(ap, line);
    size_t i = 0;
    bool ok = true;
    const char *hex;
    while ((hex = va_arg(ap, const char *)) != NULL) {
        uint8_t want[256];
        size_t n = hex_parse(hex, want, sizeof(want));
        size_t len;
        const uint8_t *got = out_block(i, &len);
        if (got == NULL || len != n || memcmp(got, want, n) != 0) {
            if (ok)
                check_failed(file, line, "output block %zu differs", i);
            hex_dump("expected", want, n);
            ok = false;
        }
        i++;
    }
    va_end(ap);
    if (i != s_cap_n) {
        if (ok)
            check_failed(file, line, "%zu blocks written, expected %zu", s_cap_n, i);
        ok = false;
    }
    g_checks++;
    if (!ok)
        dump_capture();
    out_clear();
}

void expect_next(const char *file, int line, uint8_t seq, const uint32_t *ints, size_t n)
{
    uint8_t want[256];
    size_t wlen = make_block(seq, ints, n, want);
    size_t len;
    const uint8_t *got = out_block(s_cap_cursor, &len);
    g_checks++;
    if (got == NULL || len != wlen || memcmp(got, want, wlen) != 0) {
        check_failed(file, line, "output block %zu differs", s_cap_cursor);
        hex_dump("expected", want, wlen);
        if (got != NULL)
            hex_dump("got     ", got, len);
        else
            fprintf(stderr, "      got nothing\n");
    }
    s_cap_cursor++;
}

void expect_done(const char *file, int line)
{
    g_checks++;
    if (s_cap_cursor != s_cap_n) {
        check_failed(file, line, "%zu blocks written, %zu expected", s_cap_n, s_cap_cursor);
        dump_capture();
    }
    out_clear();
}
