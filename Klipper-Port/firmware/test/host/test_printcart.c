#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "printcart_check.h"
#include "printcart_clock.h"
#include "printcart_genwaveform.h"
#include "printcart_patterns.h"
#include "printcart_templates.h"
#include "test_util.h"

#define MAX_WORDS PRINTCART_WAVEFORM_WORDS(PRINTCART_TEMPLATE_MAX_LEN)

static uint32_t s_rng = 12345;
static uint8_t rnd8(void)
{
    s_rng = s_rng * 1103515245u + 12345u;
    return (uint8_t)(s_rng >> 16);
}

// Independent decoder that only looks at bus outputs, like the cartridge does: every DCLK edge
// (rising or falling) latches one bit, 8 per packet, and a D line LOW means "fire". The D lines are read `lag`
// words after the edge: 0 for Sprite_tm's templates, 1 for color_b_late, whose data follows the edges by a word.
static int decode_lag(const uint16_t *w, int n, uint8_t *nozdata, int lag)
{
    memset(nozdata, 0, PRINTCART_NOZDATA_SZ);
    int edges = 0;
    int prev_clk = 0;
    for (int i = 0; i < n; i++) {
        int clk = (w[i] & PRINTCART_OUT_DCLK) != 0;
        if (clk != prev_clk) {
            int packet = edges / 8, bit = edges % 8;
            if (packet < 14) {
                static const uint16_t dmask[3] = {PRINTCART_OUT_D1, PRINTCART_OUT_D2, PRINTCART_OUT_D3};
                for (int c = 0; c < 3; c++) {
                    if (i + lag < n && !(w[i + lag] & dmask[c])) {
                        nozdata[c * 14 + packet] |= (uint8_t)(1 << bit);
                    }
                }
            }
            edges++;
        }
        prev_clk = clk;
    }
    return edges;
}

// Decodes a column by its DCLK edges (color_b_late's data a word later).
static int decode(const uint16_t *w, int n, uint8_t *nozdata, int id)
{
    return decode_lag(w, n, nozdata, id == PRINTCART_TPL_COLOR_B_LATE);
}

// Lengths of every high run of `bit`, returns the number of runs.
static int pulse_runs(const uint16_t *w, int n, uint16_t bit, int *lengths, int max_runs)
{
    int runs = 0, len = 0;
    for (int i = 0; i <= n; i++) {
        int high = i < n && (w[i] & bit);
        if (high) {
            len++;
        } else if (len) {
            if (runs < max_runs) {
                lengths[runs] = len;
            }
            runs++;
            len = 0;
        }
    }
    return runs;
}

static int build(uint16_t *tpl, int id, int fire_words)
{
    return printcart_template_build_id(tpl, PRINTCART_TEMPLATE_MAX_LEN, (printcart_template_id_t)id, fire_words);
}

// The templates a run may use, and color_b, the base of color_b_late; the removed ones build nothing.
static bool buildable(int id)
{
    return printcart_template_selectable((printcart_template_id_t)id) || id == PRINTCART_TPL_COLOR_B;
}

// Only color_b_late, black_a and black_b are left to select; color_a and deskjet were removed (stock baseline) and
// build nothing, so neither a run nor a warm-up can use them; color_b stays as color_b_late's base.
static void test_removed_templates(void)
{
    uint16_t tpl[PRINTCART_TEMPLATE_MAX_LEN];
    for (int id = 0; id < PRINTCART_TEMPLATE_COUNT; id++) {
        const bool left = id == PRINTCART_TPL_COLOR_B_LATE || id == PRINTCART_TPL_BLACK_A || id == PRINTCART_TPL_BLACK_B;
        CHECK_INT(printcart_template_selectable((printcart_template_id_t)id), left);
    }
    static const printcart_template_id_t removed[] = {PRINTCART_TPL_COLOR_A, PRINTCART_TPL_DESKJET};
    for (size_t i = 0; i < sizeof(removed) / sizeof(removed[0]); i++) {
        CHECK_INT(build(tpl, removed[i], PRINTCART_BASE_FIRE_WORDS), -1);
        CHECK_INT(printcart_template_build_warm(tpl, PRINTCART_TEMPLATE_MAX_LEN, removed[i], 8), -1);
    }
    CHECK(build(tpl, PRINTCART_TPL_COLOR_B, PRINTCART_BASE_FIRE_WORDS) > 0);
    CHECK(!printcart_template_selectable(PRINTCART_TEMPLATE_COUNT));
}

static void test_round_trip_all_templates(void)
{
    static const int fires[] = {PRINTCART_MIN_FIRE_WORDS, 4, PRINTCART_BASE_FIRE_WORDS, 10, PRINTCART_MAX_FIRE_WORDS};
    uint16_t tpl[PRINTCART_TEMPLATE_MAX_LEN];
    static uint16_t w[MAX_WORDS];
    for (int id = 0; id < PRINTCART_TEMPLATE_COUNT; id++) {
        if (!buildable(id)) {
            continue;
        }
        const int base_len = build(tpl, id, PRINTCART_BASE_FIRE_WORDS);
        for (size_t f = 0; f < sizeof(fires) / sizeof(fires[0]); f++) {
            int len = build(tpl, id, fires[f]);
            const int extra = fires[f] > PRINTCART_BASE_FIRE_WORDS ? fires[f] - PRINTCART_BASE_FIRE_WORDS : 0;
            CHECK_INT(len, base_len + 2 * extra);
            for (int trial = 0; trial < 50; trial++) {
                uint8_t noz[PRINTCART_NOZDATA_SZ], back[PRINTCART_NOZDATA_SZ];
                for (int i = 0; i < PRINTCART_NOZDATA_SZ; i++) {
                    noz[i] = rnd8();
                }
                noz[0] |= 1;  // never empty
                int n = printcart_generate_waveform(w, tpl, noz, len);
                CHECK_INT(n, PRINTCART_WAVEFORM_WORDS(len));
                CHECK_INT(printcart_check_waveform(w, n, fires[f]), PRINTCART_CHECK_OK);
                CHECK_INT(decode(w, n, back, id), 14 * 8);
                CHECK(memcmp(noz, back, sizeof(noz)) == 0);
            }
        }
    }
}

static void test_fire_pulse_lengths(void)
{
    uint16_t tpl[PRINTCART_TEMPLATE_MAX_LEN];
    static uint16_t w[MAX_WORDS];
    uint8_t noz[PRINTCART_NOZDATA_SZ];
    memset(noz, 0xFF, sizeof(noz));
    for (int fire = PRINTCART_MIN_FIRE_WORDS; fire <= PRINTCART_MAX_FIRE_WORDS; fire++) {
        int len = build(tpl, PRINTCART_TPL_COLOR_B, fire);
        int n = printcart_generate_waveform(w, tpl, noz, len);
        int lengths[32];
        CHECK_INT(pulse_runs(w, n, PRINTCART_OUT_F3, lengths, 32), 14);
        CHECK_INT(lengths[0], fire);
        CHECK_INT(lengths[13], fire);
        CHECK_INT(pulse_runs(w, n, PRINTCART_OUT_F5, lengths, 32), 14);
        CHECK_INT(lengths[7], fire);
    }
}

