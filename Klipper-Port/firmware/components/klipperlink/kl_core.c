// klipperlink core: Klipper MCU protocol framing, dispatch, the standard commands, shutdown handling, host
// supervision and stats. One link instance, all state static, no allocation. Written from SPEC.md (+ ADDENDUM.md).
//
// This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).
#include "klipperlink.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// External helpers that no header declares (an existing test suite declares them itself).
uint16_t kl_crc16_ccitt(const uint8_t *buf, size_t len);
uint8_t *kl_encode_int(uint8_t *p, uint32_t v);
const uint8_t *kl_parse_int(const uint8_t *p, const uint8_t *end, uint32_t *out);

_Static_assert(KL_MAX_COMMAND_PARAMS == 8, "handler argument array size");
_Static_assert(KL_FRAME_MAX_CONTENT == 59u, "block content size");
_Static_assert(KL_CONST_STATS_SUMSQ_BASE == 256, "sumsq is computed in units of 256 ticks^2");

#define VLQ_MAX_BYTES       5u
#define HOST_TIMEOUT_TICKS  ((uint64_t)KL_HOST_TIMEOUT_S * KL_CLOCK_FREQ)
#define STATS_WINDOW_TICKS  ((uint64_t)5u * KL_CLOCK_FREQ)
#define IDENTIFY_CHUNK_MAX  40u

// ---- state -----------------------------------------------------------------------------------------------------

static const kl_port_t *s_port;
static const kl_app_t *s_app;

// Receiver.
static uint8_t s_rx_buf[KL_FRAME_MAX_LEN];  // the current candidate and whatever follows it (never more than 64)
static size_t s_rx_len;
static bool s_rx_hunting;                   // discarding bytes up to and including the next sync byte
static bool s_nak_suppressed;
static uint8_t s_seq_expected;              // E: the sequence number of the next host block to accept

// Shutdown. The flag and the reason are also read from the console task: single aligned loads.
static volatile bool s_shutdown;
static volatile uint16_t s_reason;

// Shutdown requests from other tasks: the requester writes the reason, then bumps s_req_posted; kl_poll() acts
// whenever s_req_posted differs from what it last took. Nothing is cleared by the requester's side, so a request
// that lands while kl_poll() runs is seen by that poll or the next.
static volatile uint16_t s_req_reason;
static volatile uint32_t s_req_posted;
static uint32_t s_req_taken;

// Configuration.
static bool s_oids_allocated;
static uint8_t s_oid_count;
static volatile bool s_configured;
static uint32_t s_config_crc;

// Host supervision.
static volatile bool s_host_seen;
static bool s_host_closed;
static uint64_t s_last_activity;

// Stats.
static uint64_t s_stats_window_start;
static uint32_t s_stats_count;
static uint32_t s_stats_sum;
static uint32_t s_stats_sumsq;

// Set by the reset command; ends the running block and makes kl_receive() call port.reboot() after its ACK.
static bool s_reset_requested;

// ---- CRC and VLQ -----------------------------------------------------------------------------------------------

uint16_t kl_crc16_ccitt(const uint8_t *buf, size_t len)
{
    uint16_t crc = 0xFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= buf[i];
        for (int bit = 0; bit < 8; bit++) {
            if (crc & 1u)
                crc = (uint16_t)((crc >> 1) ^ 0x8408u);
            else
                crc = (uint16_t)(crc >> 1);
        }
    }
    return crc;
}

// Bytes needed for v: the smallest n with -32*128^(n-1) <= (int32)v < 96*128^(n-1), else 5. Shifting the signed
// range up by 32*128^(n-1) turns it into [0, 128^n), which wraps correctly in unsigned arithmetic.
static unsigned vlq_size(uint32_t v)
{
    uint32_t offset = 32u;
    for (unsigned n = 1; n < VLQ_MAX_BYTES; n++) {
        if ((uint32_t)(v + offset) < (offset << 2))
            return n;
        offset <<= 7;
    }
    return VLQ_MAX_BYTES;
}

uint8_t *kl_encode_int(uint8_t *p, uint32_t v)
{
    unsigned n = vlq_size(v);
    for (unsigned k = n - 1; k > 0; k--)
        *p++ = (uint8_t)(0x80u | ((v >> (7u * k)) & 0x7Fu));
    *p++ = (uint8_t)(v & 0x7Fu);
    return p;
}

