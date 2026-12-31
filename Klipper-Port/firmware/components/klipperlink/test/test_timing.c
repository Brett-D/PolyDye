// Stats, host supervision and soft-reset tests (SPEC.md 5.7-5.9, Appendix B.15, B.17-B.19; scenarios 7.2.25-7.2.29).
#include <stdio.h>

#include "harness.h"

#define CLOCK0 1000000u
#define WINDOW 50000000u
#define CLOCK_RSP_E1 "09 11 03 BD 84 40 6B 5F 7E"
#define CLOCK_RSP_E2 "09 12 03 BD 84 40 76 93 7E"
#define ACK1 "05 11 8F 08 7E"
#define ACK2 "05 12 BD 93 7E"
#define ACK3 "05 13 AC 1A 7E"
#define NAK0 "05 10 9E 81 7E"
#define STATS_100_E1 "09 11 05 01 00 00 A6 8C 7E"

// ---- B.17: stats sums (scenario 25) ----

static void test_stats_single_block(void)
{
    static const struct {
        uint32_t t;
        const char *stats;
    } rows[] = {
        {0, "09 11 05 01 00 00 A6 8C 7E"},
        {1, "09 11 05 01 01 01 AE DD 7E"},
        {255, "0B 11 05 01 81 7F 81 7F 0B 91 7E"},
        {256, "0B 11 05 01 82 00 82 00 45 5B 7E"},
        {257, "0B 11 05 01 82 01 82 03 2D 1C 7E"},
        {65535, "0E 11 05 01 83 FF 7F 87 FF FC 01 60 EF 7E"},
        {65536, "0E 11 05 01 84 80 00 88 80 80 00 10 7B 7E"},
        {65537, "0E 11 05 01 84 80 01 88 84 82 01 5A 67 7E"},
        {1048575, "0C 11 05 01 BF FF 7F E0 00 F2 54 7E"},
        {1048576, "0B 11 05 01 C0 80 00 7F 52 7A 7E"},
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        h_init(CLOCK0);
        fake_write_advance = rows[i].t;
        SEND(ID_FINALIZE_CONFIG, 0);
        EXPECT_OUT(ACK1);
        fake_write_advance = 0;
        fake_clock = CLOCK0 + WINDOW;
        kl_poll();
        EXPECT_OUT(rows[i].stats);
    }
}

// T includes the block's response writes as well as its ACK, and is taken modulo 2^32.
static void test_stats_service_time(void)
{
    h_init(CLOCK0);
    fake_write_advance = 100;
    SEND(ID_GET_CLOCK, ID_GET_CLOCK);   // two responses and the ACK: T = 300
    out_clear();
    fake_write_advance = 0;
    fake_clock = CLOCK0 + WINDOW;
    kl_poll();
    EXPECT_NEXT(1, RID_STATS, 1, 300, 352);   // q(300) = ceil(90000 / 256) = 352
    EXPECT_DONE();

    // A service time of 2^32 + 5 ticks counts as 5.
    h_init(CLOCK0);
    fake_write_advance = 0x100000005ull;
    SEND(ID_FINALIZE_CONFIG, 0);
    out_clear();
    fake_write_advance = 0;
    fake_clock = CLOCK0 + WINDOW;
    kl_poll();
    EXPECT_NEXT(1, RID_STATS, 1, 5, 1);
    EXPECT_DONE();

    // Out-of-sequence, damaged and discarded blocks aren't measured; empty blocks are.
    h_init(CLOCK0);
    fake_write_advance = 7;
    feed_hex("06 12 15 0E E7 7E 06 11 15 24 70 7E 05 10 9E 81 7E");
    out_clear();
    fake_write_advance = 0;
    fake_clock = CLOCK0 + WINDOW;
    kl_poll();
    EXPECT_NEXT(1, RID_STATS, 1, 7, 1);
    EXPECT_DONE();
}

static void stats_run(unsigned blocks, uint32_t t, const char *stats)
{
    h_init(CLOCK0);
    fake_write_advance = t;
    long odd = 0;
    for (unsigned i = 0; i < blocks; i++) {
        fake_clock = CLOCK0;   // keep the clock inside the window
        SEND(ID_FINALIZE_CONFIG, 0);
        if (out_count() != 1)
            odd++;
        out_clear();
    }
    CHECK_EQ(odd, 0);
    fake_write_advance = 0;
    fake_clock = CLOCK0 + WINDOW;
    kl_poll();
    EXPECT_OUT(stats);
}

