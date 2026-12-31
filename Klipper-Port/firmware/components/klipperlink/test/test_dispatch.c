// Dispatch, standard command, shutdown and kl_sendf tests (SPEC.md sections 3, 5.1-5.6, 6.3, 4.7; Appendix A,
// B.12-B.16, B.20; scenarios 7.2.17-7.2.24 and 7.2.30).
#include <stdio.h>

#include "harness.h"

#define CLOCK0 1000000u
#define CLOCK_RSP_E1 "09 11 03 BD 84 40 6B 5F 7E"
#define CLOCK_RSP_E2 "09 12 03 BD 84 40 76 93 7E"
#define ACK1 "05 11 8F 08 7E"
#define ACK2 "05 12 BD 93 7E"
#define ACK3 "05 13 AC 1A 7E"
#define SHUTDOWN_R1_E1 "0A 11 06 BD 84 40 01 35 AA 7E"
#define SHUTDOWN_R2_E1 "0A 11 06 BD 84 40 02 07 31 7E"
#define SHUTDOWN_R3_E1 "0A 11 06 BD 84 40 03 16 B8 7E"

// Frames raw content as a block (host-side reference).
static size_t frame(uint8_t seq, const uint8_t *content, size_t n, uint8_t *out)
{
    out[0] = (uint8_t)(n + 5);
    out[1] = (uint8_t)(0x10u | seq);
    memcpy(out + 2, content, n);
    uint16_t crc = kl_crc16_ccitt(out, n + 2);
    out[n + 2] = (uint8_t)(crc >> 8);
    out[n + 3] = (uint8_t)crc;
    out[n + 4] = 0x7E;
    return n + 5;
}

static bool block_is(size_t i, const uint8_t *want, size_t n)
{
    size_t len;
    const uint8_t *got = out_block(i, &len);
    return got != NULL && len == n && memcmp(got, want, n) == 0;
}

// ---- tables (Appendix A, 4.7) ----

static void test_tables(void)
{
    static const struct {
        uint8_t id;
        bool in_shutdown;
        uint8_t nparams;
    } cmds[] = {
        {1, 1, 2}, {18, 0, 1}, {19, 1, 0}, {20, 0, 1}, {21, 1, 0}, {22, 1, 0}, {23, 1, 0}, {24, 1, 0}, {25, 1, 0},
        {26, 0, 1}, {27, 1, 1}, {28, 1, 3}, {29, 0, 3}, {30, 0, 2}, {31, 0, 2}, {32, 1, 1}, {33, 0, 3}, {34, 1, 1},
        {35, 0, 3}, {36, 0, 8}, {37, 0, 7}, {38, 0, 2}, {39, 1, 1}, {40, 0, 6}, {41, 1, 1}, {42, 1, 1}, {43, 0, 4},
        {44, 1, 1}, {45, 0, 2}, {46, 1, 1}, {47, 1, 1},
    };
    static const uint8_t rsp_params[] = {2, 4, 1, 2, 3, 2, 1, 0, 8, 6, 3, 4, 4, 8, 5, 2, 7};
    CHECK_EQ(KL_NUM_COMMANDS, 31);
    CHECK_EQ(KL_NUM_RESPONSES, 17);
    CHECK_EQ(KL_NUM_STATIC_STRINGS, 49);
    CHECK_EQ(KL_MAX_COMMAND_PARAMS, 8);
    for (size_t i = 0; i < KL_NUM_COMMANDS; i++) {
        CHECK_EQ(kl_commands[i].id, cmds[i].id);
        CHECK_EQ(kl_commands[i].flags, cmds[i].in_shutdown ? KL_FLAG_IN_SHUTDOWN : 0u);
        CHECK_EQ(kl_commands[i].nparams, cmds[i].nparams);
        for (size_t k = 0; k < kl_commands[i].nparams; k++)
            CHECK(kl_commands[i].ptypes[k] >= KL_PARAM_U32 && kl_commands[i].ptypes[k] <= KL_PARAM_BYTE);
        for (size_t r = 0; r < KL_NUM_RESPONSES; r++)
            CHECK(kl_commands[i].id != kl_responses[r].id);
    }
    for (size_t i = 0; i < KL_NUM_RESPONSES; i++) {
        CHECK_EQ(kl_responses[i].id, i == 0 ? 0 : i + 1);
        CHECK_EQ(kl_responses[i].nparams, rsp_params[i]);
    }
    CHECK(kl_commands[0].handler == kl_cmd_identify);
    CHECK(kl_commands[1].handler == kl_cmd_allocate_oids);
    CHECK(kl_commands[2].handler == kl_cmd_get_config);
    CHECK(kl_commands[3].handler == kl_cmd_finalize_config);
    CHECK(kl_commands[4].handler == kl_cmd_get_clock);
    CHECK(kl_commands[5].handler == kl_cmd_get_uptime);
    CHECK(kl_commands[6].handler == kl_cmd_emergency_stop);
    CHECK(kl_commands[7].handler == kl_cmd_clear_shutdown);
    CHECK(kl_commands[8].handler == kl_cmd_reset);
    CHECK(kl_commands[9].handler == kl_cmd_config_polydye);
    CHECK(kl_commands[30].handler == kl_cmd_polydye_query_boot);
    CHECK(KL_RSP_IDENTIFY_RESPONSE == &kl_responses[0]);
    CHECK(KL_RSP_IDENTIFY_RESPONSE->ptypes[0] == KL_PARAM_U32);
    CHECK(KL_RSP_IDENTIFY_RESPONSE->ptypes[1] == KL_PARAM_BUFFER);
    CHECK(KL_RSP_POLYDYE_BOOT == &kl_responses[16]);
    CHECK_EQ(KL_RSP_SHUTDOWN->id, RID_SHUTDOWN);
    CHECK_EQ(KL_RSP_IS_SHUTDOWN->id, RID_IS_SHUTDOWN);
    CHECK_EQ(KL_STR_COMMAND_REQUEST, 1);
    CHECK_EQ(KL_STR_HOST_LOST, 7);
    CHECK_EQ(KL_STR_PLAYER_FAULT, 17);
    CHECK_EQ(KL_STR_FIRE_GAP_REFUSED, 48);
#if KL_CONST_CLOCK_FREQ != 10000000
#error "KL_CONST_CLOCK_FREQ must be usable in #if"
#endif
    _Static_assert(KL_CONST_STATS_SUMSQ_BASE == 256, "KL_CONST_* in _Static_assert");
    CHECK_EQ(KL_CONST_POLYDYE_FIRE_GAP_MAX, 48);
    CHECK_EQ(KL_CLOCK_FREQ, 10000000u);
}