const uint8_t *kl_parse_int(const uint8_t *p, const uint8_t *end, uint32_t *out)
{
    if (p == NULL || p >= end)
        return NULL;
    uint8_t b = *p++;
    uint32_t group = b & 0x7Fu;
    // A leading group of 96..127 stands for -32..-1.
    uint32_t v = group >= 96u ? group - 128u : group;
    unsigned n = 1;
    while (b & 0x80u) {
        if (n == VLQ_MAX_BYTES || p >= end)
            return NULL;
        b = *p++;
        n++;
        v = (v << 7) | (b & 0x7Fu);
    }
    *out = v;
    return p;
}

// ---- output ----------------------------------------------------------------------------------------------------

static uint64_t clock_now(void)
{
    return s_port != NULL ? s_port->clock_now() : 0u;
}

// Frames content already placed at blk[2 ..] with the current E and hands the block to port.write().
static void send_block(uint8_t *blk, size_t content_len)
{
    size_t len = content_len + KL_FRAME_MIN_LEN;
    blk[0] = (uint8_t)len;
    blk[1] = (uint8_t)(KL_FRAME_SEQ_HIGH | s_seq_expected);
    uint16_t crc = kl_crc16_ccitt(blk, len - KL_FRAME_TRAILER_LEN);
    blk[len - 3] = (uint8_t)(crc >> 8);
    blk[len - 2] = (uint8_t)(crc & 0xFFu);
    blk[len - 1] = KL_FRAME_SYNC;
    s_port->write(blk, len);
}

// ACK and NAK are the same empty block; only the moment differs.
static void send_ack_nak(void)
{
    uint8_t blk[KL_FRAME_MIN_LEN];
    send_block(blk, 0);
}

static size_t bounded_strlen(const char *s, size_t max)
{
    size_t n = 0;
    if (s != NULL)
        while (n < max && s[n] != '\0')
            n++;
    return n;
}

void kl_sendf(const kl_response_t *r, ...)
{
    if (r == NULL || s_port == NULL)
        return;

    // Pass 1: the size of everything except string bytes. Integers count at their exact encoded size; a buffer
    // that doesn't fit drops the response.
    size_t fixed = vlq_size(r->id);
    va_list ap;
    va_start(ap, r);
    for (unsigned i = 0; i < r->nparams; i++) {
        switch (r->ptypes[i]) {
        case KL_PARAM_STRING:
            (void)va_arg(ap, const char *);
            fixed += 1u;
            break;
        case KL_PARAM_BUFFER: {
            uint32_t n = va_arg(ap, uint32_t);
            (void)va_arg(ap, const uint8_t *);
            fixed += n > KL_FRAME_MAX_CONTENT ? KL_FRAME_MAX_CONTENT + 1u : 1u + (size_t)n;
            break;
        }
        case KL_PARAM_U32:
        case KL_PARAM_I32:
        case KL_PARAM_U16:
        case KL_PARAM_I16:
        case KL_PARAM_BYTE:
            fixed += vlq_size(va_arg(ap, uint32_t));
            break;
        default:  // a corrupt table: the argument types are unknown
            va_end(ap);
            return;
        }
    }
    va_end(ap);
    if (fixed > KL_FRAME_MAX_CONTENT)
        return;

    // Pass 2: encode. Strings share what is left, in order, and are truncated to fit.
    size_t room = KL_FRAME_MAX_CONTENT - fixed;
    uint8_t blk[KL_FRAME_MAX_LEN];
    uint8_t *p = kl_encode_int(blk + KL_FRAME_HEADER_LEN, r->id);
    va_start(ap, r);
    for (unsigned i = 0; i < r->nparams; i++) {
        switch (r->ptypes[i]) {
        case KL_PARAM_STRING: {
            const char *s = va_arg(ap, const char *);
            size_t n = bounded_strlen(s, room);
            *p++ = (uint8_t)n;
            if (n > 0)
                memcpy(p, s, n);
            p += n;
            room -= n;
            break;
        }
        case KL_PARAM_BUFFER: {
            uint32_t n = va_arg(ap, uint32_t);
            const uint8_t *data = va_arg(ap, const uint8_t *);
            *p++ = (uint8_t)n;
            if (n > 0)
                memcpy(p, data, n);
            p += n;
            break;
        }
        default:
            p = kl_encode_int(p, va_arg(ap, uint32_t));
            break;
        }
    }
    va_end(ap);
    send_block(blk, (size_t)(p - (blk + KL_FRAME_HEADER_LEN)));
}