static void test_fire_lines_follow_data_nibbles(void)
{
    uint16_t tpl[PRINTCART_TEMPLATE_MAX_LEN];
    static uint16_t w[MAX_WORDS];
    int len = build(tpl, PRINTCART_TPL_COLOR_B, 8);
    int lengths[32];
    uint8_t noz[PRINTCART_NOZDATA_SZ];

    memset(noz, 0, sizeof(noz));
    noz[14 + 3] = 0x01;  // D2, packet 3, low nibble -> one F3 pulse, no F5
    int n = printcart_generate_waveform(w, tpl, noz, len);
    CHECK_INT(pulse_runs(w, n, PRINTCART_OUT_F3, lengths, 32), 1);
    CHECK_INT(pulse_runs(w, n, PRINTCART_OUT_F5, lengths, 32), 0);

    memset(noz, 0, sizeof(noz));
    noz[28 + 13] = 0x80;  // D3, last packet, high nibble -> one F5 pulse, no F3
    n = printcart_generate_waveform(w, tpl, noz, len);
    CHECK_INT(pulse_runs(w, n, PRINTCART_OUT_F3, lengths, 32), 0);
    CHECK_INT(pulse_runs(w, n, PRINTCART_OUT_F5, lengths, 32), 1);
}

static int bits_set(unsigned v)
{
    int n = 0;
    for (; v; v &= v - 1) {
        n++;
    }
    return n;
}

// The stock-emulation pattern: only positions 14-85 of the three colours ever fire, each about 255/1024 of the time;
// columns 2m and 2m + 1 are the same and different pairs differ; every colour template passes the safety check and
// decodes back to it. And the column periods a stock-emulation spit asks for: at the stock clock the color_b_late
// column takes 172 us, so 192 us is the shortest period, and 254 us (stock's period halved) and 508 us fit.
static void test_stock_pattern(void)
{
    uint8_t allowed[PRINTCART_NOZDATA_SZ] = {0};
    for (int c = 0; c < 3; c++) {
        for (int p = PRINTCART_STOCK_FIRST; p <= PRINTCART_STOCK_LAST; p++) {
            printcart_fire_nozzle_color(allowed, p, c);
        }
    }
    const int positions = 3 * (PRINTCART_STOCK_LAST - PRINTCART_STOCK_FIRST + 1);
    uint16_t tpl[PRINTCART_TEMPLATE_MAX_LEN];
    static uint16_t w[MAX_WORDS];
    long fired = 0, differ = 0;
    const int pairs = 4000;
    for (uint32_t m = 0; m < (uint32_t)pairs; m++) {
        uint8_t a[PRINTCART_NOZDATA_SZ], b[PRINTCART_NOZDATA_SZ], prev[PRINTCART_NOZDATA_SZ];
        memset(a, 0xA5, sizeof(a));  // the pattern clears it
        printcart_pattern_stock(a, 2 * m);
        printcart_pattern_stock(b, 2 * m + 1);
        CHECK(memcmp(a, b, sizeof(a)) == 0);
        if (m > 0) {
            printcart_pattern_stock(prev, 2 * m - 1);
            differ += memcmp(a, prev, sizeof(a)) != 0;
        }
        for (int i = 0; i < PRINTCART_NOZDATA_SZ; i++) {
            CHECK_INT(a[i] & ~allowed[i], 0);
            fired += bits_set(a[i]);
        }
        if (m < 20) {
            for (int id = 0; id < PRINTCART_TEMPLATE_COUNT; id++) {
                if (!buildable(id) || id == PRINTCART_TPL_BLACK_A || id == PRINTCART_TPL_BLACK_B) {
                    continue;
                }
                uint8_t back[PRINTCART_NOZDATA_SZ];
                int len = build(tpl, id, PRINTCART_BASE_FIRE_WORDS);
                int n = printcart_generate_waveform(w, tpl, a, len);
                CHECK_INT(printcart_check_waveform(w, n, PRINTCART_BASE_FIRE_WORDS), PRINTCART_CHECK_OK);
                CHECK_INT(decode(w, n, back, id), 14 * 8);
                CHECK(memcmp(a, back, sizeof(a)) == 0);
            }
        }
    }
    CHECK_INT(differ, pairs - 1);
    // 255/1024 = 24.90 %; over 4000 columns of 216 positions the rate is within 0.25 % of it.
    const double rate = (double)fired / ((double)pairs * positions);
    CHECK(rate > 0.2465 && rate < 0.2515);
    // About 9 heaters per F3/F5 pulse at most and 2.2 on average, against 12 for every nozzle.
    CHECK(fired / pairs < positions / 3);

    const int len = build(tpl, PRINTCART_TPL_COLOR_B_LATE, PRINTCART_BASE_FIRE_WORDS);
    CHECK_INT(printcart_column_us(len, PRINTCART_BUS_HZ_STOCK), 172);
    CHECK_INT(printcart_min_period_us(len, PRINTCART_BUS_HZ_STOCK), 192);
    CHECK(printcart_min_period_us(len, PRINTCART_BUS_HZ_STOCK) <= 254);
}

static void test_empty_column_is_all_zero(void)
{
    uint16_t tpl[PRINTCART_TEMPLATE_MAX_LEN];
    static uint16_t w[MAX_WORDS];
    uint8_t noz[PRINTCART_NOZDATA_SZ] = {0};
    int len = build(tpl, PRINTCART_TPL_BLACK_B, 12);
    memset(w, 0xAA, sizeof(w));
    int n = printcart_generate_waveform(w, tpl, noz, len);
    CHECK_INT(n, PRINTCART_WAVEFORM_WORDS(len));
    int nonzero = 0;
    for (int i = 0; i < n; i++) {
        nonzero += w[i] != 0;
    }
    CHECK_INT(nonzero, 0);
}

static void test_template_build_limits(void)
{
    uint16_t tpl[PRINTCART_TEMPLATE_MAX_LEN];
    const printcart_template_t *base = &printcart_templates[PRINTCART_TPL_COLOR_B];
    CHECK_INT(printcart_template_build(tpl, PRINTCART_TEMPLATE_MAX_LEN, base, PRINTCART_BASE_FIRE_WORDS), base->len);
    CHECK(memcmp(tpl, base->words, base->len * sizeof(uint16_t)) == 0);
    CHECK_INT(printcart_template_build(tpl, PRINTCART_TEMPLATE_MAX_LEN, base, PRINTCART_MIN_FIRE_WORDS - 1), -1);
    CHECK_INT(printcart_template_build(tpl, PRINTCART_TEMPLATE_MAX_LEN, base, PRINTCART_MAX_FIRE_WORDS + 1), -1);
    CHECK_INT(printcart_template_build(tpl, base->len + 1, base, 10), -1);

    // A base template with two F3 runs is refused.
    uint16_t odd[PRINTCART_TEMPLATE_MAX_LEN];
    memcpy(odd, base->words, base->len * sizeof(uint16_t));
    odd[0] = PRINTCART_OUT_F3;
    const printcart_template_t bad = {"bad", odd, base->len};
    CHECK_INT(printcart_template_build(tpl, PRINTCART_TEMPLATE_MAX_LEN, &bad, 10), -1);
}