static void test_stats_saturation(void)
{
    stats_run(256, 65535, "0F 10 05 82 00 87 FF FE 00 F8 82 00 12 3D 7E");
    stats_run(257, 65535, "0D 11 05 82 01 88 83 FD 7F 7F AA 71 7E");
    stats_run(2, 1048575, "0C 12 05 02 80 FF FF 7E 7F CE 05 7E");
    stats_run(4097, 1048576, "0C 11 05 A0 01 C0 80 00 7F 13 90 7E");

    // A saturated sumsq stays saturated (a T=0 block adds nothing back) until the window resets.
    h_init(CLOCK0);
    fake_write_advance = 1048576;
    SEND(ID_FINALIZE_CONFIG, 0);
    fake_write_advance = 0;
    fake_clock = CLOCK0;
    SEND(ID_FINALIZE_CONFIG, 0);
    out_clear();
    fake_clock = CLOCK0 + WINDOW;
    kl_poll();
    EXPECT_NEXT(2, RID_STATS, 2, 1048576, 0xFFFFFFFFu);
    EXPECT_DONE();
    fake_write_advance = 1;
    SEND(ID_FINALIZE_CONFIG, 0);
    out_clear();
    fake_write_advance = 0;
    fake_clock = CLOCK0 + 2u * WINDOW;
    kl_poll();
    EXPECT_NEXT(3, RID_STATS, 1, 1, 1);
    EXPECT_DONE();
}

// ---- B.18: stats timing (scenario 26) ----

static void test_stats_timing(void)
{
    h_init(CLOCK0);
    fake_clock = CLOCK0 + WINDOW - 1;
    kl_poll();
    fake_clock = CLOCK0 + WINDOW;
    kl_poll();
    EXPECT_NO_OUT();
    fake_clock = 51000000u;
    feed_hex("06 10 15 3D 57 7E");
    EXPECT_OUT("0A 11 03 98 A8 E5 40 D6 A8 7E", ACK1);
    fake_clock = 51000000u + WINDOW - 1;
    kl_poll();
    EXPECT_NO_OUT();
    fake_clock = 51000000u + WINDOW;
    kl_poll();
    EXPECT_OUT(STATS_100_E1);
    fake_clock += WINDOW;
    kl_poll();
    EXPECT_NO_OUT();
    CHECK(!kl_host_seen());
    CHECK_EQ(fake_app_shutdowns + fake_power_offs, 0);
}

// The window restarts at the poll that ends it, not at the old start + 5 s; a report may have count 0.
static void test_stats_window_restart(void)
{
    h_init(CLOCK0);
    feed_hex("99");                        // host activity, no block
    fake_clock = CLOCK0 + WINDOW + 12345u;
    kl_poll();
    // More than 5 s since the host was last heard: the host-loss check runs first, so the window ends unreported.
    EXPECT_NO_OUT();

    h_init(CLOCK0);
    fake_clock = CLOCK0 + 30000000u;
    feed_hex("7E");                        // host activity only (a lone sync byte is dropped silently)
    fake_clock = CLOCK0 + WINDOW + 12345u;
    kl_poll();
    EXPECT_NEXT(0, RID_STATS, 0, 0, 0);    // seen, nothing accepted: count 0
    EXPECT_DONE();
    fake_clock = CLOCK0 + 60000000u;
    SEND(ID_FINALIZE_CONFIG, 0);
    out_clear();
    fake_clock = CLOCK0 + 2u * WINDOW + 12344u;
    kl_poll();
    EXPECT_NO_OUT();
    fake_clock = CLOCK0 + 2u * WINDOW + 12345u;
    kl_poll();
    EXPECT_NEXT(1, RID_STATS, 1, 0, 0);
    EXPECT_DONE();
}

// ---- B.19: host loss (scenario 27) ----

static void test_host_loss_busy(void)
{
    h_init(CLOCK0);
    feed_hex("06 10 15 3D 57 7E");
    EXPECT_OUT(CLOCK_RSP_E1, ACK1);
    fake_busy = true;
    fake_clock = 51000000u;
    kl_poll();
    EXPECT_OUT(STATS_100_E1);
    CHECK(kl_host_seen());
    fake_clock = 51000001u;
    kl_poll();
    EXPECT_EVENTS("SW");
    EXPECT_OUT("0B 11 06 98 A8 E5 41 07 D1 CB 7E");
    CHECK(!kl_host_seen());
    CHECK_EQ(kl_shutdown_reason(), KL_STR_HOST_LOST);
    fake_clock = 51000002u;
    kl_poll();
    EXPECT_NO_OUT();
    CHECK_EQ(fake_app_shutdowns, 1);

    // Busy and already shut down: nothing more happens.
    h_init(CLOCK0);
    SEND(ID_EMERGENCY_STOP);
    out_clear();
    fake_busy = true;
    fake_powered = true;
    fake_clock = CLOCK0 + WINDOW + 1u;
    kl_poll();
    EXPECT_NO_OUT();
    CHECK_EQ(fake_app_shutdowns, 1);
    CHECK_EQ(fake_power_offs, 0);
    CHECK_EQ(kl_shutdown_reason(), KL_STR_COMMAND_REQUEST);
    CHECK(!kl_host_seen());
}

