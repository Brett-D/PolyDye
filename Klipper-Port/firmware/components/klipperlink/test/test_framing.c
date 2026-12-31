// Framing and receiver tests (SPEC.md section 1, Appendix B.1-B.11; scenarios 7.2.3-7.2.16).
#include <stdio.h>
#include <stdlib.h>

#include "harness.h"

#define CLOCK0 1000000u
#define CLOCK_RSP_E1 "09 11 03 BD 84 40 6B 5F 7E"
#define CLOCK_RSP_E2 "09 12 03 BD 84 40 76 93 7E"
#define CLOCK_RSP_E3 "09 13 03 BD 84 40 7D D7 7E"
#define ACK1 "05 11 8F 08 7E"
#define ACK2 "05 12 BD 93 7E"
#define ACK3 "05 13 AC 1A 7E"
#define NAK0 "05 10 9E 81 7E"

// B.1
static void test_good_block(void)
{
    h_init(CLOCK0);
    feed_hex("06 10 15 3D 57 7E");
    EXPECT_OUT(CLOCK_RSP_E1, ACK1);
    EXPECT_EVENTS("");
}

// B.2
static void test_damaged_crc(void)
{
    h_init(CLOCK0);
    feed_hex("06 10 15 3D 57 7E");
    EXPECT_OUT(CLOCK_RSP_E1, ACK1);
    feed_hex("06 11 15 24 70 7E");
    EXPECT_OUT("05 11 8F 08 7E");
    feed_hex("06 11 15 24 70 7E");
    EXPECT_NO_OUT();
    feed_hex("06 11 15 24 8F 7E");
    EXPECT_OUT(CLOCK_RSP_E2, ACK2);
}

// B.3: a lost block, then duplicates and stale blocks (scenarios 5 and 6).
static void test_lost_and_duplicate_blocks(void)
{
    h_init(CLOCK0);
    feed_hex("06 10 15 3D 57 7E");
    EXPECT_OUT(CLOCK_RSP_E1, ACK1);
    feed_hex("06 12 15 0E E7 7E");
    EXPECT_OUT("05 11 8F 08 7E");
    feed_hex("06 13 15 17 3F 7E");
    EXPECT_OUT("05 11 8F 08 7E");
    feed_hex("06 11 15 24 8F 7E");
    EXPECT_OUT(CLOCK_RSP_E2, ACK2);
    feed_hex("06 12 15 0E E7 7E");
    EXPECT_OUT(CLOCK_RSP_E3, ACK3);
    feed_hex("06 13 15 17 3F 7E");
    EXPECT_OUT("09 14 03 BD 84 40 4D 0B 7E", "05 14 D8 A5 7E");
    feed_hex("06 13 15 17 3F 7E");
    EXPECT_OUT("05 14 D8 A5 7E");
    feed_hex("06 12 15 0E E7 7E");
    EXPECT_OUT("05 14 D8 A5 7E");
    feed_hex("06 14 15 5A 37 7E");
    EXPECT_OUT("09 15 03 BD 84 40 46 4F 7E", "05 15 C9 2C 7E");
}

// B.4: 18 empty blocks, seq 0..15, 0, 1.
static void test_sequence_wrap(void)
{
    static const char *const acks[16] = {
        "05 10 9E 81 7E", "05 11 8F 08 7E", "05 12 BD 93 7E", "05 13 AC 1A 7E", "05 14 D8 A5 7E",
        "05 15 C9 2C 7E", "05 16 FB B7 7E", "05 17 EA 3E 7E", "05 18 12 C9 7E", "05 19 03 40 7E",
        "05 1A 31 DB 7E", "05 1B 20 52 7E", "05 1C 54 ED 7E", "05 1D 45 64 7E", "05 1E 77 FF 7E",
        "05 1F 66 76 7E",
    };
    h_init(CLOCK0);
    for (unsigned k = 0; k < 18; k++) {
        feed_hex(acks[k % 16]);   // an empty host block with seq k is byte-identical to that ACK
        EXPECT_OUT(acks[(k + 1) % 16]);
    }
}