static void test_reason_str(void)
{
    CHECK(strcmp(kl_reason_str(0), "none") == 0);
    CHECK(strcmp(kl_reason_str(KL_STR_COMMAND_REQUEST), "Command request") == 0);
    CHECK(strcmp(kl_reason_str(KL_STR_NO_FAULT), "none") == 0);
    CHECK(strcmp(kl_reason_str(KL_STR_PLAYER_FAULT), "polydye: cartridge driver fault") == 0);
    CHECK(kl_reason_str(KL_NUM_STATIC_STRINGS - 1) == kl_static_strings[KL_NUM_STATIC_STRINGS - 1]);
    CHECK(strcmp(kl_reason_str(KL_NUM_STATIC_STRINGS), "unknown") == 0);
    CHECK(strcmp(kl_reason_str(0xFFFF), "unknown") == 0);
}

// ---- B.12: unknown commands, truncated parameters, msgid encodings (scenarios 17, 18) ----

static void test_unknown_command(void)
{
    h_init(CLOCK0);
    feed_hex("08 10 15 5A 15 7C 8A 7E");
    EXPECT_EVENTS("WSWW");
    EXPECT_OUT(CLOCK_RSP_E1, SHUTDOWN_R2_E1, ACK1);
    CHECK(kl_is_shutdown());
    CHECK_EQ(kl_shutdown_reason(), KL_STR_INVALID_COMMAND);
    CHECK(fake_seen_shutdown_flag);
    CHECK_EQ(fake_seen_shutdown_reason, KL_STR_INVALID_COMMAND);
    feed_hex("06 11 15 24 8F 7E");
    EXPECT_OUT(CLOCK_RSP_E2, ACK2);

    static const char *const unknown[] = {"06 10 00 7A 7B 7E", "07 10 82 2C 85 87 7E", "07 10 82 15 29 C5 7E"};
    for (size_t i = 0; i < 3; i++) {
        h_init(CLOCK0);
        feed_hex(unknown[i]);
        EXPECT_OUT(SHUTDOWN_R2_E1, ACK1);
        CHECK_EQ(fake_app_shutdowns, 1);
    }
    // Ids that are unassigned, response ids and large values are all unknown; the rest of the block is skipped.
    static const uint32_t ids[] = {0, 2, 8, 17, 48, 95, 96, 255, 256, 0xFFFFFFFFu};
    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
        h_init(CLOCK0);
        SEND(ids[i], ID_POLYDYE_QUERY, 0);
        EXPECT_OUT(SHUTDOWN_R2_E1, ACK1);
        CHECK_EQ(stub_handler_calls, 0);
    }
}