// ---- shutdown ----------------------------------------------------------------------------------------------------

void kl_shutdown(uint16_t reason)
{
    if (!s_shutdown)
        s_reason = reason;
    s_shutdown = true;
    if (s_app == NULL || s_port == NULL)
        return;
    s_app->shutdown();
    kl_sendf(KL_RSP_SHUTDOWN, (uint32_t)clock_now(), (uint32_t)s_reason);
}

void kl_request_shutdown(uint16_t reason)
{
    s_req_reason = reason;
    s_req_posted = s_req_posted + 1u;
}

bool kl_is_shutdown(void)
{
    return s_shutdown;
}

uint16_t kl_shutdown_reason(void)
{
    return s_reason;
}

const char *kl_reason_str(uint16_t reason)
{
    return reason < KL_NUM_STATIC_STRINGS ? kl_static_strings[reason] : "unknown";
}

// ---- dispatch ----------------------------------------------------------------------------------------------------

static const kl_command_t *find_command(uint32_t id)
{
    for (size_t i = 0; i < KL_NUM_COMMANDS; i++)
        if (kl_commands[i].id == id)
            return &kl_commands[i];
    return NULL;
}

// Runs the commands of an accepted block. Stops early only on a decode error, an unknown id or a reset.
static void run_commands(const uint8_t *p, const uint8_t *end)
{
    uint32_t args[KL_MAX_COMMAND_PARAMS];
    while (p < end) {
        uint32_t id;
        p = kl_parse_int(p, end, &id);
        if (p == NULL) {
            kl_shutdown(KL_STR_PARSER_ERROR);
            return;
        }
        const kl_command_t *cmd = find_command(id);
        if (cmd == NULL) {
            kl_shutdown(KL_STR_INVALID_COMMAND);
            return;
        }
        memset(args, 0, sizeof(args));
        for (unsigned i = 0; i < cmd->nparams && i < KL_MAX_COMMAND_PARAMS; i++) {
            p = kl_parse_int(p, end, &args[i]);
            if (p == NULL) {
                kl_shutdown(KL_STR_PARSER_ERROR);
                return;
            }
        }
        if (s_shutdown && !(cmd->flags & KL_FLAG_IN_SHUTDOWN)) {
            kl_sendf(KL_RSP_IS_SHUTDOWN, (uint32_t)s_reason);
            continue;
        }
        cmd->handler(args);
        if (s_reset_requested)
            return;
    }
}

// ---- stats -------------------------------------------------------------------------------------------------------

static void stats_add(uint32_t t)
{
    s_stats_count++;
    s_stats_sum += t;
    if (s_stats_sumsq == UINT32_MAX)
        return;
    uint64_t q;
    if (t <= 0xFFFFu)
        q = ((uint64_t)t * t + 255u) / 256u;
    else if (t <= 0xFFFFFu)
        q = (((uint64_t)t + 255u) / 256u) * t;
    else
        q = UINT32_MAX;
    uint64_t sum = (uint64_t)s_stats_sumsq + q;
    s_stats_sumsq = sum > UINT32_MAX ? UINT32_MAX : (uint32_t)sum;
}

// ---- receiver ----------------------------------------------------------------------------------------------------

static void rx_consume(size_t n)
{
    if (n >= s_rx_len) {
        s_rx_len = 0;
        return;
    }
    memmove(s_rx_buf, s_rx_buf + n, s_rx_len - n);
    s_rx_len -= n;
}

static bool rx_header_ok(void)
{
    uint8_t len = s_rx_buf[0];
    return len >= KL_FRAME_MIN_LEN && len <= KL_FRAME_MAX_LEN
           && (s_rx_buf[1] & (uint8_t)~KL_FRAME_SEQ_MASK) == KL_FRAME_SEQ_HIGH;
}

// The number of buffered bytes the candidate needs before it can be judged.
static size_t rx_needed(void)
{
    if (s_rx_len < KL_FRAME_MIN_LEN)
        return KL_FRAME_MIN_LEN;
    if (s_rx_buf[0] != KL_FRAME_SYNC && rx_header_ok())
        return s_rx_buf[0];
    return s_rx_len;
}

