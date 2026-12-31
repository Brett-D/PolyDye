#include "cart_cmds.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "board.h"
#include "cart_level.h"
#include "esp_console.h"
#include "esp_heap_caps.h"
#include "esp_rom_sys.h"
#include "printcart_bus.h"
#include "printcart_patterns.h"
#include "printcart_player.h"
#include "printcart_selftest.h"

// ---- test patterns -----------------------------------------------------------------------------------------

typedef enum {
    PAT_NONE,
    PAT_ALL,
    PAT_NOZZLE,
    PAT_WALK,
    PAT_CHECKER,
} pattern_kind_t;

typedef struct {
    pattern_kind_t kind;
    int nozzle;
    uint32_t count;
    uint32_t index;
    bool black;
} pattern_t;

static pattern_t s_pattern;

static void fire_position(uint8_t *noz, int p, bool black)
{
    if (black) {
        printcart_fire_nozzle_black(noz, p, 0);
        printcart_fire_nozzle_black(noz, p, 1);
    } else {
        for (int c = 0; c < 3; c++) {
            printcart_fire_nozzle_color(noz, p, c);
        }
    }
}

static bool pattern_next(uint8_t *noz, void *ctx)
{
    pattern_t *p = ctx;
    if (p->index >= p->count) {
        return false;
    }
    const int positions = p->black ? PRINTCART_BLACK_POSITIONS : PRINTCART_COLOR_POSITIONS;
    switch (p->kind) {
    case PAT_ALL:
        memset(noz, 0xFF, PRINTCART_NOZDATA_SZ);
        break;
    case PAT_NOZZLE:
        fire_position(noz, p->nozzle, p->black);
        break;
    case PAT_WALK:
        fire_position(noz, (int)(p->index % positions), p->black);
        break;
    case PAT_CHECKER:
        for (int i = (int)(p->index & 1); i < positions; i += 2) {
            fire_position(noz, i, p->black);
        }
        break;
    case PAT_NONE:
    default:
        break;
    }
    p->index++;
    return true;
}

static bool parse_pattern(const char *s, pattern_t *p)
{
    memset(p, 0, sizeof(*p));
    printcart_player_config_t cfg;
    printcart_player_get_config(&cfg);
    p->black = cfg.tpl == PRINTCART_TPL_BLACK_A || cfg.tpl == PRINTCART_TPL_BLACK_B;
    if (strcmp(s, "all") == 0) {
        p->kind = PAT_ALL;
    } else if (strcmp(s, "none") == 0) {
        p->kind = PAT_NONE;
    } else if (strcmp(s, "walk") == 0) {
        p->kind = PAT_WALK;
    } else if (strcmp(s, "checker") == 0) {
        p->kind = PAT_CHECKER;
    } else if (strncmp(s, "nozzle:", 7) == 0) {
        p->kind = PAT_NOZZLE;
        p->nozzle = atoi(s + 7);
        int positions = p->black ? PRINTCART_BLACK_POSITIONS : PRINTCART_COLOR_POSITIONS;
        if (p->nozzle < 0 || p->nozzle >= positions) {
            printf("nozzle must be 0..%d\n", positions - 1);
            return false;
        }
    } else {
        printf("unknown pattern '%s' (all, none, walk, checker, nozzle:<n>; mid and sparse were removed)\n", s);
        return false;
    }
    return true;
}

bool cart_pattern_render(const char *name, uint32_t count, uint8_t *out)
{
    pattern_t p;
    if (!parse_pattern(name, &p)) {
        return false;
    }
    p.count = count;
    memset(out, 0, (size_t)count * PRINTCART_NOZDATA_SZ);
    for (uint32_t i = 0; i < count; i++) {
        pattern_next(out + (size_t)i * PRINTCART_NOZDATA_SZ, &p);
    }
    return true;
}

// ---- static levels for the multimeter -----------------------------------------------------------------------

static int cmd_level(int argc, char **argv)
{
    if (argc == 3 && strcmp(argv[2], "off") == 0) {
        cart_level_off();
        return 0;
    }
    static const char *const modes[] = {"low", "high", "slow"};
    int mode = -1;
    for (int i = 0; argc == 4 && i < 3; i++) {
        if (strcmp(argv[3], modes[i]) == 0) {
            mode = i;
        }
    }
    if (mode < 0) {
        printf("usage: cart level <d1|d2|d3|csync|s1..s5|dclk> <high|low|slow>   or   cart level off\n");
        return 1;
    }
    int bit = cart_level_bit_by_name(argv[2]);
    if (bit < 0) {
        printf("cart level: unknown line '%s' (F3/F5 are never driven statically)\n", argv[2]);
        return 1;
    }
    if (cart_level_set(bit, (cart_level_mode_t)mode) != ESP_OK) {
        printf("cart level: stop the run first\n");
        return 1;
    }
    printf("IO%d %s. Boost %s. Back to LOW with `cart level off`, or after 5 minutes.\n", cart_level_gpio(bit), argv[3],
           board_boost_get() ? "ON: a HIGH output reads its rail (about 7.6 V or 12.6 V)"
                             : "off: the rails still sit at about 5 V (supply passthrough), so a HIGH output reads ~5 V");
    return 0;
}

