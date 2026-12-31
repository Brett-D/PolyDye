// Host-test harness: fake port and app, output capture, host-side block helpers and a minimal check framework.
#ifndef HARNESS_H
#define HARNESS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "klipperlink.h"

// Helpers exported by kl_core.c without a header.
uint16_t kl_crc16_ccitt(const uint8_t *buf, size_t len);
uint8_t *kl_encode_int(uint8_t *p, uint32_t v);
const uint8_t *kl_parse_int(const uint8_t *p, const uint8_t *end, uint32_t *out);

// ---- checks ----
extern long g_checks;
extern long g_failures;
void check_failed(const char *file, int line, const char *fmt, ...);

#define CHECK(cond)                                                                                                 \
    do {                                                                                                            \
        g_checks++;                                                                                                 \
        if (!(cond))                                                                                                \
            check_failed(__FILE__, __LINE__, "%s", #cond);                                                          \
    } while (0)

#define CHECK_EQ(a, b)                                                                                              \
    do {                                                                                                            \
        unsigned long long a_ = (unsigned long long)(a), b_ = (unsigned long long)(b);                              \
        g_checks++;                                                                                                 \
        if (a_ != b_)                                                                                               \
            check_failed(__FILE__, __LINE__, "%s == %s (0x%llx != 0x%llx)", #a, #b, a_, b_);                        \
    } while (0)

typedef void (*test_fn)(void);
void run_test(const char *name, test_fn fn);
long tests_run(void);
long tests_failed(void);
#define RUN(fn) run_test(#fn, fn)

// ---- fake port and app ----
extern uint64_t fake_clock;          // clock_now() returns this
extern uint64_t fake_clock_step;     // added to fake_clock after every clock_now() (default 0)
extern uint64_t fake_write_advance;  // added to fake_clock after every write()
extern long fake_clock_reads;
extern bool fake_soft_reset;         // reboot() calls kl_init() (default true)
extern int fake_reboots;
extern int fake_app_shutdowns;
extern int fake_power_offs;
extern int fake_app_other_calls;     // calls to app members the core must never use
extern bool fake_busy, fake_powered;
extern bool fake_seen_shutdown_flag;      // kl_is_shutdown() inside the last app.shutdown()
extern uint16_t fake_seen_shutdown_reason; // kl_shutdown_reason() inside the last app.shutdown()
extern uint16_t fake_request_in_shutdown;  // if non-zero, the next app.shutdown() calls kl_request_shutdown(it)
extern char fake_events[];           // 'W' write, 'S' app.shutdown, 'R' reboot, 'P' power_off
extern size_t fake_events_len;
extern const kl_port_t fake_port;
extern const kl_app_t fake_app;

// ---- polydye stub ----
extern int stub_polydye_resets;
extern int stub_handler_calls;
extern char stub_last_handler[48];
extern uint32_t stub_last_args[KL_MAX_COMMAND_PARAMS];

// ---- capture ----
size_t out_count(void);
const uint8_t *out_block(size_t i, size_t *len);
size_t out_bytes(uint8_t *buf, size_t max);  // all captured blocks, concatenated
void out_clear(void);                       // forgets captured blocks and events

// ---- host side ----
void h_init(uint64_t clock);                 // reset the fakes, set the clock, kl_init()
void feed(const uint8_t *data, size_t len);
void feed_hex(const char *hex);
size_t hex_parse(const char *hex, uint8_t *out, size_t max);
size_t make_block(uint8_t seq, const uint32_t *ints, size_t n, uint8_t *out);
extern uint8_t h_seq;                        // next host sequence number used by SEND() / send_ints()
void send_ints(const uint32_t *ints, size_t n);   // one block of n integers with h_seq, then h_seq++

#define U32S(...) ((const uint32_t[]){__VA_ARGS__}), (sizeof((const uint32_t[]){__VA_ARGS__}) / sizeof(uint32_t))
#define SEND(...) send_ints(U32S(__VA_ARGS__))
#define SEND_EMPTY() send_ints(NULL, 0)

// Compares all captured blocks with the hex strings given (one string per block) and clears the capture.
void expect_out(const char *file, int line, ...);
#define EXPECT_OUT(...) expect_out(__FILE__, __LINE__, __VA_ARGS__, (const char *)NULL)
#define EXPECT_NO_OUT() expect_out(__FILE__, __LINE__, (const char *)NULL)

// Compares the next captured block (from a read cursor) with a block framed with seq around n integers.
void expect_next(const char *file, int line, uint8_t seq, const uint32_t *ints, size_t n);
#define EXPECT_NEXT(seq, ...) expect_next(__FILE__, __LINE__, (uint8_t)(seq), U32S(__VA_ARGS__))
#define EXPECT_ACK(seq) expect_next(__FILE__, __LINE__, (uint8_t)(seq), NULL, 0)
// Checks that the cursor reached the last captured block, then clears the capture.
void expect_done(const char *file, int line);
#define EXPECT_DONE() expect_done(__FILE__, __LINE__)

#define EXPECT_EVENTS(s)                                                                                            \
    do {                                                                                                            \
        g_checks++;                                                                                                 \
        if (strcmp(fake_events, (s)) != 0)                                                                          \
            check_failed(__FILE__, __LINE__, "events \"%s\", expected \"%s\"", fake_events, (s));                   \
    } while (0)

// ---- message ids (SPEC.md Appendix A) ----
enum {
    RID_IDENTIFY_RESPONSE = 0u, RID_CONFIG = 2u, RID_CLOCK = 3u, RID_UPTIME = 4u, RID_STATS = 5u, RID_SHUTDOWN = 6u,
    RID_IS_SHUTDOWN = 7u, RID_STARTING = 8u,
};
enum {
    ID_IDENTIFY = 1u, ID_ALLOCATE_OIDS = 18u, ID_GET_CONFIG = 19u, ID_FINALIZE_CONFIG = 20u, ID_GET_CLOCK = 21u,
    ID_GET_UPTIME = 22u, ID_EMERGENCY_STOP = 23u, ID_CLEAR_SHUTDOWN = 24u, ID_RESET = 25u, ID_CONFIG_POLYDYE = 26u,
    ID_POLYDYE_QUERY = 27u, ID_POLYDYE_SET_MODE = 29u, ID_POLYDYE_SPIT_RUN = 36u, ID_POLYDYE_CANCEL = 41u,
};

// ---- test groups ----
void codec_tests(void);
void framing_tests(void);
void dispatch_tests(void);
void timing_tests(void);

#endif
