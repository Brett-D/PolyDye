// CRC-16 and VLQ tests (SPEC.md 1.2, 1.4, 2.1-2.3; scenarios 7.2.1 and 7.2.2).
#include <stdio.h>

#include "harness.h"

static const char *const ack_table[16] = {
    "05 10 9E 81 7E", "05 11 8F 08 7E", "05 12 BD 93 7E", "05 13 AC 1A 7E",
    "05 14 D8 A5 7E", "05 15 C9 2C 7E", "05 16 FB B7 7E", "05 17 EA 3E 7E",
    "05 18 12 C9 7E", "05 19 03 40 7E", "05 1A 31 DB 7E", "05 1B 20 52 7E",
    "05 1C 54 ED 7E", "05 1D 45 64 7E", "05 1E 77 FF 7E", "05 1F 66 76 7E",
};

static void test_crc_vectors(void)
{
    static const struct {
        const char *in;
        uint16_t crc;
    } v[] = {
        {"31 32 33 34 35 36 37 38 39", 0x6F91}, {"", 0xFFFF}, {"05 10", 0x9E81}, {"00", 0x0F87},
        {"FF", 0x00FF}, {"41", 0x5C0A}, {"06 10 15", 0x3D57},
    };
    for (size_t i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
        uint8_t buf[16];
        size_t n = hex_parse(v[i].in, buf, sizeof(buf));
        CHECK_EQ(kl_crc16_ccitt(buf, n), v[i].crc);
    }
    uint8_t dummy = 0x55;
    CHECK_EQ(kl_crc16_ccitt(&dummy, 0), 0xFFFF);
}

// All 16 ACK/NAK blocks: computed directly, sent as ACKs and sent as NAKs by the core.
static void test_ack_nak_table(void)
{
    for (unsigned e = 0; e < 16; e++) {
        uint8_t want[5];
        hex_parse(ack_table[e], want, sizeof(want));
        uint8_t hdr[2] = {0x05, (uint8_t)(0x10 | e)};
        uint16_t crc = kl_crc16_ccitt(hdr, 2);
        CHECK_EQ(crc >> 8, want[2]);
        CHECK_EQ(crc & 0xFF, want[3]);

        // ACK: an empty block with seq e-1 is answered with E = e.
        h_init(1000000);
        for (unsigned k = 0; k < (e == 0 ? 16u : e); k++)
            SEND_EMPTY();
        size_t len;
        const uint8_t *last = out_block(out_count() - 1, &len);
        CHECK(last != NULL && len == 5 && memcmp(last, want, 5) == 0);
        out_clear();

        // NAK: an out-of-sequence block while E = e.
        h_init(1000000);
        for (unsigned k = 0; k < e; k++)
            SEND_EMPTY();
        out_clear();
        uint8_t blk[8];
        size_t n = make_block((uint8_t)(e + 1), NULL, 0, blk);
        feed(blk, n);
        EXPECT_OUT(ack_table[e]);
    }
}