static void test_truncated_parameters(void)
{
    h_init(CLOCK0);
    feed_hex("07 10 15 14 6C 19 7E");
    EXPECT_EVENTS("WSWW");
    EXPECT_OUT(CLOCK_RSP_E1, SHUTDOWN_R3_E1, ACK1);
    CHECK_EQ(kl_shutdown_reason(), KL_STR_PARSER_ERROR);
    CHECK(!kl_is_configured());

    h_init(CLOCK0);
    feed_hex("0B 10 80 80 80 80 80 15 0B BC 7E");
    EXPECT_EVENTS("SWW");
    EXPECT_OUT(SHUTDOWN_R3_E1, ACK1);

    h_init(CLOCK0);
    feed_hex("07 10 80 15 1A 75 7E");
    EXPECT_OUT(CLOCK_RSP_E1, ACK1);
    CHECK(!kl_is_shutdown());

    // A msgid truncated at the end of the content; a parameter VLQ of 6 bytes; a truncated parameter VLQ.
    static const char *const contents[] = {"15 81", "14 80 80 80 80 80 05", "14 8D F5"};
    for (size_t i = 0; i < 3; i++) {
        uint8_t c[16], blk[32];
        size_t n = hex_parse(contents[i], c, sizeof(c));
        h_init(CLOCK0);
        feed(blk, frame(0, c, n, blk));
        if (i == 0)
            EXPECT_OUT(CLOCK_RSP_E1, SHUTDOWN_R3_E1, ACK1);
        else
            EXPECT_OUT(SHUTDOWN_R3_E1, ACK1);
        CHECK(!kl_is_configured());
    }

    // Extra bytes after a command are the next command; 5-byte parameters with ignored high bits are accepted.
    h_init(CLOCK0);
    SEND(ID_GET_CLOCK, ID_FINALIZE_CONFIG, 5, 7);
    EXPECT_OUT(CLOCK_RSP_E1, "0A 11 06 BD 84 40 02 07 31 7E", ACK1);
    CHECK(kl_is_configured());
    h_init(CLOCK0);
    uint8_t c[16], blk[32];
    size_t n = hex_parse("14 FF FF FF FF 7F 13", c, sizeof(c));   // finalize_config FF FF FF FF 7F, get_config
    feed(blk, frame(0, c, n, blk));
    EXPECT_NEXT(1, RID_CONFIG, 1, 0xFFFFFFFFu, 0, 16);
    EXPECT_ACK(1);
    EXPECT_DONE();
}

// ---- B.13: IN_SHUTDOWN, and handler shutdowns don't stop the block (scenario 19) ----

static void test_in_shutdown_flag(void)
{
    h_init(CLOCK0);
    feed_hex("0B 10 17 1D 00 01 01 15 FC 54 7E");
    EXPECT_EVENTS("SWWWW");
    EXPECT_OUT(SHUTDOWN_R1_E1, "07 11 07 01 D7 C8 7E", CLOCK_RSP_E1, ACK1);
    CHECK_EQ(stub_handler_calls, 0);
    feed_hex("08 11 1A 00 15 04 71 7E");
    EXPECT_OUT("07 12 07 01 38 AC 7E", CLOCK_RSP_E2, ACK2);
    CHECK_EQ(stub_handler_calls, 0);

    h_init(CLOCK0);
    feed_hex("0C 10 1A 00 1D 00 01 01 15 C5 CD 7E");
    EXPECT_EVENTS("SWWWW");
    EXPECT_OUT("0A 11 06 BD 84 40 05 73 8E 7E", "07 11 07 05 91 EC 7E", CLOCK_RSP_E1, ACK1);
    CHECK_EQ(stub_handler_calls, 1);   // config_polydye ran (and failed); set_mode was refused
    CHECK(strcmp(stub_last_handler, "config_polydye") == 0);
    CHECK_EQ(kl_shutdown_reason(), KL_STR_BAD_OID);
}

// Every command with the flag runs while shut down, every other is refused with is_shutdown after being decoded.
static void test_in_shutdown_every_command(void)
{
    for (size_t i = 0; i < KL_NUM_COMMANDS; i++) {
        h_init(CLOCK0);
        SEND(ID_EMERGENCY_STOP);
        out_clear();
        stub_handler_calls = 0;
        uint32_t ints[1 + KL_MAX_COMMAND_PARAMS] = {kl_commands[i].id};
        send_ints(ints, 1u + kl_commands[i].nparams);
        size_t len;
        const uint8_t *b = out_block(0, &len);
        bool refused = b != NULL && len == 7 && b[2] == RID_IS_SHUTDOWN && b[3] == KL_STR_COMMAND_REQUEST;
        g_checks++;
        if (refused == ((kl_commands[i].flags & KL_FLAG_IN_SHUTDOWN) != 0))
            check_failed(__FILE__, __LINE__, "command id %u while shut down", (unsigned)kl_commands[i].id);
        if (refused)
            CHECK_EQ(stub_handler_calls, 0);
        // A refused command that is truncated is still a parse error.
        if (!(kl_commands[i].flags & KL_FLAG_IN_SHUTDOWN) && kl_commands[i].nparams > 0) {
            out_clear();
            send_ints(ints, kl_commands[i].nparams);
            b = out_block(0, &len);
            CHECK(b != NULL && b[2] == RID_SHUTDOWN && b[len - 4] == KL_STR_COMMAND_REQUEST);
        }
    }
}