static void test_host_loss_idle(void)
{
    // Idle and powered: power_off(), no shutdown.
    h_init(CLOCK0);
    SEND(ID_GET_CLOCK);
    out_clear();
    fake_powered = true;
    fake_clock = CLOCK0 + WINDOW;
    kl_poll();
    CHECK_EQ(fake_power_offs, 0);
    out_clear();
    fake_clock = CLOCK0 + WINDOW + 1u;
    kl_poll();
    EXPECT_EVENTS("P");
    EXPECT_NO_OUT();
    CHECK(!kl_is_shutdown());
    CHECK(!kl_host_seen());
    kl_poll();
    CHECK_EQ(fake_power_offs, 1);

    // Idle and unpowered: nothing. A later kl_receive() makes the host seen again, and a new loss fires again.
    h_init(CLOCK0);
    SEND(ID_GET_CLOCK);
    out_clear();
    fake_clock = CLOCK0 + WINDOW + 1u;
    kl_poll();
    EXPECT_NO_OUT();
    CHECK(!kl_host_seen());
    feed(NULL, 0);
    CHECK(kl_host_seen());
    fake_powered = true;
    fake_clock += WINDOW + 1u;
    kl_poll();
    EXPECT_EVENTS("P");
    out_clear();
}

static void test_host_closed(void)
{
    h_init(CLOCK0);
    feed_hex("06 10 15 3D 57 7E");
    out_clear();
    fake_powered = true;
    long reads = fake_clock_reads;
    kl_host_closed();
    EXPECT_EVENTS("");
    CHECK(fake_clock_reads - reads <= 1);
    kl_poll();
    EXPECT_EVENTS("P");
    EXPECT_NO_OUT();
    CHECK(!kl_host_seen());
    CHECK(!kl_is_shutdown());

    // Busy: a closed port shuts down at once.
    h_init(CLOCK0);
    feed_hex("06 10 15 3D 57 7E");
    out_clear();
    fake_busy = true;
    kl_host_closed();
    kl_poll();
    EXPECT_NEXT(1, RID_SHUTDOWN, CLOCK0, KL_STR_HOST_LOST);
    EXPECT_DONE();
    CHECK_EQ(kl_shutdown_reason(), KL_STR_HOST_LOST);

    // A kl_receive() between kl_host_closed() and kl_poll() cancels it.
    h_init(CLOCK0);
    feed_hex("06 10 15 3D 57 7E");
    out_clear();
    fake_powered = true;
    kl_host_closed();
    feed(NULL, 0);
    kl_poll();
    EXPECT_EVENTS("");
    CHECK(kl_host_seen());

    // Before any host byte: no effect, now or later.
    h_init(CLOCK0);
    fake_powered = true;
    fake_busy = true;
    kl_host_closed();
    kl_poll();
    EXPECT_EVENTS("");
    feed(NULL, 0);
    kl_poll();
    EXPECT_EVENTS("");
    EXPECT_NO_OUT();
    CHECK(kl_host_seen());
}

// kl_request_shutdown() calls nothing and sends nothing.
static void test_request_shutdown_is_passive(void)
{
    h_init(CLOCK0);
    long reads = fake_clock_reads;
    kl_request_shutdown(KL_STR_UPDATING);
    CHECK_EQ(fake_clock_reads, reads);
    EXPECT_EVENTS("");
    CHECK(!kl_is_shutdown());
    kl_poll();
    EXPECT_NEXT(0, RID_SHUTDOWN, CLOCK0, KL_STR_UPDATING);
    EXPECT_DONE();
}

// ---- B.15: soft reset (scenario 29) ----