// A pulse shorter than the templates' 6 words ends early: the template keeps its length, every other line keeps its
// timing, and each fire run keeps its start.
static void test_short_pulses_end_early(void)
{
    const uint16_t fire = PRINTCART_OUT_F3 | PRINTCART_OUT_F5;
    uint16_t base[PRINTCART_TEMPLATE_MAX_LEN], tpl[PRINTCART_TEMPLATE_MAX_LEN];
    for (int id = 0; id < PRINTCART_TEMPLATE_COUNT; id++) {
        if (!buildable(id)) {
            continue;
        }
        int base_len = build(base, id, PRINTCART_BASE_FIRE_WORDS);
        for (int words = PRINTCART_MIN_FIRE_WORDS; words < PRINTCART_BASE_FIRE_WORDS; words++) {
            CHECK_INT(build(tpl, id, words), base_len);
            for (int bit = 10; bit <= 11; bit++) {
                const uint16_t b = (uint16_t)(1u << bit);
                int first = -1, base_first = -1, run = 0;
                for (int i = 0; i < base_len; i++) {
                    if ((base[i] & b) && base_first < 0) {
                        base_first = i;
                    }
                    if (tpl[i] & b) {
                        first = first < 0 ? i : first;
                        run++;
                    }
                }
                CHECK_INT(first, base_first);
                CHECK_INT(run, words);
            }
            for (int i = 0; i < base_len; i++) {
                CHECK_INT(tpl[i] & ~fire, base[i] & ~fire);
            }
        }
    }
}

// The bus clock (only the stock one is left), and the pulse and column-period limits that follow from it.
static void test_clock_limits(void)
{
    CHECK_INT(printcart_clock_hz(PRINTCART_CLOCK_STOCK), 2857142);
    CHECK_INT(printcart_clock_hz(PRINTCART_CLOCK_OURS), 0);  // removed
    CHECK_INT(printcart_clock_hz(PRINTCART_CLOCK_HALF), 0);  // removed
    CHECK_INT(printcart_clock_hz(PRINTCART_CLOCK_COUNT), 0);
    CHECK(strcmp(printcart_clock_name(PRINTCART_CLOCK_STOCK), "stock") == 0);
    // The live limit is 2.9 us: 8 words at the stock clock (2.8 us), not 9.
    CHECK(printcart_pulse_within_limit(PRINTCART_MIN_FIRE_WORDS, PRINTCART_BUS_HZ_STOCK));
    CHECK(printcart_pulse_within_limit(8, PRINTCART_BUS_HZ_STOCK));
    CHECK(!printcart_pulse_within_limit(9, PRINTCART_BUS_HZ_STOCK));
    // The stock firmware's 6 words are 2.1 us (rounded up to the next ns); Sprite_tm's 1.8 us was 6 at 3.333 MHz.
    CHECK_INT(printcart_pulse_ns(6, PRINTCART_BUS_HZ_STOCK), 2101);
    CHECK_INT(printcart_pulse_ns(8, PRINTCART_BUS_HZ_STOCK), 2801);
    CHECK_INT(printcart_pulse_ns(6, PRINTCART_BUS_HZ_DEFAULT), 1801);
    // A column: 14 packets of a 27-word template plus 8 idle words each, 490 words, 171.5 us at the stock clock.
    uint16_t tpl[PRINTCART_TEMPLATE_MAX_LEN];
    const int len = build(tpl, PRINTCART_TPL_COLOR_B, 4);
    CHECK_INT(printcart_column_us(len, PRINTCART_BUS_HZ_STOCK), 172);
    CHECK_INT(printcart_min_period_us(len, PRINTCART_BUS_HZ_STOCK), 172 + PRINTCART_PERIOD_MARGIN_US);
    CHECK_INT(printcart_column_us(len, PRINTCART_BUS_HZ_DEFAULT), 148);
    // A longer pulse makes a longer column: 9 words add 3 words to each fire run, 6 per packet (574 words).
    CHECK_INT(printcart_column_us(build(tpl, PRINTCART_TPL_COLOR_B, 9), PRINTCART_BUS_HZ_STOCK), 201);
}

static void test_guard_rejects_bad_waveforms(void)
{
    uint16_t tpl[PRINTCART_TEMPLATE_MAX_LEN];
    static uint16_t w[MAX_WORDS];
    uint8_t noz[PRINTCART_NOZDATA_SZ];
    memset(noz, 0xFF, sizeof(noz));
    int len = build(tpl, PRINTCART_TPL_COLOR_B, 8);
    int n = printcart_generate_waveform(w, tpl, noz, len);
    CHECK_INT(printcart_check_waveform(w, n, 8), PRINTCART_CHECK_OK);
    CHECK_INT(printcart_check_waveform(w, n, 7), PRINTCART_CHECK_FIRE_TOO_LONG);

    int first_f3 = 0;
    while (!(w[first_f3] & PRINTCART_OUT_F3)) {
        first_f3++;
    }
    uint16_t saved = w[first_f3 + 8];
    w[first_f3 + 8] |= PRINTCART_OUT_F3;  // one word longer than the 8-word pulse
    CHECK_INT(printcart_check_waveform(w, n, 8), PRINTCART_CHECK_FIRE_TOO_LONG);
    w[first_f3 + 8] = saved;

    w[first_f3] |= PRINTCART_OUT_F5;
    CHECK_INT(printcart_check_waveform(w, n, 8), PRINTCART_CHECK_FIRE_OVERLAP);
    w[first_f3] &= (uint16_t)~PRINTCART_OUT_F5;

    w[n - 1] = PRINTCART_OUT_CSYNC;
    CHECK_INT(printcart_check_waveform(w, n, 8), PRINTCART_CHECK_NOT_IDLE_AT_END);
    w[n - 1] = 0;

    w[5] |= 0x1000;
    CHECK_INT(printcart_check_waveform(w, n, 8), PRINTCART_CHECK_UNUSED_BITS);
    w[5] &= 0x0FFF;

    CHECK_INT(printcart_check_waveform(w, 0, 8), PRINTCART_CHECK_EMPTY);

    // 15 separate F5 pulses in one column.
    memset(w, 0, sizeof(uint16_t) * 64);
    for (int i = 0; i < 15; i++) {
        w[i * 3] = PRINTCART_OUT_F5;
    }
    CHECK_INT(printcart_check_waveform(w, 64, 8), PRINTCART_CHECK_TOO_MANY_PULSES);
}