// B.5
static void test_several_blocks_one_read(void)
{
    h_init(CLOCK0);
    feed_hex("7E 06 10 15 3D 57 7E 7E 7E 06 11 15 24 8F 7E 06 12 15 0E E7 7E");
    EXPECT_OUT(CLOCK_RSP_E1, ACK1, CLOCK_RSP_E2, ACK2, CLOCK_RSP_E3, ACK3);
}

// B.6
static void test_garbage_then_sync(void)
{
    h_init(CLOCK0);
    feed_hex("33 44 55 7E");
    EXPECT_NO_OUT();
    feed_hex("06 10 15 3D 57 7E");
    EXPECT_OUT(NAK0, CLOCK_RSP_E1, ACK1);
}

// B.7
static void test_garbage_without_sync(void)
{
    h_init(CLOCK0);
    feed_hex("33 44 55 66 77 01");
    EXPECT_OUT(NAK0);
    feed_hex("33 44 55 66 77 01");
    EXPECT_NO_OUT();
    feed_hex("33 44 55 66 77 01");
    EXPECT_NO_OUT();
    feed_hex("7E 06 10 15 3D 57 7E");
    EXPECT_OUT(CLOCK_RSP_E1, ACK1);
    feed_hex("99 99 99 99 99 7E");
    EXPECT_OUT("05 11 8F 08 7E");
}

// More garbage and damaged blocks after a framing error send no NAK until a valid block arrives (R7), and an
// out-of-sequence block clears suppression too.
static void test_nak_suppression(void)
{
    h_init(CLOCK0);
    feed_hex("06 10 15 3D 57 00");             // missing sync: NAK, hunting
    EXPECT_OUT(NAK0);
    feed_hex("7E 06 10 15 3D 58 7E");          // hunt ends; damaged CRC: suppressed
    feed_hex("41 10 00 00 7E");                // bad length: suppressed
    feed_hex("06 20 15 8B F5 7E");             // bad sequence byte: suppressed
    EXPECT_NO_OUT();
    feed_hex("06 12 15 0E E7 7E");             // valid but out of sequence: NAK, suppression cleared
    EXPECT_OUT(NAK0);
    feed_hex("41 10 00 00 7E");                // framing error: NAK again
    EXPECT_OUT(NAK0);
    feed_hex("06 10 15 3D 57 7E");
    EXPECT_OUT(CLOCK_RSP_E1, ACK1);
}

// B.8
static void test_missing_sync_swallows_next_block(void)
{
    h_init(CLOCK0);
    feed_hex("06 10 15 3D 57 00 06 10 15 3D 57 7E");
    EXPECT_OUT(NAK0);
    feed_hex("06 10 15 3D 57 7E");
    EXPECT_OUT(CLOCK_RSP_E1, ACK1);
}

// B.9
static void test_bad_headers(void)
{
    h_init(CLOCK0);
    feed_hex("04 10 00 00 7E 06 10 15 3D 57 7E");
    EXPECT_OUT(NAK0, CLOCK_RSP_E1, ACK1);

    h_init(CLOCK0);
    feed_hex("41 10 00 00 7E 06 10 15 3D 57 7E");
    EXPECT_OUT(NAK0, CLOCK_RSP_E1, ACK1);

    h_init(CLOCK0);
    feed_hex("06 20 15 8B F5 7E");
    EXPECT_OUT(NAK0);
    feed_hex("06 10 15 3D 57 7E");
    EXPECT_OUT(CLOCK_RSP_E1, ACK1);

    // Length 0 and a sequence byte with the high nibble 0x0 and 0x9.
    h_init(CLOCK0);
    feed_hex("00 10 00 00 7E 06 00 15 00 00 7E 06 90 15 00 00 7E 06 10 15 3D 57 7E");
    EXPECT_OUT(NAK0, CLOCK_RSP_E1, ACK1);

    // The resync search starts at the candidate's second byte: a 7E there ends it at once.
    h_init(CLOCK0);
    feed_hex("33 7E 06 10 15 3D 57 7E");
    EXPECT_OUT(NAK0, CLOCK_RSP_E1, ACK1);
    h_init(CLOCK0);
    feed_hex("04 7E 06 10 15 3D 57 7E");
    EXPECT_OUT(NAK0, CLOCK_RSP_E1, ACK1);
}