// Handlers get every decoded parameter, unreduced: sign-extended negatives and over-width values (2.4, 3.7).
static void test_handler_arguments(void)
{
    h_init(CLOCK0);
    SEND(ID_ALLOCATE_OIDS, 1);
    SEND(ID_POLYDYE_SPIT_RUN, 300, 0xFFFFFFFFu, 2, 3, 0x80000000u, 65536, 0xDEADBEEFu, 8);
    CHECK(strcmp(stub_last_handler, "polydye_spit_run") == 0);
    static const uint32_t want[8] = {300, 0xFFFFFFFFu, 2, 3, 0x80000000u, 65536, 0xDEADBEEFu, 8};
    CHECK(memcmp(stub_last_args, want, sizeof(want)) == 0);
    SEND(ID_POLYDYE_CANCEL, 7);
    CHECK(strcmp(stub_last_handler, "polydye_cancel") == 0);
    CHECK_EQ(stub_last_args[0], 7);
}

// ---- B.14: shutdown storm and clear_shutdown (scenarios 20, 21, 28) ----

static void test_shutdown_storm(void)
{
    h_init(CLOCK0);
    feed_hex("08 10 17 17 17 1C 3E 7E");
    EXPECT_EVENTS("SWSWSWW");
    EXPECT_OUT(SHUTDOWN_R1_E1, SHUTDOWN_R1_E1, SHUTDOWN_R1_E1, ACK1);
    CHECK_EQ(fake_app_shutdowns, 3);

    kl_request_shutdown(17);
    kl_request_shutdown(19);
    EXPECT_NO_OUT();
    kl_poll();
    EXPECT_EVENTS("SW");
    EXPECT_OUT(SHUTDOWN_R1_E1);
    kl_poll();
    EXPECT_NO_OUT();
    CHECK_EQ(fake_app_shutdowns, 4);

    feed_hex("0D 11 1D 00 01 01 1D 00 01 01 75 C9 7E");
    EXPECT_OUT("07 12 07 01 38 AC 7E", "07 12 07 01 38 AC 7E", ACK2);
    feed_hex("06 12 5A B4 14 7E");
    EXPECT_EVENTS("SWW");
    EXPECT_OUT("0A 13 06 BD 84 40 01 3D FC 7E", ACK3);
    CHECK_EQ(kl_shutdown_reason(), KL_STR_COMMAND_REQUEST);
}

static void test_clear_shutdown(void)
{
    h_init(CLOCK0);
    feed_hex("06 10 18 E6 B2 7E");
    EXPECT_EVENTS("SWW");
    EXPECT_OUT("0A 11 06 BD 84 40 06 41 15 7E", ACK1);
    feed_hex("06 11 13 41 B9 7E");
    EXPECT_OUT("0A 12 02 00 00 01 10 CF EF 7E", ACK2);
    feed_hex("06 12 18 D5 02 7E");
    EXPECT_OUT(ACK3);
    CHECK_EQ(fake_app_shutdowns, 1);
    CHECK(!kl_is_shutdown());
    CHECK_EQ(kl_shutdown_reason(), KL_STR_CLEAR_NOT_SHUTDOWN);
    feed_hex("06 13 13 72 09 7E");
    EXPECT_OUT("0A 14 02 00 00 00 10 CE CD 7E", "05 14 D8 A5 7E");
    feed_hex("06 14 17 79 25 7E");
    EXPECT_OUT("0A 15 06 BD 84 40 01 25 06 7E", "05 15 C9 2C 7E");
    CHECK_EQ(kl_shutdown_reason(), KL_STR_COMMAND_REQUEST);

    // clear_shutdown, emergency_stop in one block: the new reason is latched.
    h_init(CLOCK0);
    SEND(ID_CLEAR_SHUTDOWN);
    EXPECT_OUT("0A 11 06 BD 84 40 06 41 15 7E", ACK1);
    SEND(ID_CLEAR_SHUTDOWN, ID_EMERGENCY_STOP);
    EXPECT_NEXT(2, RID_SHUTDOWN, CLOCK0, KL_STR_COMMAND_REQUEST);
    EXPECT_ACK(2);
    EXPECT_DONE();
    CHECK_EQ(kl_shutdown_reason(), KL_STR_COMMAND_REQUEST);

    // emergency_stop while shut down: another shutdown response with the old reason, another app.shutdown().
    SEND(ID_EMERGENCY_STOP);
    EXPECT_NEXT(3, RID_SHUTDOWN, CLOCK0, KL_STR_COMMAND_REQUEST);
    EXPECT_ACK(3);
    EXPECT_DONE();
    CHECK_EQ(fake_app_shutdowns, 3);
}