// Every addressable nozzle maps to its own bit, and together they cover all 42*8 bits exactly once.
static void test_nozzle_maps_are_bijections(void)
{
    uint8_t seen[PRINTCART_NOZDATA_SZ] = {0};
    int count = 0;
    for (int c = 0; c < 3; c++) {
        for (int p = 0; p < PRINTCART_COLOR_POSITIONS; p++) {
            uint8_t noz[PRINTCART_NOZDATA_SZ] = {0};
            printcart_fire_nozzle_color(noz, p, c);
            for (int i = 0; i < PRINTCART_NOZDATA_SZ; i++) {
                CHECK((noz[i] & seen[i]) == 0);
                seen[i] |= noz[i];
                for (int b = 0; b < 8; b++) {
                    count += (noz[i] >> b) & 1;
                }
            }
        }
    }
    CHECK_INT(count, PRINTCART_NOZDATA_SZ * 8);

    memset(seen, 0, sizeof(seen));
    count = 0;
    for (int row = 0; row < 2; row++) {
        for (int p = 0; p < PRINTCART_BLACK_POSITIONS; p++) {
            uint8_t noz[PRINTCART_NOZDATA_SZ] = {0};
            printcart_fire_nozzle_black(noz, p, row);
            for (int i = 0; i < PRINTCART_NOZDATA_SZ; i++) {
                CHECK((noz[i] & seen[i]) == 0);
                seen[i] |= noz[i];
                for (int b = 0; b < 8; b++) {
                    count += (noz[i] >> b) & 1;
                }
            }
        }
    }
    CHECK_INT(count, PRINTCART_NOZDATA_SZ * 8);

    uint8_t noz[PRINTCART_NOZDATA_SZ] = {0};
    printcart_fire_nozzle_color(noz, PRINTCART_COLOR_POSITIONS, 0);
    printcart_fire_nozzle_color(noz, -1, 0);
    printcart_fire_nozzle_color(noz, 5, 3);
    printcart_fire_nozzle_black(noz, PRINTCART_BLACK_POSITIONS, 1);
    for (int i = 0; i < PRINTCART_NOZDATA_SZ; i++) {
        CHECK_INT(noz[i], 0);
    }
}

// color_b_late is color_b with the toggle bits, the normal CSYNC select and F3 one word later and the last-packet
// CSYNC select two words later; every other bit is where color_b has it.
static void test_color_b_late_rule(void)
{
    const printcart_template_t *b = &printcart_templates[PRINTCART_TPL_COLOR_B];
    uint16_t late[PRINTCART_TEMPLATE_MAX_LEN];
    int len = printcart_template_delay(late, PRINTCART_TEMPLATE_MAX_LEN, b);
    CHECK_INT(len, b->len);
    static const struct {
        uint16_t bits;
        int shift;
    } groups[] = {
        {PRINTCART_TP_BIT_TOGGLE1, 1}, {PRINTCART_TP_BIT_TOGGLE2, 1}, {PRINTCART_TP_CSYNC_NORM, 1},
        {PRINTCART_OUT_F3, 1},         {PRINTCART_TP_CSYNC_LAST, 2},  {PRINTCART_OUT_DCLK, 0},
        {PRINTCART_OUT_F5, 0},         {PRINTCART_OUT_S1, 0},         {PRINTCART_OUT_S3, 0},
    };
    for (size_t g = 0; g < sizeof(groups) / sizeof(groups[0]); g++) {
        for (int i = 0; i < len; i++) {
            int src = i - groups[g].shift;
            uint16_t want = src >= 0 ? b->words[src] & groups[g].bits : 0;
            CHECK_INT(late[i] & groups[g].bits, want);
        }
    }

    // On the bus: in packet 0 with data, the D lines first change one word after DCLK first rises.
    uint16_t tpl[PRINTCART_TEMPLATE_MAX_LEN];
    static uint16_t w[MAX_WORDS];
    uint8_t noz[PRINTCART_NOZDATA_SZ] = {0};
    noz[0] = 0xFF;  // cyan, packet 0, every bit
    int tlen = build(tpl, PRINTCART_TPL_COLOR_B_LATE, PRINTCART_BASE_FIRE_WORDS);
    printcart_generate_waveform(w, tpl, noz, tlen);
    int first_clk = -1, first_d = -1;
    const uint16_t dlines = PRINTCART_OUT_D1 | PRINTCART_OUT_D2 | PRINTCART_OUT_D3;
    for (int i = 0; i < tlen; i++) {
        if (first_clk < 0 && (w[i] & PRINTCART_OUT_DCLK)) {
            first_clk = i;
        }
        if (first_d < 0 && (w[i] & dlines)) {
            first_d = i;
        }
    }
    CHECK(first_clk > 0);
    CHECK_INT(first_d, first_clk + 1);
}

static int runs_of(const uint16_t *w, int n, uint16_t bit, int *first, int *end, int max_runs);

// Warm-up templates: F3 and F5 pulses of only 1 or 2 words, starting where the template's own pulse starts, with every
// other line and the length unchanged; the all-nozzle warm-up column passes the safety check held to that pulse, and F3
// and F5 never overlap. From 3 words on a warm-up template is the normal one with that pulse (printcart_template_build_id:
// 3-5 words end early the same way, longer ones stretch the packet). The limit that counts is in ns: a live pulse,
// at most 2.9 us, and at most PRINTCART_WARM_MAX_DUTY_PPM of the warm-up period.
static void test_warm_templates(void)
{
    const uint16_t fire = PRINTCART_OUT_F3 | PRINTCART_OUT_F5;
    uint16_t base[PRINTCART_TEMPLATE_MAX_LEN], tpl[PRINTCART_TEMPLATE_MAX_LEN], normal[PRINTCART_TEMPLATE_MAX_LEN];
    static uint16_t w[MAX_WORDS];
    uint8_t noz[PRINTCART_NOZDATA_SZ];
    memset(noz, 0xFF, sizeof(noz));
    for (int id = 0; id < PRINTCART_TEMPLATE_COUNT; id++) {
        if (!buildable(id)) {
            continue;
        }
        const int base_len = build(base, id, PRINTCART_BASE_FIRE_WORDS);
        CHECK_INT(printcart_template_build_warm(tpl, PRINTCART_TEMPLATE_MAX_LEN, (printcart_template_id_t)id, 0), -1);
        CHECK_INT(printcart_template_build_warm(tpl, PRINTCART_TEMPLATE_MAX_LEN, (printcart_template_id_t)id,
                                                PRINTCART_WARM_MAX_WORDS + 1),
                  -1);
        for (int words = 1; words <= PRINTCART_WARM_MAX_WORDS; words++) {
            const int len = printcart_template_build_warm(tpl, PRINTCART_TEMPLATE_MAX_LEN, (printcart_template_id_t)id,
                                                          words);
            if (words >= PRINTCART_MIN_FIRE_WORDS) {
                const int normal_len = build(normal, id, words);
                CHECK_INT(len, normal_len);
                CHECK(len > 0 && memcmp(tpl, normal, sizeof(tpl[0]) * (size_t)len) == 0);
            }
            if (words < PRINTCART_BASE_FIRE_WORDS) {
                CHECK_INT(len, base_len);
                for (int i = 0; i < base_len; i++) {
                    CHECK_INT(tpl[i] & ~fire, base[i] & ~fire);
                }
                int first[2], end[2], base_first[2], base_end[2];
                for (int f = 0; f < 2; f++) {
                    const uint16_t bit = f ? PRINTCART_OUT_F5 : PRINTCART_OUT_F3;
                    CHECK_INT(runs_of(tpl, base_len, bit, &first[f], &end[f], 1), 1);
                    CHECK_INT(runs_of(base, base_len, bit, &base_first[f], &base_end[f], 1), 1);
                    CHECK_INT(first[f], base_first[f]);
                    CHECK_INT(end[f] - first[f], words);
                }
            }
            const int n = printcart_generate_waveform(w, tpl, noz, len);
            CHECK_INT(printcart_check_waveform(w, n, words), PRINTCART_CHECK_OK);
            int lengths[32];
            CHECK_INT(pulse_runs(w, n, PRINTCART_OUT_F3, lengths, 32), 14);
            CHECK_INT(lengths[13], words);
            for (int i = 0; i < n; i++) {
                CHECK(!((w[i] & PRINTCART_OUT_F3) && (w[i] & PRINTCART_OUT_F5)));
            }
        }
    }
    // The pulse limit is the live one: 8 words at the stock clock (2.8 us, the hardware's warm-up), not 9.
    CHECK(printcart_pulse_ns(8, PRINTCART_BUS_HZ_STOCK) <= PRINTCART_WARM_MAX_NS);
    CHECK(printcart_pulse_ns(9, PRINTCART_BUS_HZ_STOCK) > PRINTCART_WARM_MAX_NS);
    // The heater duty: 2.9 us every 500 us (2 kHz) and the old default, 0.6 us every 151 us; not 2.7 us every 400 us.
    CHECK(printcart_warm_duty_ok(2900, 500));
    CHECK(!printcart_warm_duty_ok(2900, 499));
    CHECK(printcart_warm_duty_ok(2700, 508));
    CHECK(!printcart_warm_duty_ok(2700, 400));
    CHECK(printcart_warm_duty_ok(600, 151));
    // A short warm-up column is as long as the template's own, so it runs every 192 us at the stock clock
    // (color_b_late).
    CHECK_INT(printcart_min_period_us(printcart_template_build_warm(tpl, PRINTCART_TEMPLATE_MAX_LEN,
                                                                   PRINTCART_TPL_COLOR_B_LATE, 2),
                                      PRINTCART_BUS_HZ_STOCK),
              192);
}