static const struct {
    uint32_t v;
    const char *hex;
} encode_table[] = {
    {0u, "00"}, {1u, "01"}, {31u, "1F"}, {32u, "20"}, {95u, "5F"}, {96u, "80 60"}, {127u, "80 7F"},
    {128u, "81 00"}, {255u, "81 7F"}, {256u, "82 00"}, {1000u, "87 68"}, {4095u, "9F 7F"}, {4096u, "A0 00"},
    {12287u, "DF 7F"}, {12288u, "80 E0 00"}, {65535u, "83 FF 7F"}, {65536u, "84 80 00"},
    {1048575u, "BF FF 7F"}, {1048576u, "C0 80 00"}, {1572863u, "DF FF 7F"}, {1572864u, "80 E0 80 00"},
    {10000000u, "84 E2 AD 00"}, {16777215u, "87 FF FF 7F"}, {201326591u, "DF FF FF 7F"},
    {201326592u, "80 E0 80 80 00"}, {0x0FFFFFFFu, "80 FF FF FF 7F"}, {0x10000000u, "81 80 80 80 00"},
    {0x7FFFFFFFu, "87 FF FF FF 7F"}, {0x80000000u, "88 80 80 80 00"}, {0x80000001u, "88 80 80 80 01"},
    {0xC0000000u, "8C 80 80 80 00"}, {0xDEADBEEFu, "8D F5 B6 FD 6F"}, {4000000000u, "8E F3 AC D0 00"},
    {0xFBFFFFFFu, "8F DF FF FF 7F"}, {0xFC000000u, "E0 80 80 00"}, {0xFFEFFFFFu, "FF BF FF 7F"},
    {0xFFF00000u, "FF C0 80 00"}, {0xFFF7FFFFu, "FF DF FF 7F"}, {0xFFF80000u, "E0 80 00"},
    {0xFFFFEFFFu, "FF DF 7F"}, {0xFFFFF000u, "E0 00"}, {0xFFFFFFDFu, "FF 5F"}, {0xFFFFFFE0u, "60"},
    {0xFFFFFFFEu, "7E"}, {0xFFFFFFFFu, "7F"},
};

static void test_vlq_encode_table(void)
{
    for (size_t i = 0; i < sizeof(encode_table) / sizeof(encode_table[0]); i++) {
        uint8_t want[8];
        size_t n = hex_parse(encode_table[i].hex, want, sizeof(want));
        uint8_t buf[12];
        memset(buf, 0xA5, sizeof(buf));
        uint8_t *end = kl_encode_int(buf + 1, encode_table[i].v);
        g_checks++;
        if (end != buf + 1 + n || memcmp(buf + 1, want, n) != 0 || buf[0] != 0xA5 || buf[1 + n] != 0xA5)
            check_failed(__FILE__, __LINE__, "encode 0x%08x: expected %s", (unsigned)encode_table[i].v,
                         encode_table[i].hex);
        uint32_t back = 0x12345678u;
        const uint8_t *p = kl_parse_int(want, want + n, &back);
        CHECK(p == want + n);
        CHECK_EQ(back, encode_table[i].v);
    }
}

static void test_vlq_decode_table(void)
{
    static const struct {
        const char *hex;
        bool ok;
        uint32_t v;
    } t[] = {
        {"80 00", true, 0x00000000u}, {"80 15", true, 0x00000015u}, {"80 80 80 80 05", true, 0x00000005u},
        {"80 80 80 80 80 05", false, 0}, {"81", false, 0}, {"", false, 0}, {"5F", true, 0x5Fu},
        {"60", true, 0xFFFFFFE0u}, {"DF 7F", true, 0x00002FFFu}, {"E0 00", true, 0xFFFFF000u},
        {"FF 7F", true, 0xFFFFFFFFu}, {"88 80 80 80 00", true, 0x80000000u}, {"F8 80 80 80 00", true, 0x80000000u},
        {"9F FF FF FF 7F", true, 0xFFFFFFFFu}, {"FF FF FF FF 7F", true, 0xFFFFFFFFu},
        {"C0 80 80 80 00", true, 0x00000000u},
    };
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        uint8_t buf[8];
        size_t n = hex_parse(t[i].hex, buf, sizeof(buf));
        uint32_t v = 0;
        const uint8_t *p = kl_parse_int(buf, buf + n, &v);
        g_checks++;
        if (t[i].ok ? (p != buf + n || v != t[i].v) : p != NULL)
            check_failed(__FILE__, __LINE__, "decode \"%s\"", t[i].hex);
    }
}