static void test_requested_shutdown(void)
{
    h_init(CLOCK0);
    kl_request_shutdown(KL_STR_PLAYER_FAULT);
    CHECK_EQ(fake_app_shutdowns, 0);
    EXPECT_NO_OUT();
    kl_poll();
    EXPECT_EVENTS("SW");
    EXPECT_OUT("0A 10 06 BD 84 40 11 21 00 7E");
    CHECK_EQ(kl_shutdown_reason(), KL_STR_PLAYER_FAULT);
    CHECK(fake_seen_shutdown_flag);
    CHECK_EQ(fake_seen_shutdown_reason, KL_STR_PLAYER_FAULT);

    // kl_init() discards a pending request.
    kl_request_shutdown(KL_STR_UPDATING);
    h_init(CLOCK0);
    kl_poll();
    EXPECT_NO_OUT();
    CHECK(!kl_is_shutdown());

    // A request made while kl_poll() runs (here from app.shutdown()) is acted on by the next poll.
    h_init(CLOCK0);
    fake_request_in_shutdown = KL_STR_UPDATING;
    kl_request_shutdown(KL_STR_PLAYER_FAULT);
    kl_poll();
    EXPECT_NEXT(0, RID_SHUTDOWN, CLOCK0, KL_STR_PLAYER_FAULT);
    EXPECT_DONE();
    kl_poll();
    EXPECT_NEXT(0, RID_SHUTDOWN, CLOCK0, KL_STR_PLAYER_FAULT);
    EXPECT_DONE();
    CHECK_EQ(fake_app_shutdowns, 2);
    kl_poll();
    EXPECT_NO_OUT();
}

// ---- B.16: clock wrap (scenario 22) ----

static void test_clock_wrap(void)
{
    h_init(0x100000005ull);
    feed_hex("07 10 15 16 4F 0B 7E");
    EXPECT_OUT("07 11 03 05 F6 8C 7E", "08 11 04 01 05 98 A6 7E", ACK1);
    fake_clock = 0xFFFFFFFBull;
    feed_hex("07 11 15 16 15 D7 7E");
    EXPECT_OUT("07 12 03 7B 83 11 7E", "08 12 04 00 7B 3E 4A 7E", ACK2);
    fake_clock = 0x2FFFFFFF0ull;
    feed_hex("06 12 17 2D F5 7E");
    EXPECT_OUT("08 13 06 70 01 BB 50 7E", ACK3);
}

// get_uptime takes both halves from one clock reading: with a clock that ticks on every read, the reported value
// must be one the clock actually had, also when the reads straddle a 2^32 boundary.
static void test_uptime_single_reading(void)
{
    for (uint64_t start = 0x1FFFFFFF8ull; start <= 0x200000000ull; start++) {
        h_init(start);
        fake_clock_step = 1;
        SEND(ID_GET_UPTIME);
        size_t len;
        const uint8_t *b = out_block(0, &len);
        uint32_t high = 0, low = 0;
        const uint8_t *p = b != NULL && b[2] == RID_UPTIME ? kl_parse_int(b + 3, b + len - 3, &high) : NULL;
        p = p != NULL ? kl_parse_int(p, b + len - 3, &low) : NULL;
        uint64_t v = ((uint64_t)high << 32) | low;
        g_checks++;
        if (p == NULL || v < start || v > start + 8)
            check_failed(__FILE__, __LINE__, "uptime 0x%llx with the clock at 0x%llx..", (unsigned long long)v,
                         (unsigned long long)start);
        out_clear();
    }
}

// ---- identify (5.1, B.20; scenario 23) ----

static void identify_case(uint32_t offset, uint32_t count, uint32_t want_len)
{
    uint8_t seq = (uint8_t)((h_seq + 1u) & 0x0Fu);
    SEND(ID_IDENTIFY, offset, count);
    uint8_t content[80], want[96], ack[8];
    uint8_t *p = content;
    *p++ = RID_IDENTIFY_RESPONSE;
    p = kl_encode_int(p, offset);
    *p++ = (uint8_t)want_len;
    if (want_len > 0)
        memcpy(p, kl_identify_data + offset, want_len);
    p += want_len;
    size_t n = frame(seq, content, (size_t)(p - content), want);
    frame(seq, content, 0, ack);
    g_checks++;
    if (out_count() != 2 || !block_is(0, want, n) || !block_is(1, ack, 5))
        check_failed(__FILE__, __LINE__, "identify offset=%u count=%u: expected %u bytes", (unsigned)offset,
                     (unsigned)count, (unsigned)want_len);
    out_clear();
}