// ---- dump ---------------------------------------------------------------------------------------------------

static int cmd_dump(int argc, char **argv)
{
    pattern_t pat;
    if (!parse_pattern(argc >= 3 ? argv[2] : "all", &pat)) {
        return 1;
    }
    pat.count = 1;
    uint8_t noz[PRINTCART_NOZDATA_SZ] = {0};
    pattern_next(noz, &pat);
    uint16_t *w = heap_caps_malloc(PRINTCART_BUS_SLOT_WORDS * sizeof(uint16_t), MALLOC_CAP_DEFAULT);
    if (!w) {
        return 1;
    }
    int n = printcart_player_render(noz, true, w, PRINTCART_BUS_SLOT_WORDS);
    printf("nozzle data:");
    for (int i = 0; i < PRINTCART_NOZDATA_SZ; i++) {
        printf("%s%02x", i % 14 ? " " : "\n  ", noz[i]);
    }
    printf("\n%d words (bit 0 D1 ... bit 11 F5), live waveform:\n", n);
    for (int i = 0; i < n; i++) {
        printf("%03x%s", w[i], (i % 16 == 15 || i == n - 1) ? "\n" : " ");
    }
    free(w);
    return 0;
}

// ---- main command -------------------------------------------------------------------------------------------

static const char *s_output_names[] = {"sim", "nofire", "slow", "live"};

static void print_status(void)
{
    printcart_player_config_t cfg;
    printcart_player_status_t st;
    printcart_player_get_config(&cfg);
    printcart_player_get_status(&st);
    uint32_t hz = printcart_player_bus_hz(&cfg);
    printf("template %s, fire pulse %d words = %lu ns, output %s", printcart_templates[cfg.tpl].name, cfg.fire_words,
           (unsigned long)((uint64_t)cfg.fire_words * 1000000000ULL / hz), s_output_names[cfg.output]);
    if (cfg.output == PRINTCART_OUT_SLOW) {
        printf(" (bus %lu Hz)", (unsigned long)cfg.slow_hz);
    } else {
        printf(" (%s clock, %lu Hz)", printcart_clock_name(cfg.clock), (unsigned long)hz);
    }
    if (cfg.fire_gap) {
        printf("\nfire gap %d words = %lu ns from F3's end to S5/F5", cfg.fire_gap,
               (unsigned long)((uint64_t)cfg.fire_gap * 1000000000ULL / hz));
    }
    if (printcart_player_pulse_ns(&cfg) > PRINTCART_MAX_FIRE_NS) {
        printf("\nfire pulse longer than %d ns: live runs are refused", PRINTCART_MAX_FIRE_NS);
    }
    if (st.measured_hz) {
        printf("\nlast column measured on the bus: %lu Hz", (unsigned long)st.measured_hz);
    }
    int words = st.column_words;
    printf("\ncolumn: %d words = %lu us on the bus\n", words, (unsigned long)((uint64_t)words * 1000000 / hz));
    printf("%s%s, boost %s, %s\n", st.running ? "RUNNING" : "idle", st.waiting_for_trigger ? " (waiting for trigger)" : "",
           board_boost_get() ? "ON" : "off",
           st.armed ? "ARMED" : "not armed");
    if (st.armed && st.armed_left_s == UINT32_MAX) {
        printf("armed by the Klipper link until disabled\n");
    } else if (st.armed) {
        printf("armed for another %lu s\n", (unsigned long)st.armed_left_s);
    }
    printf("last run: %lu columns, %lu underruns, %lu overruns, %lu failed checks, worst column lateness %lu.%lu us, "
           "slowest column preparation %lu.%lu us%s%s\n",
           (unsigned long)st.columns_sent, (unsigned long)st.underruns, (unsigned long)st.overruns,
           (unsigned long)st.checks_failed, (unsigned long)(st.late_max_ticks / 10), (unsigned long)(st.late_max_ticks % 10),
           (unsigned long)(st.fill_max_ticks / 10), (unsigned long)(st.fill_max_ticks % 10),
           st.last_fault ? ", fault: " : "", st.last_fault ? st.last_fault : "");
    if (st.clock_probes) {
        printf("bus clock checks since power-up: %lu, set up again %lu time(s), refused %lu; last measured %lu Hz\n",
               (unsigned long)st.clock_probes, (unsigned long)st.clock_resets, (unsigned long)st.clock_refused,
               (unsigned long)st.clock_probe_hz);
    }
    if (st.clock_outliers) {
        printf("%lu live column(s) of the last run measured outside the clock bounds (interrupt latency unless %d in a "
               "row)\n", (unsigned long)st.clock_outliers, PRINTCART_COLUMN_CLOCK_RUN);
    }
}