// The bank test: one position a column, `first` then `last` in turns of `repeat`. Through the real waveform, positions
// 30 and 86 of each colour fire in the same packet, 30 on F3 (PWRA) and 86 on F5 (PWRB): one fire pulse a column, on
// that packet, with exactly one data line LOW at that bit (p and p + 56 always share a packet, on opposite fire lines).
static void test_bank_pair(void)
{
    static uint16_t w[MAX_WORDS];
    uint16_t tpl[PRINTCART_TEMPLATE_MAX_LEN];
    const int len = build(tpl, PRINTCART_TPL_COLOR_B_LATE, PRINTCART_BASE_FIRE_WORDS);
    const int packet_words = len + 8;  // 8 idle words after each packet
    for (int c = 0; c < 3; c++) {
        const printcart_random_t r = {.density = 0, .repeat = 2, .colors = (uint8_t)(1 << c), .first = 30, .last = 86};
        CHECK(printcart_random_valid(&r));
        printcart_random_plan_t plan;
        printcart_random_plan(&plan, &r);
        int packet_of[2] = {-1, -1};
        for (uint32_t k = 0; k < 8; k++) {
            uint8_t noz[PRINTCART_NOZDATA_SZ], want[PRINTCART_NOZDATA_SZ] = {0};
            printcart_pattern_pair(noz, k, &plan);
            const int b = (int)((k / 2) & 1);  // A A B B A A ...
            printcart_fire_nozzle_color(want, b ? 86 : 30, c);
            CHECK(!memcmp(noz, want, sizeof(noz)));
            const int n = printcart_generate_waveform(w, tpl, noz, len);
            CHECK_INT(printcart_check_waveform(w, n, PRINTCART_BASE_FIRE_WORDS), PRINTCART_CHECK_OK);
            int f3[16], f5[16];
            CHECK_INT(pulse_runs(w, n, PRINTCART_OUT_F3, f3, 16), b ? 0 : 1);
            CHECK_INT(pulse_runs(w, n, PRINTCART_OUT_F5, f5, 16), b ? 1 : 0);
            const uint16_t line = b ? PRINTCART_OUT_F5 : PRINTCART_OUT_F3;
            int first = -1;
            for (int i = 0; i < n && first < 0; i++) {
                if (w[i] & line) {
                    first = i;
                }
            }
            CHECK(first >= 0);
            const int packet = first / packet_words;
            CHECK(packet_of[b] < 0 || packet_of[b] == packet);
            packet_of[b] = packet;
        }
        CHECK(packet_of[0] >= 0 && packet_of[0] == packet_of[1]);
        uint8_t decoded[PRINTCART_NOZDATA_SZ], noz[PRINTCART_NOZDATA_SZ];
        printcart_pattern_pair(noz, 0, &plan);
        const int n = printcart_generate_waveform(w, tpl, noz, len);
        CHECK(decode(w, n, decoded, PRINTCART_TPL_COLOR_B_LATE) > 0);
        CHECK(!memcmp(decoded, noz, sizeof(noz)));
    }
    for (int p = 0; p < 56; p++) {
        for (int c = 0; c < 3; c++) {
            uint8_t a[PRINTCART_NOZDATA_SZ] = {0}, b[PRINTCART_NOZDATA_SZ] = {0};
            printcart_fire_nozzle_color(a, p, c);
            printcart_fire_nozzle_color(b, p + 56, c);
            for (int i = 0; i < PRINTCART_NOZDATA_SZ; i++) {
                CHECK((a[i] != 0) == (b[i] != 0));     // the same packet and data line
                CHECK(!(a[i] & 0xF0) && !(b[i] & 0x0F));  // a: bits 0-3 (F3), b: bits 4-7 (F5)
            }
        }
    }
    // first == last: that position every column.
    const printcart_random_t one = {.repeat = 1, .colors = 2, .first = 86, .last = 86};
    printcart_random_plan_t plan;
    printcart_random_plan(&plan, &one);
    uint8_t noz[PRINTCART_NOZDATA_SZ], want[PRINTCART_NOZDATA_SZ] = {0};
    printcart_fire_nozzle_color(want, 86, 1);
    for (uint32_t k = 0; k < 4; k++) {
        printcart_pattern_pair(noz, k, &plan);
        CHECK(!memcmp(noz, want, sizeof(noz)));
    }
}

// Rising edges of every bus line in a column, to show a gap adds none.
static void edge_counts(const uint16_t *w, int n, int *counts)
{
    for (int b = 0; b < 12; b++) {
        counts[b] = 0;
        for (int i = 0; i < n; i++) {
            counts[b] += (w[i] >> b & 1) && (i == 0 || !(w[i - 1] >> b & 1));
        }
    }
}