static void test_identify(void)
{
    const uint32_t N = kl_identify_size;
    CHECK(N > 80);
    CHECK_EQ(kl_identify_data[0], 0x78);

    // The whole dictionary in 40-byte chunks, as klippy fetches it.
    h_init(CLOCK0);
    static uint8_t got[65536];
    uint32_t total = 0;
    unsigned chunks = 0;
    for (;;) {
        SEND(ID_IDENTIFY, total, 40);
        size_t len;
        const uint8_t *b = out_block(0, &len);
        uint32_t offset = 0;
        const uint8_t *p = b != NULL ? kl_parse_int(b + 3, b + len - 3, &offset) : NULL;
        CHECK(b != NULL && b[2] == RID_IDENTIFY_RESPONSE && p != NULL && offset == total);
        if (b == NULL || p == NULL)
            break;
        uint8_t n = *p++;
        CHECK(n <= 40 && p + n == b + len - 3);
        memcpy(got + total, p, n);
        total += n;
        chunks++;
        out_clear();
        if (n == 0 || chunks > 4000)
            break;
    }
    CHECK_EQ(total, N);
    CHECK_EQ(chunks, (N + 39) / 40 + 1);
    CHECK(memcmp(got, kl_identify_data, N) == 0);

    // The table of 5.1 at the real N.
    h_init(CLOCK0);
    identify_case(0, 40, 40);
    identify_case(N - 40, 40, 40);
    identify_case(N - 39, 40, 39);
    identify_case(N - 1, 40, 1);
    identify_case(N, 40, 0);
    identify_case(N + 100, 40, 0);
    identify_case(0xFFFFFFFFu, 40, 0);
    identify_case(0, 0, 0);
    identify_case(0, 1, 1);
    identify_case(0, 41, 40);
    identify_case(0, 255, 40);
    identify_case(0, 256, 0);
    identify_case(0, 296, 40);
    identify_case(0, 0xFFFFFFFFu, 40);
    identify_case(1, 40, 40);
    identify_case(N - 2, 1, 1);

    // The offset is echoed as received, `7F` for 0xFFFFFFFF; and identify still works while shut down.
    h_init(CLOCK0);
    SEND(ID_EMERGENCY_STOP);
    out_clear();
    SEND(ID_IDENTIFY, 0xFFFFFFFFu, 40);
    uint8_t want[16];
    size_t n = frame(2, (const uint8_t[]){0x00, 0x7F, 0x00}, 3, want);
    CHECK(block_is(0, want, n));
    out_clear();
    identify_case(N - 40, 40, 40);
}

// ---- config (5.2-5.4; scenario 24) ----

static void get_config_expect(uint8_t seq, uint32_t is_config, uint32_t crc, uint32_t is_shutdown)
{
    SEND(ID_GET_CONFIG);
    EXPECT_NEXT(seq, RID_CONFIG, is_config, crc, is_shutdown, KL_MOVE_COUNT);
    EXPECT_ACK(seq);
    EXPECT_DONE();
}

static void test_config(void)
{
    h_init(CLOCK0);
    CHECK(!kl_oid_valid(0));
    get_config_expect(1, 0, 0, 0);
    SEND(ID_ALLOCATE_OIDS, 3);
    EXPECT_OUT(ACK2);
    CHECK(kl_oid_valid(0) && kl_oid_valid(2) && !kl_oid_valid(3) && !kl_oid_valid(255));
    get_config_expect(3, 0, 0, 0);
    SEND(ID_FINALIZE_CONFIG, 0x12345678u);
    EXPECT_ACK(4);
    EXPECT_DONE();
    CHECK(kl_is_configured());
    CHECK(!kl_oid_valid(0));
    get_config_expect(5, 1, 0x12345678u, 0);
    SEND(ID_FINALIZE_CONFIG, 7);
    EXPECT_ACK(6);
    EXPECT_DONE();
    get_config_expect(7, 1, 7, 0);

    // A second allocate_oids shuts down, whatever the count.
    SEND(ID_ALLOCATE_OIDS, 3);
    EXPECT_NEXT(8, RID_SHUTDOWN, CLOCK0, KL_STR_OIDS_ALLOCATED);
    EXPECT_ACK(8);
    EXPECT_DONE();
    // Shut down: the configuration is kept; allocate_oids and finalize_config are refused.
    get_config_expect(9, 1, 7, 1);
    SEND(ID_FINALIZE_CONFIG, 99, ID_ALLOCATE_OIDS, 1);
    EXPECT_NEXT(10, RID_IS_SHUTDOWN, KL_STR_OIDS_ALLOCATED);
    EXPECT_NEXT(10, RID_IS_SHUTDOWN, KL_STR_OIDS_ALLOCATED);
    EXPECT_ACK(10);
    EXPECT_DONE();
    // clear_shutdown keeps it too.
    SEND(ID_CLEAR_SHUTDOWN);
    EXPECT_ACK(11);
    EXPECT_DONE();
    get_config_expect(12, 1, 7, 0);
    CHECK(kl_is_configured());

    // allocate_oids 258 records 2 oids.
    h_init(CLOCK0);
    SEND(ID_ALLOCATE_OIDS, 258);
    EXPECT_OUT(ACK1);
    CHECK(kl_oid_valid(0) && kl_oid_valid(1) && !kl_oid_valid(2));

    // A first allocate_oids after finalize_config is recorded but no oid is valid; a second one still shuts down.
    h_init(CLOCK0);
    SEND(ID_FINALIZE_CONFIG, 1, ID_ALLOCATE_OIDS, 5);
    EXPECT_OUT(ACK1);
    CHECK(!kl_oid_valid(0));
    CHECK(!kl_is_shutdown());
    SEND(ID_ALLOCATE_OIDS, 5);
    EXPECT_NEXT(2, RID_SHUTDOWN, CLOCK0, KL_STR_OIDS_ALLOCATED);
    EXPECT_ACK(2);
    EXPECT_DONE();

    // allocate_oids 0: no valid oid.
    h_init(CLOCK0);
    SEND(ID_ALLOCATE_OIDS, 0);
    CHECK(!kl_oid_valid(0));
}