static int set_field(printcart_config_field_t field, uint32_t value)
{
    esp_err_t err = printcart_player_set(field, value);
    if (err != ESP_OK) {
        printf("cart: %s\n", esp_err_to_name(err));
        return 1;
    }
    print_status();
    return 0;
}

static uint32_t default_period_us(void)
{
    printcart_player_config_t cfg;
    printcart_player_status_t st;
    printcart_player_get_config(&cfg);
    printcart_player_get_status(&st);
    uint32_t hz = printcart_player_bus_hz(&cfg);
    uint32_t col_us = (uint32_t)((uint64_t)st.column_words * 1000000 / hz);
    uint32_t p = col_us + col_us / 4 + 100;
    return p < 1000 ? 1000 : p;
}

static int cmd_start(int argc, char **argv, printcart_timing_t timing)
{
    if (argc < 3) {
        printf("usage: cart %s <all|none|walk|checker|nozzle:<n>> [columns] [period_us]\n", argv[1]);
        return 1;
    }
    printcart_player_status_t st;
    printcart_player_get_status(&st);
    if (st.running) {
        printf("cart: a run is active (`cart stop` first)\n");
        return 1;
    }
    if (!parse_pattern(argv[2], &s_pattern)) {
        return 1;
    }
    cart_level_off();
    s_pattern.count = argc >= 4 ? (uint32_t)strtoul(argv[3], NULL, 10) : 100;
    uint32_t period = argc >= 5 ? (uint32_t)strtoul(argv[4], NULL, 10) : default_period_us();
    esp_err_t err = printcart_player_start(pattern_next, &s_pattern, timing, period);
    if (err != ESP_OK) {
        printf("cart: %s\n", esp_err_to_name(err));
        return 1;
    }
    if (timing == PRINTCART_TIMING_FREE_RUN) {
        printf("running %lu columns, one every %lu us\n", (unsigned long)s_pattern.count, (unsigned long)period);
    } else if (timing == PRINTCART_TIMING_TRIGGERED) {
        printf("pass of %lu columns, one every %lu us, waiting for `cart trigger`\n", (unsigned long)s_pattern.count,
               (unsigned long)period);
    } else {
        printf("%lu columns, one per `cart tick`\n", (unsigned long)s_pattern.count);
    }
    return 0;
}