// The fire gap: a word between F3 and F5 held `gap` words longer, in every template and at every pulse length
// (color_b_late at 6 words: word 19, all LOW, so F5 starts 2 + gap words after F3 ends). The column is the stock one
// with those words in every packet: no line gets an edge more or less, the data decodes the same, F3 keeps its place
// and every pulse its length, and F5 comes `gap` words later. With the longest live pulse and the longest gap a column
// still fits the stock column period (504 us).
static void test_fire_gap(void)
{
    static const int fires[] = {PRINTCART_MIN_FIRE_WORDS, 4, 5, PRINTCART_BASE_FIRE_WORDS, 8, 12,
                                PRINTCART_MAX_FIRE_WORDS};
    static const int gaps[] = {0, 1, 20, PRINTCART_FIRE_GAP_MAX_WORDS};
    uint16_t plain[PRINTCART_TEMPLATE_MAX_LEN], tpl[PRINTCART_TEMPLATE_MAX_LEN];
    static uint16_t w0[MAX_WORDS], w[MAX_WORDS];
    for (int id = 0; id < PRINTCART_TEMPLATE_COUNT; id++) {
        if (!printcart_template_selectable((printcart_template_id_t)id)) {
            continue;
        }
        for (size_t f = 0; f < sizeof(fires) / sizeof(fires[0]); f++) {
            const int fire = fires[f];
            const int len0 = build(plain, id, fire);
            CHECK(len0 > 0);
            int f3_first, f3_end, f5_first, f5_end;
            CHECK_INT(runs_of(plain, len0, PRINTCART_OUT_F3, &f3_first, &f3_end, 1), 1);
            CHECK_INT(runs_of(plain, len0, PRINTCART_OUT_F5, &f5_first, &f5_end, 1), 1);
            for (size_t g = 0; g < sizeof(gaps) / sizeof(gaps[0]); g++) {
                const int gap = gaps[g];
                const int len = printcart_template_build_gap(tpl, PRINTCART_TEMPLATE_MAX_LEN,
                                                             (printcart_template_id_t)id, fire, gap);
                CHECK_INT(len, len0 + gap);
                if (len != len0 + gap) {
                    continue;
                }
                // Some word h between the pulses is held: up to it as before, then gap copies, then the rest.
                int held = -1;
                for (int h = f3_end; h < f5_first && held < 0; h++) {
                    int same = memcmp(tpl, plain, sizeof(tpl[0]) * (size_t)(h + 1)) == 0 &&
                               memcmp(&tpl[h + 1 + gap], &plain[h + 1], sizeof(tpl[0]) * (size_t)(len0 - h - 1)) == 0;
                    for (int i = 1; i <= gap; i++) {
                        same = same && tpl[h + i] == plain[h];
                    }
                    held = same ? h : -1;
                }
                CHECK(held >= 0);
                if (id == PRINTCART_TPL_COLOR_B_LATE && fire == PRINTCART_BASE_FIRE_WORDS) {
                    CHECK_INT(f3_end, 19);
                    CHECK_INT(held, 19);
                    CHECK_INT(plain[held], 0);
                    CHECK_INT(f5_first - f3_end, 2);
                }
                for (int trial = 0; trial < 20; trial++) {
                    uint8_t noz[PRINTCART_NOZDATA_SZ], back[PRINTCART_NOZDATA_SZ];
                    for (int i = 0; i < PRINTCART_NOZDATA_SZ; i++) {
                        noz[i] = trial ? rnd8() : 0xFF;
                    }
                    noz[0] |= 1;
                    const int n0 = printcart_generate_waveform(w0, plain, noz, len0);
                    const int n = printcart_generate_waveform(w, tpl, noz, len);
                    CHECK_INT(n, PRINTCART_WAVEFORM_WORDS(len));
                    CHECK_INT(printcart_check_waveform(w, n, fire), PRINTCART_CHECK_OK);
                    CHECK_INT(decode(w, n, back, id), 14 * 8);
                    CHECK(memcmp(noz, back, sizeof(noz)) == 0);
                    int e0[12], e[12];
                    edge_counts(w0, n0, e0);
                    edge_counts(w, n, e);
                    CHECK(memcmp(e0, e, sizeof(e)) == 0);
                    if (trial == 0) {
                        // Every nozzle: in each packet F3 where it was, F5 `gap` words later, both `fire` words long.
                        int first[14], end[14];
                        CHECK_INT(runs_of(w, n, PRINTCART_OUT_F3, first, end, 14), 14);
                        for (int k = 0; k < 14; k++) {
                            CHECK_INT(first[k], k * (len + 8) + f3_first);
                            CHECK_INT(end[k] - first[k], fire);
                        }
                        CHECK_INT(runs_of(w, n, PRINTCART_OUT_F5, first, end, 14), 14);
                        for (int k = 0; k < 14; k++) {
                            CHECK_INT(first[k], k * (len + 8) + f5_first + gap);
                            CHECK_INT(end[k] - first[k], fire);
                        }
                    }
                }
            }
        }
    }
    // Out of range, no room, and a template whose F5 comes before F3.
    const int len0 = build(plain, PRINTCART_TPL_COLOR_B_LATE, PRINTCART_BASE_FIRE_WORDS);
    memcpy(tpl, plain, sizeof(plain));
    CHECK_INT(printcart_template_add_gap(tpl, len0, PRINTCART_TEMPLATE_MAX_LEN, -1), -1);
    CHECK_INT(printcart_template_add_gap(tpl, len0, PRINTCART_TEMPLATE_MAX_LEN, PRINTCART_FIRE_GAP_MAX_WORDS + 1), -1);
    CHECK_INT(printcart_template_add_gap(tpl, len0, len0 + 4, 5), -1);
    CHECK(memcmp(tpl, plain, sizeof(tpl[0]) * (size_t)len0) == 0);
    for (int i = 0; i < len0; i++) {
        const uint16_t f3 = tpl[i] & PRINTCART_OUT_F3, f5 = tpl[i] & PRINTCART_OUT_F5;
        tpl[i] = (uint16_t)((tpl[i] & ~(PRINTCART_OUT_F3 | PRINTCART_OUT_F5)) | (f3 ? PRINTCART_OUT_F5 : 0) |
                            (f5 ? PRINTCART_OUT_F3 : 0));
    }
    CHECK_INT(printcart_template_add_gap(tpl, len0, PRINTCART_TEMPLATE_MAX_LEN, 5), -1);
    // The longest live pulse (8 words) and even the Klipper link's longest (12) with the longest gap fit the stock
    // column period of 504 us (847 dpi at 59.5 mm/s) and the stock spit's 508 us; 16.8 us of gap at the stock clock.
    CHECK(printcart_min_period_us(printcart_template_build_gap(tpl, PRINTCART_TEMPLATE_MAX_LEN,
                                                               PRINTCART_TPL_COLOR_B_LATE, 12,
                                                               PRINTCART_FIRE_GAP_MAX_WORDS),
                                  PRINTCART_BUS_HZ_STOCK) <= 504);
    CHECK(printcart_pulse_ns(PRINTCART_FIRE_GAP_MAX_WORDS, PRINTCART_BUS_HZ_STOCK) <= 16801);
}

// The stock pattern as it was before the random pattern generalised it, to show its columns didn't change.
static uint32_t ref_fmix32(uint32_t h)
{
    h ^= h >> 16;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13;
    h *= 0xC2B2AE35u;
    h ^= h >> 16;
    return h;
}

static void ref_stock(uint8_t *noz, uint32_t k)
{
    memset(noz, 0, PRINTCART_NOZDATA_SZ);
    uint32_t s = ref_fmix32((k / 2) ^ 0x5DEECE66u);
    for (int c = 0; c < 3; c++) {
        for (int p = 14; p <= 85; p++) {
            s += 0x9E3779B9u;
            if ((ref_fmix32(s) >> 22) < 255) {
                printcart_fire_nozzle_color(noz, p, c);
            }
        }
    }
}

// zlib's CRC-32, for test vectors the add-on's Python generator checks too.
static uint32_t crc32_of(const uint8_t *p, size_t n, uint32_t crc)
{
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++) {
            crc = (crc & 1) ? 0xEDB88320u ^ (crc >> 1) : crc >> 1;
        }
    }
    return ~crc;
}