// R6: NAK unless suppressed, then drop the candidate's first byte and everything up to and including the next sync
// byte; without one in the buffer, keep hunting through the bytes still to come.
static void rx_framing_error(void)
{
    if (!s_nak_suppressed)
        send_ack_nak();
    s_nak_suppressed = true;
    for (size_t i = 1; i < s_rx_len; i++) {
        if (s_rx_buf[i] == KL_FRAME_SYNC) {
            rx_consume(i + 1);
            return;
        }
    }
    s_rx_len = 0;
    s_rx_hunting = true;
}

// A valid block of len bytes at the start of the buffer. Returns false when kl_receive() must return at once.
static bool rx_valid_block(size_t len)
{
    s_nak_suppressed = false;
    if ((s_rx_buf[1] & KL_FRAME_SEQ_MASK) != s_seq_expected) {
        rx_consume(len);
        send_ack_nak();
        return true;
    }

    uint8_t content[KL_FRAME_MAX_CONTENT];
    size_t content_len = len - KL_FRAME_MIN_LEN;
    memcpy(content, s_rx_buf + KL_FRAME_HEADER_LEN, content_len);
    rx_consume(len);
    s_seq_expected = (uint8_t)((s_seq_expected + 1u) & KL_FRAME_SEQ_MASK);

    const kl_port_t *port = s_port;
    uint64_t t0 = port->clock_now();
    s_reset_requested = false;
    run_commands(content, content + content_len);
    send_ack_nak();
    uint64_t t1 = port->clock_now();
    stats_add((uint32_t)(t1 - t0));

    if (s_reset_requested) {
        s_reset_requested = false;
        port->reboot();
        return false;
    }
    return true;
}

// Judges the candidate once rx_needed() bytes are buffered. Returns false when kl_receive() must return at once.
static bool rx_examine(void)
{
    if (s_rx_buf[0] == KL_FRAME_SYNC) {
        rx_consume(1);
        return true;
    }
    if (!rx_header_ok()) {
        rx_framing_error();
        return true;
    }
    size_t len = s_rx_buf[0];
    uint16_t crc = (uint16_t)((s_rx_buf[len - 3] << 8) | s_rx_buf[len - 2]);
    if (s_rx_buf[len - 1] != KL_FRAME_SYNC || kl_crc16_ccitt(s_rx_buf, len - KL_FRAME_TRAILER_LEN) != crc) {
        rx_framing_error();
        return true;
    }
    return rx_valid_block(len);
}

void kl_receive(const uint8_t *data, size_t len)
{
    if (s_port == NULL)
        return;
    s_host_seen = true;
    s_host_closed = false;
    s_last_activity = s_port->clock_now();

    size_t i = 0;
    for (;;) {
        if (s_rx_hunting) {
            while (i < len && data[i] != KL_FRAME_SYNC)
                i++;
            if (i >= len)
                return;
            i++;
            s_rx_hunting = false;
        }
        size_t need = rx_needed();
        if (s_rx_len < need) {
            size_t take = need - s_rx_len;
            if (take > len - i)
                take = len - i;
            if (take > 0)
                memcpy(s_rx_buf + s_rx_len, data + i, take);
            s_rx_len += take;
            i += take;
            if (s_rx_len < need)
                return;
            continue;  // a complete header may now ask for more bytes
        }
        if (!rx_examine())
            return;  // reset: the rest of the input belonged to the session that was reset
    }
}

// ---- standard commands -------------------------------------------------------------------------------------------

void kl_cmd_identify(const uint32_t *args)
{
    uint32_t offset = args[0];
    uint32_t count = args[1] & 0xFFu;
    uint32_t n = 0;
    if (offset < kl_identify_size) {
        n = kl_identify_size - offset;
        if (n > count)
            n = count;
        if (n > IDENTIFY_CHUNK_MAX)
            n = IDENTIFY_CHUNK_MAX;
    }
    const uint8_t *data = n > 0 ? kl_identify_data + offset : kl_identify_data;
    kl_sendf(KL_RSP_IDENTIFY_RESPONSE, offset, n, data);
}