static int cmd_cart(int argc, char **argv)
{
    const char *sub = argc >= 2 ? argv[1] : "";

    if (argc == 1 || strcmp(sub, "status") == 0) {
        print_status();
        return 0;
    }
    if (strcmp(sub, "type") == 0 && argc == 3) {
        static const struct {
            const char *name;
            printcart_template_id_t tpl;
        } types[] = {
            {"color", PRINTCART_TPL_COLOR_B_LATE}, {"black", PRINTCART_TPL_BLACK_B},
            {"color_b_late", PRINTCART_TPL_COLOR_B_LATE}, {"black_a", PRINTCART_TPL_BLACK_A},
            {"black_b", PRINTCART_TPL_BLACK_B},
        };
        for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
            if (strcmp(argv[2], types[i].name) == 0) {
                return set_field(PRINTCART_CFG_TEMPLATE, types[i].tpl);
            }
        }
        printf("cart type: color (color_b_late), black (black_b), color_b_late, black_a or black_b; color_a, color_b "
               "and deskjet were removed\n");
        return 1;
    }
    if (strcmp(sub, "pulse") == 0 && argc == 3) {
        return set_field(PRINTCART_CFG_FIRE_WORDS, (uint32_t)atoi(argv[2]));
    }
    if (strcmp(sub, "gap") == 0 && argc == 3) {
        return set_field(PRINTCART_CFG_FIRE_GAP, (uint32_t)strtoul(argv[2], NULL, 10));
    }
    if (strcmp(sub, "mode") == 0 && argc == 3) {
        for (int i = 0; i < 4; i++) {
            if (strcmp(argv[2], s_output_names[i]) == 0) {
                return set_field(PRINTCART_CFG_OUTPUT, (uint32_t)i);
            }
        }
        printf("cart mode: sim, nofire, slow or live\n");
        return 1;
    }
    if (strcmp(sub, "clock") == 0 && argc == 3) {
        return set_field(PRINTCART_CFG_SLOW_HZ, (uint32_t)strtoul(argv[2], NULL, 10));
    }
    if (strcmp(sub, "busclock") == 0 || strcmp(sub, "stockclock") == 0) {
        printf("cart %s: removed; the bus runs at the stock firmware's clock (2.857 MHz), set once at boot\n", sub);
        return 1;
    }
    if (strcmp(sub, "arm") == 0) {
        if (argc == 2) {
            printf("To allow live output to fire the nozzles, type within 15 s:  cart arm %lu\n",
                   (unsigned long)printcart_player_arm_request());
            return 0;
        }
        esp_err_t err = printcart_player_arm_confirm((uint32_t)strtoul(argv[2], NULL, 10));
        printf("%s\n", err == ESP_OK ? "ARMED for 5 minutes" : "wrong or expired token, not armed");
        return err == ESP_OK ? 0 : 1;
    }
    if (strcmp(sub, "disarm") == 0) {
        printcart_player_disarm();
        printf("not armed\n");
        return 0;
    }
    if (strcmp(sub, "run") == 0) {
        return cmd_start(argc, argv, PRINTCART_TIMING_FREE_RUN);
    }
    if (strcmp(sub, "pass") == 0) {
        return cmd_start(argc, argv, PRINTCART_TIMING_TRIGGERED);
    }
    if (strcmp(sub, "step") == 0) {
        return cmd_start(argc, argv, PRINTCART_TIMING_EXT_CLOCK);
    }
    if (strcmp(sub, "trigger") == 0) {
        printcart_player_trigger();
        return 0;
    }
    if (strcmp(sub, "tick") == 0) {
        int n = argc >= 3 ? atoi(argv[2]) : 1;
        for (int i = 0; i < n; i++) {
            printcart_player_clock_tick();
            esp_rom_delay_us(2000);
        }
        return 0;
    }
    if (strcmp(sub, "stop") == 0) {
        printcart_player_stop();
        cart_level_off();
        print_status();
        return 0;
    }
    if (strcmp(sub, "wait") == 0) {
        printf("%s\n", printcart_player_wait(argc >= 3 ? (uint32_t)atoi(argv[2]) : 10000) ? "idle" : "still running");
        print_status();
        return 0;
    }
    if (strcmp(sub, "dump") == 0) {
        return cmd_dump(argc, argv);
    }
    if (strcmp(sub, "level") == 0) {
        return cmd_level(argc, argv);
    }
    if (strcmp(sub, "selftest") == 0) {
        cart_level_off();
        return printcart_selftest_run(argc >= 3 && strcmp(argv[2], "fire") == 0) == ESP_OK ? 0 : 1;
    }
    printf("usage: cart [status]\n"
           "       cart type <color|black|color_b_late|black_a|black_b>\n"
           "       cart pulse <%d..%d words>        F3/F5 pulse length (2.1 us = 6 at the stock clock)\n"
           "       cart gap <0..%d words>           idle words from F3's end to F5 (0: stock)\n"
           "       cart mode <sim|nofire|slow|live>\n"
           "       cart clock <hz>                  bus clock in slow mode (others: the stock clock, 2.857 MHz)\n"
           "       cart arm [token] | cart disarm\n"
           "       cart run|pass|step <pattern> [columns] [period_us]\n"
           "       cart trigger | cart tick [n] | cart stop | cart wait [ms]\n"
           "       cart dump [pattern]\n"
           "       cart level <line> <high|low|slow> | cart level off\n"
           "       cart selftest [fire]\n"
           "patterns: all, none, walk, checker, nozzle:<n>\n",
           PRINTCART_MIN_FIRE_WORDS, PRINTCART_MAX_FIRE_WORDS, PRINTCART_FIRE_GAP_MAX_WORDS);
    return 1;
}

static int cmd_cart_unavailable(int argc, char **argv)
{
    printf("cart: the cartridge driver failed to start (see the boot log); all cartridge lines are held LOW\n");
    return 1;
}

void cart_cmds_register(void)
{
    const esp_console_cmd_t cmd = {
        .command = "cart",
        .help = "Cartridge driver: status, type, pulse, gap, mode, arm, run, pass, step, stop, dump, level, selftest. "
                "`cart help` lists the arguments",
        .hint = "[subcommand]",
        .func = printcart_player_ready() ? cmd_cart : cmd_cart_unavailable,
    };
    ESP_ERROR_CHECK(esp_console_cmd_register(&cmd));
}