// B.10: a 64-byte block of ten finalize_config, then a 65-byte one.
static void test_max_length_blocks(void)
{
    static const char *const b64 =
        "40 10 14 8D F5 B6 FD 6F 14 8D F5 B6 FD 6F 14 8D F5 B6 FD 6F 14 8D F5 B6 FD 6F 14 8D F5 B6 FD 6F "
        "14 8D F5 B6 FD 6F 14 8D F5 B6 FD 6F 14 8D F5 B6 FD 6F 14 8D F5 B6 FD 6F 14 DF FF FF 7F EA F7 7E";
    uint8_t want[80], blk[80];
    size_t n = hex_parse(b64, want, sizeof(want));
    CHECK_EQ(n, 64);
    uint32_t ints[20];
    for (unsigned i = 0; i < 9; i++) {
        ints[2 * i] = ID_FINALIZE_CONFIG;
        ints[2 * i + 1] = 0xDEADBEEFu;
    }
    ints[18] = ID_FINALIZE_CONFIG;
    ints[19] = 201326591u;
    CHECK(make_block(0, ints, 20, blk) == 64 && memcmp(blk, want, 64) == 0);

    h_init(CLOCK0);
    feed(want, n);
    EXPECT_OUT(ACK1);
    feed_hex("06 11 13 41 B9 7E");
    EXPECT_OUT("0D 12 02 01 DF FF FF 7F 00 10 0B 9D 7E", ACK2);
    CHECK(kl_is_configured());

    // 65 bytes: 10 x finalize_config 0xDEADBEEF.
    for (unsigned i = 0; i < 10; i++) {
        ints[2 * i] = ID_FINALIZE_CONFIG;
        ints[2 * i + 1] = 0xDEADBEEFu;
    }
    size_t n65 = make_block(0, ints, 20, blk);
    CHECK_EQ(n65, 65);
    CHECK(blk[0] == 0x41 && blk[62] == 0xFD && blk[63] == 0xEB && blk[64] == 0x7E);
    h_init(CLOCK0);
    feed(blk, n65);
    EXPECT_OUT(NAK0);
    CHECK(!kl_is_configured());
    feed_hex("06 10 13 58 61 7E");
    EXPECT_OUT("0A 11 02 00 00 00 10 DA 4A 7E", ACK1);
}

// B.11
static void test_zero_length_payload(void)
{
    h_init(CLOCK0);
    feed_hex("05 10 9E 81 7E");
    EXPECT_OUT(ACK1);
    feed_hex("06 11 15 24 8F 7E");
    EXPECT_OUT(CLOCK_RSP_E2, ACK2);
}

// Fewer than 5 bytes are never examined; leading and doubled sync bytes are dropped silently.
static void test_short_input_and_sync_bytes(void)
{
    h_init(CLOCK0);
    feed_hex("7E 7E 7E 7E");
    EXPECT_NO_OUT();
    feed_hex("7E 7E 7E 7E 7E 7E 7E 06 10 15 3D 57 7E 7E");
    EXPECT_OUT(CLOCK_RSP_E1, ACK1);
    feed_hex("04");          // a bad length byte after the buffered 7E: fewer than 5 bytes, nothing yet
    EXPECT_NO_OUT();
    feed_hex("10 00");
    EXPECT_NO_OUT();
    feed_hex("00 7E");       // 7E dropped, then 04 10 00 00 7E: framing error, NAK; the resync ends at this 7E
    EXPECT_OUT("05 11 8F 08 7E");
    feed(NULL, 0);
    EXPECT_NO_OUT();
    feed_hex("06 11 15 24 8F 7E");
    EXPECT_OUT(CLOCK_RSP_E2, ACK2);
}

// A sync byte inside the content (VLQ -2) and in the CRC doesn't confuse the receiver.
static void test_sync_byte_in_content(void)
{
    h_init(CLOCK0);
    SEND(ID_FINALIZE_CONFIG, 0xFFFFFFFEu, ID_GET_CONFIG);   // crc=-2 encodes as 7E
    EXPECT_NEXT(1, RID_CONFIG, 1, 0xFFFFFFFEu, 0, 16);
    EXPECT_ACK(1);
    EXPECT_DONE();
    // A damaged block whose content holds 7E: the resync stops at that 7E (R6), so only one NAK, carrying E=1.
    uint8_t blk[16];
    size_t n = make_block(1, U32S(ID_FINALIZE_CONFIG, 0xFFFFFFFEu), blk);
    blk[n - 2] ^= 0x01;
    feed(blk, n);
    EXPECT_OUT("05 11 8F 08 7E");
}