// ---- kl_sendf (6.3; scenario 30) ----

static void test_sendf(void)
{
    h_init(CLOCK0);
    kl_sendf(KL_RSP_STARTING);
    EXPECT_OUT("06 10 08 F6 33 7E");
    kl_sendf(KL_RSP_IS_SHUTDOWN, (uint32_t)48);
    EXPECT_OUT("07 10 07 30 AD 1E 7E");
    kl_sendf(KL_RSP_IS_SHUTDOWN, (uint32_t)300);
    EXPECT_OUT("08 10 07 82 2C 71 1E 7E");

    uint8_t data[64], want[80], content[80];
    memset(data, 0xAB, sizeof(data));
    kl_sendf(KL_RSP_IDENTIFY_RESPONSE, (uint32_t)0x7FFFFFFF, (uint32_t)52, data);
    uint8_t head[] = {0x40, 0x10, 0x00, 0x87, 0xFF, 0xFF, 0xFF, 0x7F, 0x34};
    memcpy(want, head, sizeof(head));
    memset(want + sizeof(head), 0xAB, 52);
    want[61] = 0x49;
    want[62] = 0xF2;
    want[63] = 0x7E;
    CHECK(out_count() == 1 && block_is(0, want, 64));
    out_clear();
    kl_sendf(KL_RSP_IDENTIFY_RESPONSE, (uint32_t)0x7FFFFFFF, (uint32_t)53, data);
    EXPECT_NO_OUT();

    // With a one-byte offset, 56 fit and 57 don't.
    kl_sendf(KL_RSP_IDENTIFY_RESPONSE, (uint32_t)5, (uint32_t)56, data);
    content[0] = 0x00;
    content[1] = 0x05;
    content[2] = 56;
    memset(content + 3, 0xAB, 56);
    CHECK(out_count() == 1 && block_is(0, want, frame(0, content, 59, want)));
    out_clear();
    kl_sendf(KL_RSP_IDENTIFY_RESPONSE, (uint32_t)5, (uint32_t)57, data);
    kl_sendf(KL_RSP_IDENTIFY_RESPONSE, (uint32_t)5, (uint32_t)200, data);
    kl_sendf(KL_RSP_IDENTIFY_RESPONSE, (uint32_t)5, (uint32_t)0xFFFFFFFF, data);
    EXPECT_NO_OUT();
    kl_sendf(KL_RSP_IDENTIFY_RESPONSE, (uint32_t)5, (uint32_t)0, (const uint8_t *)NULL);
    EXPECT_NEXT(0, RID_IDENTIFY_RESPONSE, 5, 0);   // an empty buffer: its length byte 0 is also VLQ 0
    EXPECT_DONE();

    // The largest all-integer response, every integer at 5 bytes: 46 bytes.
    kl_sendf(KL_RSP_POLYDYE_STATUS, (uint32_t)0x80000000, (uint32_t)0x80000000, (uint32_t)0x80000000,
             (uint32_t)0x80000000, (uint32_t)0x80000000, (uint32_t)0x80000000, (uint32_t)0x80000000,
             (uint32_t)0x80000000);
    CHECK(out_count() == 1 && out_block(0, &(size_t){0}) != NULL && out_block(0, &(size_t){0})[0] == 46);
    EXPECT_NEXT(0, 9, 0x80000000u, 0x80000000u, 0x80000000u, 0x80000000u, 0x80000000u, 0x80000000u, 0x80000000u,
                0x80000000u);
    EXPECT_DONE();

    // Responses carry the current E.
    SEND_EMPTY();
    SEND_EMPTY();
    out_clear();
    kl_sendf(KL_RSP_STARTING);
    EXPECT_NEXT(2, RID_STARTING);
    EXPECT_DONE();
}