// kl_parse_int never reads at or beyond end, and fails when the integer would run past it.
static void test_vlq_decode_bounds(void)
{
    uint8_t buf[8] = {0x81, 0x00, 0x7F};
    uint32_t v;
    CHECK(kl_parse_int(buf, buf + 1, &v) == NULL);   // 81 | 00: the terminating byte is beyond end
    CHECK(kl_parse_int(buf, buf, &v) == NULL);       // p == end
    CHECK(kl_parse_int(buf + 1, buf, &v) == NULL);   // p > end
    CHECK(kl_parse_int(buf, buf + 2, &v) == buf + 2);
    CHECK_EQ(v, 128);
    uint8_t five[5] = {0x80, 0x80, 0x80, 0x80, 0x80};  // five continuation bytes: a sixth would be needed
    CHECK(kl_parse_int(five, five + 5, &v) == NULL);
    for (size_t k = 1; k < 5; k++)
        CHECK(kl_parse_int(five, five + k, &v) == NULL);
}

// The spec's length rule, computed independently with 64-bit signed arithmetic.
static size_t expected_len(uint32_t u)
{
    int64_t s = (int64_t)(int32_t)u;
    int64_t scale = 1;
    for (size_t n = 1; n <= 4; n++) {
        if (-32 * scale <= s && s < 96 * scale)
            return n;
        scale *= 128;
    }
    return 5;
}

static long roundtrip_failures;

static void roundtrip(uint32_t v)
{
    uint8_t buf[8];
    uint8_t *end = kl_encode_int(buf, v);
    size_t n = (size_t)(end - buf);
    bool ok = n == expected_len(v);
    for (size_t i = 0; ok && i < n; i++)
        ok = ((buf[i] & 0x80) != 0) == (i + 1 < n);
    if (ok && n == 5)
        ok = buf[0] >= 0x80 && buf[0] <= 0x8F;
    uint32_t back = ~v;
    ok = ok && kl_parse_int(buf, end, &back) == end && back == v;
    if (!ok && roundtrip_failures++ < 10)
        check_failed(__FILE__, __LINE__, "round trip of 0x%08x", (unsigned)v);
}

static void test_vlq_roundtrip(void)
{
    roundtrip_failures = 0;
    // Range edges and their neighbours.
    static const int64_t edges[] = {
        0, 95, 96, -32, -33, 12287, 12288, -4096, -4097, 1572863, 1572864, -524288, -524289,
        201326591, 201326592, -67108864, -67108865, 0x7FFFFFFF, -0x7FFFFFFF - 1, 0x0FFFFFFF, 0x10000000,
    };
    for (size_t i = 0; i < sizeof(edges) / sizeof(edges[0]); i++)
        for (int d = -2; d <= 2; d++)
            roundtrip((uint32_t)(edges[i] + d));
    // Unsigned values 2^31 .. 2^32-1, sampled, plus the named ones.
    static const uint32_t named[] = {0x80000000u, 0xDEADBEEFu, 4000000000u, 0xFBFFFFFFu, 0xFC000000u,
                                     0xFFFFF000u, 0xFFFFFFFFu};
    for (size_t i = 0; i < sizeof(named) / sizeof(named[0]); i++)
        roundtrip(named[i]);
    for (uint64_t u = 0x80000000u; u <= 0xFFFFFFFFu; u += 65521u)
        roundtrip((uint32_t)u);
    // Random values (xorshift32), with every length well represented.
    uint32_t x = 0x9E3779B9u;
    for (long i = 0; i < 400000; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        uint32_t v = x;
        switch (i & 3) {
        case 1: v >>= 6u + (x >> 27) % 26u; break;                                // small magnitudes
        case 2: v = (uint32_t)-(int32_t)(v >> (6u + (x >> 27) % 26u)); break;    // small negatives
        default: break;
        }
        roundtrip(v);
    }
    g_checks++;
    if (roundtrip_failures != 0)
        check_failed(__FILE__, __LINE__, "%ld round-trip failures", roundtrip_failures);
}

void codec_tests(void)
{
    RUN(test_crc_vectors);
    RUN(test_ack_nak_table);
    RUN(test_vlq_encode_table);
    RUN(test_vlq_decode_table);
    RUN(test_vlq_decode_bounds);
    RUN(test_vlq_roundtrip);
}