void kl_cmd_allocate_oids(const uint32_t *args)
{
    if (s_oids_allocated) {
        kl_shutdown(KL_STR_OIDS_ALLOCATED);
        return;
    }
    s_oids_allocated = true;
    s_oid_count = (uint8_t)(args[0] & 0xFFu);
}

void kl_cmd_get_config(const uint32_t *args)
{
    (void)args;
    kl_sendf(KL_RSP_CONFIG, (uint32_t)s_configured, s_config_crc, (uint32_t)s_shutdown, (uint32_t)KL_MOVE_COUNT);
}

void kl_cmd_finalize_config(const uint32_t *args)
{
    s_config_crc = args[0];
    s_configured = true;
}

void kl_cmd_get_clock(const uint32_t *args)
{
    (void)args;
    kl_sendf(KL_RSP_CLOCK, (uint32_t)clock_now());
}

void kl_cmd_get_uptime(const uint32_t *args)
{
    (void)args;
    uint64_t now = clock_now();
    kl_sendf(KL_RSP_UPTIME, (uint32_t)(now >> 32), (uint32_t)now);
}

void kl_cmd_emergency_stop(const uint32_t *args)
{
    (void)args;
    kl_shutdown(KL_STR_COMMAND_REQUEST);
}

void kl_cmd_clear_shutdown(const uint32_t *args)
{
    (void)args;
    if (s_shutdown)
        s_shutdown = false;
    else
        kl_shutdown(KL_STR_CLEAR_NOT_SHUTDOWN);
}

void kl_cmd_reset(const uint32_t *args)
{
    (void)args;
    if (s_app != NULL)
        s_app->shutdown();
    s_reset_requested = true;
}

// ---- configuration queries ---------------------------------------------------------------------------------------

bool kl_is_configured(void)
{
    return s_configured;
}

bool kl_oid_valid(uint8_t oid)
{
    return s_oids_allocated && !s_configured && oid < s_oid_count;
}

const kl_port_t *kl_port(void)
{
    return s_port;
}

const kl_app_t *kl_app(void)
{
    return s_app;
}

bool kl_host_seen(void)
{
    return s_host_seen;
}

// ---- lifecycle ---------------------------------------------------------------------------------------------------

void kl_init(const kl_port_t *port, const kl_app_t *app)
{
    s_port = port;
    s_app = app;

    s_rx_len = 0;
    s_rx_hunting = false;
    s_nak_suppressed = false;
    s_seq_expected = 0;

    s_shutdown = false;
    s_reason = 0;
    s_req_taken = s_req_posted;  // discard a pending request

    s_oids_allocated = false;
    s_oid_count = 0;
    s_configured = false;
    s_config_crc = 0;

    s_host_seen = false;
    s_host_closed = false;
    s_last_activity = 0;

    s_stats_count = 0;
    s_stats_sum = 0;
    s_stats_sumsq = 0;
    s_stats_window_start = clock_now();

    s_reset_requested = false;

    kl_polydye_reset();
}

void kl_host_closed(void)
{
    if (s_host_seen)
        s_host_closed = true;
}

void kl_poll(void)
{
    if (s_port == NULL || s_app == NULL)
        return;

    uint32_t posted = s_req_posted;
    if (posted != s_req_taken) {
        uint16_t reason = s_req_reason;
        s_req_taken = posted;
        kl_shutdown(reason);
    }

    // Host loss. The clock is monotonic; the now >= last test only guards against a clock that isn't.
    uint64_t now = s_port->clock_now();
    if (s_host_seen
        && (s_host_closed || (now >= s_last_activity && now - s_last_activity > HOST_TIMEOUT_TICKS))) {
        s_host_seen = false;
        s_host_closed = false;
        if (s_app->busy()) {
            if (!s_shutdown)
                kl_shutdown(KL_STR_HOST_LOST);
        } else if (s_app->powered()) {
            s_app->power_off();
        }
    }

    now = s_port->clock_now();
    if (now >= s_stats_window_start && now - s_stats_window_start >= STATS_WINDOW_TICKS) {
        s_stats_window_start = now;
        if (s_host_seen)
            kl_sendf(KL_RSP_STATS, s_stats_count, s_stats_sum, s_stats_sumsq);
        s_stats_count = 0;
        s_stats_sum = 0;
        s_stats_sumsq = 0;
    }
}