// %s parameters are truncated to fit (no response in the dictionary has one, so the tables here are the test's).
static void test_sendf_strings(void)
{
    static const uint8_t pt_s[] = {KL_PARAM_STRING};
    static const uint8_t pt_su[] = {KL_PARAM_STRING, KL_PARAM_U32};
    static const uint8_t pt_ss[] = {KL_PARAM_STRING, KL_PARAM_STRING};
    static const kl_response_t r_s = {.id = 90, .nparams = 1, .ptypes = pt_s};
    static const kl_response_t r_su = {.id = 91, .nparams = 2, .ptypes = pt_su};
    static const kl_response_t r_ss = {.id = 92, .nparams = 2, .ptypes = pt_ss};
    static const char long_str[] = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    uint8_t content[80], want[96];

    h_init(CLOCK0);
    kl_sendf(&r_s, "hello");
    content[0] = 90;
    memcpy(content + 1, "\x05hello", 6);
    CHECK(out_count() == 1 && block_is(0, want, frame(0, content, 7, want)));
    out_clear();

    kl_sendf(&r_s, long_str);
    content[0] = 90;
    content[1] = 57;
    memcpy(content + 2, long_str, 57);
    CHECK(out_count() == 1 && block_is(0, want, frame(0, content, 59, want)));
    out_clear();

    kl_sendf(&r_s, (const char *)NULL);
    content[1] = 0;
    CHECK(out_count() == 1 && block_is(0, want, frame(0, content, 2, want)));
    out_clear();

    // A string followed by an integer leaves room for the integer.
    kl_sendf(&r_su, long_str, (uint32_t)0x80000000);
    content[0] = 91;
    content[1] = 52;
    memcpy(content + 2, long_str, 52);
    memcpy(content + 54, (const uint8_t[]){0x88, 0x80, 0x80, 0x80, 0x00}, 5);
    CHECK(out_count() == 1 && block_is(0, want, frame(0, content, 59, want)));
    out_clear();

    // Two strings share what's left, in order.
    kl_sendf(&r_ss, long_str, "xyz");
    content[0] = 92;
    content[1] = 56;
    memcpy(content + 2, long_str, 56);
    content[58] = 0;
    CHECK(out_count() == 1 && block_is(0, want, frame(0, content, 59, want)));
    out_clear();
    kl_sendf(&r_ss, "ab", "cd");
    memcpy(content, "\x5c\x02" "ab" "\x02" "cd", 7);
    CHECK(out_count() == 1 && block_is(0, want, frame(0, content, 7, want)));
    out_clear();
}

// kl_port() / kl_app(); kl_init() calls kl_polydye_reset() once and no callback but clock_now().
static void test_init_contract(void)
{
    int resets = stub_polydye_resets;
    h_init(CLOCK0);
    CHECK_EQ(stub_polydye_resets, resets + 1);
    CHECK(kl_port() == &fake_port);
    CHECK(kl_app() == &fake_app);
    CHECK(fake_clock_reads >= 1);
    CHECK_EQ(out_count(), 0);
    CHECK_EQ(fake_app_shutdowns + fake_power_offs + fake_reboots + fake_app_other_calls, 0);
    CHECK(!kl_is_shutdown() && kl_shutdown_reason() == 0 && !kl_is_configured() && !kl_host_seen());
    // The core never calls the polydye-only app members.
    SEND(ID_GET_CLOCK, ID_GET_UPTIME, ID_GET_CONFIG, ID_IDENTIFY, 0, 40);
    SEND(ID_EMERGENCY_STOP, ID_CLEAR_SHUTDOWN, ID_CLEAR_SHUTDOWN, ID_RESET);
    fake_busy = true;
    fake_clock += 60000000u;
    kl_poll();
    CHECK_EQ(fake_app_other_calls, 0);
}

void dispatch_tests(void)
{
    RUN(test_tables);
    RUN(test_reason_str);
    RUN(test_init_contract);
    RUN(test_unknown_command);
    RUN(test_truncated_parameters);
    RUN(test_in_shutdown_flag);
    RUN(test_in_shutdown_every_command);
    RUN(test_handler_arguments);
    RUN(test_shutdown_storm);
    RUN(test_clear_shutdown);
    RUN(test_requested_shutdown);
    RUN(test_clock_wrap);
    RUN(test_uptime_single_reading);
    RUN(test_identify);
    RUN(test_config);
    RUN(test_sendf);
    RUN(test_sendf_strings);
}