// ---- split invariance (scenario 9) ----

static size_t build_mixed_stream(uint8_t *s)
{
    size_t n = 0;
    uint8_t tmp[80];
    size_t k;
    s[n++] = 0x7E;
    n += make_block(0, U32S(ID_GET_CLOCK), s + n);
    s[n++] = 0x7E;
    s[n++] = 0x7E;
    k = make_block(1, U32S(ID_GET_CLOCK), s + n);       // damaged CRC: NAK
    s[n + k - 2] ^= 0x40;
    n += k;
    static const uint8_t garbage[] = {0x33, 0x44, 0x55, 0x66, 0x77, 0x01, 0x7E};  // suppressed, hunt, sync
    memcpy(s + n, garbage, sizeof(garbage));
    n += sizeof(garbage);
    n += make_block(1, U32S(ID_GET_UPTIME, ID_GET_CONFIG), s + n);
    n += make_block(3, U32S(ID_GET_CLOCK), s + n);      // out of sequence: NAK
    n += make_block(2, NULL, 0, s + n);                 // empty
    static const uint8_t bad_len[] = {0x04, 0x10, 0x00, 0x00, 0x7E};
    memcpy(s + n, bad_len, sizeof(bad_len));
    n += sizeof(bad_len);
    n += make_block(3, U32S(ID_IDENTIFY, 0, 10), s + n);
    n += make_block(4, U32S(ID_ALLOCATE_OIDS, 2, ID_FINALIZE_CONFIG, 0xDEADBEEFu, ID_GET_CONFIG), s + n);
    k = make_block(5, U32S(ID_GET_CLOCK), tmp);         // missing sync: swallows the next block
    tmp[k - 1] = 0x00;
    memcpy(s + n, tmp, k);
    n += k;
    n += make_block(5, U32S(ID_GET_CLOCK), s + n);
    n += make_block(5, U32S(ID_EMERGENCY_STOP, ID_GET_CLOCK, ID_POLYDYE_SET_MODE, 0, 1, 1), s + n);
    n += make_block(6, U32S(90), s + n);
    s[n++] = 0x06;   // an incomplete block at the end
    s[n++] = 0x17;
    return n;
}

static uint8_t s_ref_out[8192];
static size_t s_ref_len;
static char s_ref_events[256];

static bool same_as_reference(void)
{
    static uint8_t got[8192];
    size_t n = out_bytes(got, sizeof(got));
    return n == s_ref_len && memcmp(got, s_ref_out, n) == 0 && strcmp(fake_events, s_ref_events) == 0;
}

static void test_split_single_block(void)
{
    uint8_t blk[] = {0x06, 0x10, 0x15, 0x3D, 0x57, 0x7E};
    h_init(CLOCK0);
    for (size_t i = 0; i + 1 < sizeof(blk); i++) {
        feed(blk + i, 1);
        CHECK_EQ(out_count(), 0);
    }
    feed(blk + sizeof(blk) - 1, 1);
    EXPECT_OUT(CLOCK_RSP_E1, ACK1);
}