static uint32_t random_crc(const printcart_random_t *r, int columns)
{
    printcart_random_plan_t plan;
    printcart_random_plan(&plan, r);
    uint32_t crc = 0;
    uint8_t noz[PRINTCART_NOZDATA_SZ];
    for (int k = 0; k < columns; k++) {
        printcart_pattern_random(noz, (uint32_t)k, &plan);
        crc = crc32_of(noz, sizeof(noz), crc);
    }
    return crc;
}

// Which (data line, packet, bit) slot colour position p of colour c is.
static void slot_of(int c, int p, int *byte, int *bit)
{
    uint8_t one[PRINTCART_NOZDATA_SZ] = {0};
    printcart_fire_nozzle_color(one, p, c);
    for (int i = 0; i < PRINTCART_NOZDATA_SZ; i++) {
        for (int b = 0; b < 8; b++) {
            if (one[i] & (1u << b)) {
                *byte = i;
                *bit = b;
            }
        }
    }
}

// The LCD clock settings the bus programs, worked out from the clock alone (so a run's setting never depends on the
// one before), and the check every live run's measured clock has to pass. On 2026-11-25 the stock clock measured 18.491
// MHz after some our-clock runs: the stock setting's dividers with an our-clock setting's pixel divider (1) is 20 MHz.
// A live column's time against its clock (the player's per-column check), with the stock clock's 490-word column
// (171.5 us, 1715 ticks at 10 MHz): latency that makes single columns look long is tolerated, as on hardware on
// 2026-11-24 (-16 % to -20 %); three in a row, or one column 1.5 times too fast (the 18.49 MHz failure), stop the run.
static void test_column_clock(void)
{
    const uint32_t words = 490, expected = 1715;
    const uint32_t lo = expected * 100 / 105, hi = expected * 100 / 92 + 100, gross_lo = expected * 2 / 3;
    const uint32_t ok = 1740, latency = 2146 /* 2.283 MHz */, fast = (uint32_t)((uint64_t)words * 10000000u / 18491000u);
    uint8_t run = 0;
    CHECK_INT(printcart_column_clock(ok, lo, hi, gross_lo, &run), PRINTCART_COLUMN_CLOCK_OK);
    CHECK_INT(printcart_column_clock(latency, lo, hi, gross_lo, &run), PRINTCART_COLUMN_CLOCK_OUTLIER);
    CHECK_INT(printcart_column_clock(ok, lo, hi, gross_lo, &run), PRINTCART_COLUMN_CLOCK_OK);
    CHECK_INT(run, 0);
    for (int i = 0; i < 100; i++) {  // one in every other column: never three in a row
        CHECK_INT(printcart_column_clock(i % 2 ? latency : ok, lo, hi, gross_lo, &run) == PRINTCART_COLUMN_CLOCK_FAULT,
                  0);
    }
    run = 0;
    CHECK_INT(printcart_column_clock(latency, lo, hi, gross_lo, &run), PRINTCART_COLUMN_CLOCK_OUTLIER);
    CHECK_INT(printcart_column_clock(expected * 3, lo, hi, gross_lo, &run), PRINTCART_COLUMN_CLOCK_OUTLIER);
    CHECK_INT(printcart_column_clock(latency, lo, hi, gross_lo, &run), PRINTCART_COLUMN_CLOCK_FAULT);
    // Too fast is a wrong clock at once; a little fast only counts.
    run = 0;
    CHECK_INT(fast, 264);  // 490 words at 18.491 MHz: 26.5 us
    CHECK_INT(printcart_column_clock(fast, lo, hi, gross_lo, &run), PRINTCART_COLUMN_CLOCK_FAULT);
    CHECK_INT(printcart_column_clock(lo - 20, lo, hi, gross_lo, &run), PRINTCART_COLUMN_CLOCK_OUTLIER);
    // Exactly 1.5 times too fast is a wrong clock too; a tick longer only counts.
    run = 0;
    CHECK_INT(printcart_column_clock(gross_lo, lo, hi, gross_lo, &run), PRINTCART_COLUMN_CLOCK_FAULT);
    CHECK_INT(run, 0);
    CHECK_INT(printcart_column_clock(gross_lo + 1, lo, hi, gross_lo, &run), PRINTCART_COLUMN_CLOCK_OUTLIER);
}

static void test_lcd_clock(void)
{
    printcart_lcd_clock_t c = printcart_lcd_clock_for_hz(PRINTCART_BUS_HZ_DEFAULT);
    CHECK_INT(c.src, PRINTCART_LCD_SRC_PLL160M);
    CHECK_INT(c.div_num, 48);
    CHECK_INT(c.pixel_div, 1);
    CHECK(!c.no_blank);
    CHECK_INT(printcart_lcd_clock_hz(&c), PRINTCART_BUS_HZ_DEFAULT);
    c = printcart_lcd_clock_for_hz(20000);  // the console's slow mode
    CHECK_INT(printcart_lcd_clock_hz(&c), 20000);
    const printcart_lcd_clock_t stock = printcart_lcd_clock_stock();
    CHECK_INT(stock.src, PRINTCART_LCD_SRC_XTAL);
    CHECK_INT(stock.div_num, 1);
    CHECK_INT(stock.pixel_div, 7);
    CHECK(stock.no_blank);
    CHECK_INT(printcart_lcd_clock_hz(&stock), PRINTCART_BUS_HZ_STOCK);
    // The stock setting is the same whatever was set before it (only the console's slow mode sets another now).
    const printcart_lcd_clock_t again = printcart_lcd_clock_stock();
    CHECK(memcmp(&again, &stock, sizeof(stock)) == 0);
    // The bad state: XTAL / 2 with no pixel divider, 20 MHz; it measured 18.491. A live run is refused at either.
    const printcart_lcd_clock_t bad = {PRINTCART_LCD_SRC_XTAL, 1, 1, true};
    CHECK_INT(printcart_lcd_clock_hz(&bad), 20000000);
    CHECK(!printcart_bus_hz_ok(printcart_lcd_clock_hz(&bad), PRINTCART_BUS_HZ_STOCK));
    CHECK(!printcart_bus_hz_ok(18491000, PRINTCART_BUS_HZ_STOCK));
    // What the board measured when the clock was right passes: 2.815-2.823 MHz.
    CHECK(printcart_bus_hz_ok(2815000, PRINTCART_BUS_HZ_STOCK));
    CHECK(printcart_bus_hz_ok(2823000, PRINTCART_BUS_HZ_STOCK));
    // At most 5 % fast and 8 % slow.
    CHECK(printcart_bus_hz_ok(2999999, PRINTCART_BUS_HZ_STOCK));
    CHECK(!printcart_bus_hz_ok(3000000, PRINTCART_BUS_HZ_STOCK));
    CHECK(printcart_bus_hz_ok(2628571, PRINTCART_BUS_HZ_STOCK));
    CHECK(!printcart_bus_hz_ok(2628570, PRINTCART_BUS_HZ_STOCK));
    CHECK(!printcart_bus_hz_ok(0, PRINTCART_BUS_HZ_STOCK));
}