static void test_soft_reset(void)
{
    h_init(CLOCK0);
    feed_hex("0B 10 12 01 1A 00 14 07 B6 CA 7E");
    EXPECT_OUT(ACK1);
    CHECK(kl_is_configured());
    int resets = stub_polydye_resets;
    feed_hex("08 11 15 19 15 0C 3F 7E 06 12 15 0E E7 7E");
    EXPECT_EVENTS("WSWR");
    EXPECT_OUT(CLOCK_RSP_E2, ACK2);
    CHECK_EQ(fake_reboots, 1);
    CHECK_EQ(fake_app_shutdowns, 1);
    CHECK_EQ(stub_polydye_resets, resets + 1);
    CHECK(!kl_is_configured());
    CHECK(!kl_oid_valid(0));
    CHECK(!kl_host_seen());
    CHECK(!kl_is_shutdown());
    feed_hex("06 12 13 6B D1 7E");
    EXPECT_OUT(NAK0);
    feed_hex("06 10 13 58 61 7E");
    EXPECT_OUT("0A 11 02 00 00 00 10 DA 4A 7E", ACK1);

    feed_hex("06 11 17 07 9D 7E");
    EXPECT_EVENTS("SWW");
    EXPECT_OUT("0A 12 06 BD 84 40 01 39 D7 7E", ACK2);
    feed_hex("06 12 19 C4 8B 7E");
    EXPECT_EVENTS("SWR");
    EXPECT_OUT(ACK3);
    CHECK(fake_seen_shutdown_flag);                 // reset's app.shutdown() ran while still shut down
    CHECK_EQ(fake_seen_shutdown_reason, KL_STR_COMMAND_REQUEST);
    CHECK(!kl_is_shutdown());
    CHECK_EQ(kl_shutdown_reason(), 0);
}

// The rest of the read, partial blocks included, belongs to the old session and is dropped.
static void test_soft_reset_drops_input(void)
{
    uint8_t s[64];
    size_t n;

    h_init(CLOCK0);
    n = make_block(0, U32S(ID_RESET), s);       // reset (seq 0), then the start of a get_clock block
    s[n++] = 0x06;
    s[n++] = 0x10;
    s[n++] = 0x15;
    feed(s, n);
    EXPECT_EVENTS("SWR");
    EXPECT_OUT(ACK1);
    feed_hex("3D 57 7E");                        // the rest of that block: three bytes of garbage now
    EXPECT_NO_OUT();
    feed_hex("06 10 15 3D 57 7E");
    EXPECT_OUT(NAK0, CLOCK_RSP_E1, ACK1);

    // A pending shutdown request, the stats and NAK suppression are cleared too.
    h_init(CLOCK0);
    fake_write_advance = 100;
    feed_hex("06 10 15 3D 57 7E 33 44 55 66 77 01");   // accepted, then a framing error: NAK, hunting
    out_clear();
    fake_write_advance = 0;
    kl_request_shutdown(KL_STR_UPDATING);
    s[0] = 0x7E;                                     // ends the hunt
    n = 1 + make_block(1, U32S(ID_RESET), s + 1);
    feed(s, n);
    EXPECT_OUT(ACK2);
    uint64_t reset_clock = fake_clock;
    kl_poll();
    EXPECT_NO_OUT();
    CHECK(!kl_is_shutdown());
    feed_hex("33 44 55 66 77 01");                   // framing error after a reset: NAK again
    EXPECT_OUT(NAK0);
    feed_hex("7E 06 10 15 3D 57 7E");
    out_clear();
    fake_clock = reset_clock + WINDOW;
    kl_poll();
    EXPECT_NEXT(1, RID_STATS, 1, 0, 0);
    EXPECT_DONE();
}

// reboot() that restarts the chip never returns; one that returns without kl_init() leaves the state unspecified
// but must stay memory-safe. Nothing after the reset is processed in either case.
static void test_hard_reset(void)
{
    uint8_t s[64];
    h_init(CLOCK0);
    fake_soft_reset = false;
    size_t n = make_block(0, U32S(ID_RESET, ID_GET_CLOCK), s);
    n += make_block(1, U32S(ID_GET_CLOCK), s + n);
    feed(s, n);
    EXPECT_EVENTS("SWR");
    EXPECT_OUT(ACK1);
    CHECK_EQ(fake_reboots, 1);
    feed_hex("06 11 15 24 8F 7E 06 12 15 0E E7 7E 7E 7E");
    kl_poll();
    out_clear();
    h_init(CLOCK0);
    feed_hex("06 10 15 3D 57 7E");
    EXPECT_OUT(CLOCK_RSP_E1, ACK1);
}

void timing_tests(void)
{
    RUN(test_stats_single_block);
    RUN(test_stats_service_time);
    RUN(test_stats_saturation);
    RUN(test_stats_timing);
    RUN(test_stats_window_restart);
    RUN(test_host_loss_busy);
    RUN(test_host_loss_idle);
    RUN(test_host_closed);
    RUN(test_request_shutdown_is_passive);
    RUN(test_soft_reset);
    RUN(test_soft_reset_drops_input);
    RUN(test_hard_reset);
}