static void test_split_every_point(void)
{
    static uint8_t s[1024];
    size_t n = build_mixed_stream(s);

    h_init(CLOCK0);
    feed(s, n);
    s_ref_len = out_bytes(s_ref_out, sizeof(s_ref_out));
    snprintf(s_ref_events, sizeof(s_ref_events), "%s", fake_events);
    // 4 NAKs (damaged, out of sequence, bad length, missing sync), 9 ACKs and 7 responses: make sure the stream
    // really exercises what it is meant to.
    CHECK_EQ(out_count(), 20);
    CHECK_EQ(fake_app_shutdowns, 2);
    CHECK(kl_is_shutdown());

    for (size_t k = 0; k <= n; k++) {
        h_init(CLOCK0);
        feed(s, k);
        feed(s + k, n - k);
        g_checks++;
        if (!same_as_reference())
            check_failed(__FILE__, __LINE__, "split at %zu changes the output", k);
    }
    for (size_t a = 0; a <= n; a += 7) {
        for (size_t b = a; b <= n; b += 5) {
            h_init(CLOCK0);
            feed(s, a);
            feed(s + a, b - a);
            feed(s + b, n - b);
            g_checks++;
            if (!same_as_reference())
                check_failed(__FILE__, __LINE__, "splits at %zu and %zu change the output", a, b);
        }
    }

    h_init(CLOCK0);
    for (size_t i = 0; i < n; i++) {
        feed(NULL, 0);
        feed(s + i, 1);
    }
    CHECK(same_as_reference());

    srand(12345);
    for (int round = 0; round < 2000; round++) {
        h_init(CLOCK0);
        size_t pos = 0;
        while (pos < n) {
            size_t take = (size_t)rand() % 20u;
            if (take > n - pos)
                take = n - pos;
            feed(s + pos, take);
            pos += take;
        }
        g_checks++;
        if (!same_as_reference()) {
            check_failed(__FILE__, __LINE__, "random split round %d changes the output", round);
            break;
        }
    }
}

// Same check for the transcript streams of B.5-B.9.
static void test_split_transcripts(void)
{
    static const char *const streams[] = {
        "7E 06 10 15 3D 57 7E 7E 7E 06 11 15 24 8F 7E 06 12 15 0E E7 7E",
        "33 44 55 7E 06 10 15 3D 57 7E",
        "33 44 55 66 77 01 33 44 55 66 77 01 7E 06 10 15 3D 57 7E 99 99 99 99 99 7E",
        "06 10 15 3D 57 00 06 10 15 3D 57 7E 06 10 15 3D 57 7E",
        "04 10 00 00 7E 06 10 15 3D 57 7E 41 10 00 00 7E 06 20 15 8B F5 7E 06 11 15 24 8F 7E",
    };
    for (size_t i = 0; i < sizeof(streams) / sizeof(streams[0]); i++) {
        uint8_t s[128];
        size_t n = hex_parse(streams[i], s, sizeof(s));
        h_init(CLOCK0);
        feed(s, n);
        s_ref_len = out_bytes(s_ref_out, sizeof(s_ref_out));
        snprintf(s_ref_events, sizeof(s_ref_events), "%s", fake_events);
        CHECK(s_ref_len > 0);
        for (size_t k = 0; k <= n; k++) {
            h_init(CLOCK0);
            feed(s, k);
            feed(s + k, n - k);
            g_checks++;
            if (!same_as_reference())
                check_failed(__FILE__, __LINE__, "stream %zu split at %zu changes the output", i, k);
        }
        h_init(CLOCK0);
        for (size_t k = 0; k < n; k++)
            feed(s + k, 1);
        CHECK(same_as_reference());
    }
}

// Every kl_receive() call is host activity, even an empty one or one of garbage.
static void test_receive_marks_host_activity(void)
{
    h_init(CLOCK0);
    CHECK(!kl_host_seen());
    feed(NULL, 0);
    CHECK(kl_host_seen());
    h_init(CLOCK0);
    feed_hex("99");
    CHECK(kl_host_seen());
    EXPECT_NO_OUT();
}

void framing_tests(void)
{
    RUN(test_good_block);
    RUN(test_damaged_crc);
    RUN(test_lost_and_duplicate_blocks);
    RUN(test_sequence_wrap);
    RUN(test_several_blocks_one_read);
    RUN(test_garbage_then_sync);
    RUN(test_garbage_without_sync);
    RUN(test_nak_suppression);
    RUN(test_missing_sync_swallows_next_block);
    RUN(test_bad_headers);
    RUN(test_max_length_blocks);
    RUN(test_zero_length_payload);
    RUN(test_short_input_and_sync_bytes);
    RUN(test_sync_byte_in_content);
    RUN(test_split_single_block);
    RUN(test_split_every_point);
    RUN(test_split_transcripts);
    RUN(test_receive_marks_host_activity);
}