// The random pattern: the stock settings give the stock pattern's columns exactly; each knob does what it says.
static void test_random_pattern(void)
{
    uint8_t a[PRINTCART_NOZDATA_SZ], b[PRINTCART_NOZDATA_SZ];
    printcart_random_plan_t plan;
    const printcart_random_t stock = PRINTCART_RANDOM_STOCK;
    CHECK(printcart_random_valid(&stock));
    printcart_random_plan(&plan, &stock);
    for (uint32_t k = 0; k < 2000; k++) {
        ref_stock(a, k);
        printcart_pattern_random(b, k, &plan);
        CHECK(memcmp(a, b, sizeof(a)) == 0);
        printcart_pattern_stock(b, k);
        CHECK(memcmp(a, b, sizeof(a)) == 0);
    }

    // One colour alone fires exactly its part of the three-colour columns.
    printcart_random_t r = stock;
    r.colors = 2;  // magenta, D2
    printcart_random_plan(&plan, &r);
    for (uint32_t k = 0; k < 500; k++) {
        ref_stock(a, k);
        printcart_pattern_random(b, k, &plan);
        for (int i = 0; i < PRINTCART_NOZDATA_SZ; i++) {
            CHECK_INT(b[i], i / 14 == 1 ? a[i] : 0);
        }
    }

    // Density, positions and repeat: positions 20-40 of cyan and yellow at 50 %, each column three times.
    r = (printcart_random_t){.density = 512, .repeat = 3, .colors = 5, .first = 20, .last = 40, .per_pulse = 0};
    CHECK(printcart_random_valid(&r));
    printcart_random_plan(&plan, &r);
    int fired = 0, possible = 0;
    for (uint32_t m = 0; m < 600; m++) {
        printcart_pattern_random(a, 3 * m, &plan);
        for (int j = 1; j < 3; j++) {
            printcart_pattern_random(b, 3 * m + (uint32_t)j, &plan);
            CHECK(memcmp(a, b, sizeof(a)) == 0);
        }
        for (int c = 0; c < 3; c++) {
            for (int p = 0; p < PRINTCART_COLOR_POSITIONS; p++) {
                int byte = 0, bit = 0;
                slot_of(c, p, &byte, &bit);
                const bool on = a[byte] & (1u << bit);
                if (c == 1 || p < 20 || p > 40) {
                    CHECK(!on);
                } else {
                    possible++;
                    fired += on;
                }
            }
        }
    }
    CHECK(fired > possible * 46 / 100 && fired < possible * 54 / 100);
    r.density = PRINTCART_RANDOM_FULL;
    printcart_random_plan(&plan, &r);
    printcart_pattern_random(a, 7, &plan);
    int all = 0;
    for (int i = 0; i < PRINTCART_NOZDATA_SZ; i++) {
        all += __builtin_popcount(a[i]);
    }
    CHECK_INT(all, 2 * 21);
    r.density = 0;
    printcart_random_plan(&plan, &r);
    printcart_pattern_random(a, 7, &plan);
    for (int i = 0; i < PRINTCART_NOZDATA_SZ; i++) {
        CHECK_INT(a[i], 0);
    }

    // Exactly k heaters on every fire pulse (all of them where fewer are eligible), only selected ones.
    for (int k = 1; k <= PRINTCART_RANDOM_PER_PULSE_MAX; k++) {
        r = (printcart_random_t){.density = 0, .repeat = 1, .colors = 7, .first = 14, .last = 85, .per_pulse = (uint8_t)k};
        printcart_random_plan(&plan, &r);
        for (uint32_t col = 0; col < 50; col++) {
            printcart_pattern_random(a, col, &plan);
            for (int packet = 0; packet < 14; packet++) {
                for (int half = 0; half < 2; half++) {
                    int n = 0;
                    for (int line = 0; line < 3; line++) {
                        n += __builtin_popcount(a[line * 14 + packet] & (half ? 0xF0 : 0x0F));
                    }
                    const int eligible = plan.count[packet][half];
                    CHECK_INT(n, k < eligible ? k : eligible);
                }
            }
            for (int c = 0; c < 3; c++) {
                for (int p = 0; p < PRINTCART_COLOR_POSITIONS; p++) {
                    int byte = 0, bit = 0;
                    slot_of(c, p, &byte, &bit);
                    if (p < 14 || p > 85) {
                        CHECK(!(a[byte] & (1u << bit)));
                    }
                }
            }
        }
    }
    // Positions 14-85: 3 bits (1-3) on every F3 pulse per colour, so 9 eligible; F5 has bits 4 and 5, and bit 6 for
    // positions 84 and 85 only.
    CHECK_INT(plan.count[0][0], 9);

    // Out of range settings.
    r = stock;
    r.density = PRINTCART_RANDOM_FULL + 1;
    CHECK(!printcart_random_valid(&r));
    r = stock;
    r.repeat = 0;
    CHECK(!printcart_random_valid(&r));
    r = stock;
    r.colors = 0;
    CHECK(!printcart_random_valid(&r));
    r = stock;
    r.first = 50;
    r.last = 49;
    CHECK(!printcart_random_valid(&r));
    r = stock;
    r.last = PRINTCART_COLOR_POSITIONS;
    CHECK(!printcart_random_valid(&r));
    r = stock;
    r.per_pulse = PRINTCART_RANDOM_PER_PULSE_MAX + 1;
    CHECK(!printcart_random_valid(&r));

    // Test vectors shared with the add-on's Python generator (tests/test_polydye.py, RandomPattern): CRC-32 of 64
    // columns, one after the other.
    const printcart_random_t vec[] = {
        PRINTCART_RANDOM_STOCK,
        {.density = 512, .repeat = 1, .colors = 1, .first = 0, .last = 111, .per_pulse = 0},
        {.density = 0, .repeat = 2, .colors = 6, .first = 10, .last = 99, .per_pulse = 3},
    };
    const uint32_t want[] = {0xfc3951e1u, 0x502d7ac6u, 0xebc10779u};
    for (size_t i = 0; i < sizeof(vec) / sizeof(vec[0]); i++) {
        CHECK_INT(random_crc(&vec[i], 64), want[i]);
    }
}

// Runs of `bit` in w[0..n): their first words and where they end (the first word after them). Returns the count.
static int runs_of(const uint16_t *w, int n, uint16_t bit, int *first, int *end, int max_runs)
{
    int runs = 0;
    for (int i = 0; i < n; i++) {
        if ((w[i] & bit) && (i == 0 || !(w[i - 1] & bit))) {
            int j = i;
            while (j < n && (w[j] & bit)) {
                j++;
            }
            if (runs < max_runs) {
                first[runs] = i;
                end[runs] = j;
            }
            runs++;
        }
    }
    return runs;
}

int main(void)
{
    test_removed_templates();
    test_round_trip_all_templates();
    test_color_b_late_rule();
    test_warm_templates();
    test_bank_pair();
    test_fire_gap();
    test_fire_pulse_lengths();
    test_fire_lines_follow_data_nibbles();
    test_stock_pattern();
    test_random_pattern();
    test_lcd_clock();
    test_column_clock();
    test_empty_column_is_all_zero();
    test_template_build_limits();
    test_short_pulses_end_early();
    test_clock_limits();
    test_guard_rejects_bad_waveforms();
    test_nozzle_maps_are_bijections();
    return test_report();
}
