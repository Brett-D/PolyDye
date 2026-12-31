#include "printcart_selftest.h"

#include <stdio.h>
#include <string.h>
#include "board_pins.h"
#include "driver/gpio.h"
#include "driver/pulse_cnt.h"
#include "driver/rmt_rx.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "printcart_bus.h"
#include "printcart_check.h"
#include "printcart_genwaveform.h"
#include "printcart_player.h"
#include "printcart_templates.h"

static const char *TAG = "cart_test";

static const int s_pins[BOARD_CART_BUS_BITS] = BOARD_CART_PINS_INIT;
static const char *const s_names[BOARD_CART_BUS_BITS] = {"D1", "D2", "D3", "CSYNC", "S2", "S4",
                                                         "S1", "S5", "DCLK", "S3", "F3", "F5"};
#define FIRE_BITS ((1 << 10) | (1 << 11))
#define MAP_HZ    10000

static bool wait_bus_idle(int timeout_ms)
{
    for (int i = 0; i < timeout_ms && printcart_bus_busy(); i++) {
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    return !printcart_bus_busy();
}

static uint16_t read_pads(void)
{
    uint16_t v = 0;
    for (int i = 0; i < BOARD_CART_BUS_BITS; i++) {
        v |= (uint16_t)(gpio_get_level(s_pins[i]) << i);
    }
    return v;
}

// Each non-fire bit alone for 300 words at 10 kHz; pads are read 15 ms in (mid-transfer) and after the end.
static int test_bus_map(void)
{
    int failures = 0;
    printf("1. bus map at %d Hz (F3/F5 not driven)\n", MAP_HZ);
    uint16_t *buf = printcart_bus_slot(0);
    for (int bit = 0; bit < BOARD_CART_BUS_BITS; bit++) {
        if ((1 << bit) & FIRE_BITS) {
            continue;
        }
        for (int i = 0; i < 300; i++) {
            buf[i] = (uint16_t)(1 << bit);
        }
        memset(&buf[300], 0, 4 * sizeof(uint16_t));
        printcart_bus_mount(0, 304);
        printcart_bus_start(0);
        vTaskDelay(pdMS_TO_TICKS(15));
        uint16_t during = read_pads();
        bool done = wait_bus_idle(100);
        uint16_t after = read_pads();
        bool ok = done && during == (1 << bit) && after == 0;
        failures += !ok;
        printf("   bit %-2d %-5s IO%-2d  during 0x%03x  after 0x%03x  %s\n", bit, s_names[bit], s_pins[bit], during,
               after, ok ? "ok" : "FAIL");
    }
    return failures;
}

// Rising edges of `bit` in w[0..n), starting from LOW.
static int expected_edges(const uint16_t *w, int n, int bit)
{
    int edges = 0, prev = 0;
    for (int i = 0; i < n; i++) {
        int v = (w[i] >> bit) & 1;
        edges += v && !prev;
        prev = v;
    }
    return edges;
}

// Renders the self-test column into slot 0, runs the same safety check as a print run, and mounts it.
// Returns the word count, or -1 (with the reason printed) if the column must not be sent.
static int prepare_column(bool fire, int fire_words)
{
    // Mixed data so the D lines toggle; every byte has a bit in both nibbles, so F3 and F5 fire in every packet.
    uint8_t noz[PRINTCART_NOZDATA_SZ];
    uint32_t seed = 0x2545F491;
    for (int i = 0; i < PRINTCART_NOZDATA_SZ; i++) {
        seed = seed * 1103515245u + 12345u;
        noz[i] = (uint8_t)((seed >> 16) | 0x11);
    }
    uint16_t *buf = printcart_bus_slot(0);
    int n = printcart_player_render(noz, fire, buf, PRINTCART_BUS_SLOT_WORDS);
    printcart_check_result_t check = n > 0 ? printcart_check_waveform(buf, n, fire_words) : PRINTCART_CHECK_EMPTY;
    if (check != PRINTCART_CHECK_OK) {
        printf("   test column failed the safety check (%s)  FAIL\n", printcart_check_str(check));
        return -1;
    }
    if (printcart_bus_mount(0, n) != ESP_OK) {
        printf("   could not mount the test column  FAIL\n");
        return -1;
    }
    return n;
}

static int test_edge_counts(bool fire, int fire_words)
{
    int failures = 0;
    const uint16_t *buf = printcart_bus_slot(0);
    printf("2. edge counts at %lu Hz, one mixed-data column%s\n", (unsigned long)printcart_bus_get_clock(),
           fire ? " (F3/F5 live)" : " (F3/F5 off)");
    int n = prepare_column(fire, fire_words);
    if (n <= 0) {
        return 1;
    }

    // PCNT has 4 units: count the 12 lines in 3 batches of 4, sending the same column each time.
    for (int first = 0; first < BOARD_CART_BUS_BITS; first += 4) {
        pcnt_unit_handle_t units[4] = {0};
        pcnt_channel_handle_t chans[4] = {0};
        esp_err_t err = ESP_OK;
        for (int k = 0; k < 4 && err == ESP_OK; k++) {
            const pcnt_unit_config_t ucfg = {.low_limit = -1, .high_limit = 32767};
            const pcnt_chan_config_t ccfg = {.edge_gpio_num = s_pins[first + k], .level_gpio_num = -1};
            err = pcnt_new_unit(&ucfg, &units[k]);
            if (err == ESP_OK) {
                err = pcnt_new_channel(units[k], &ccfg, &chans[k]);
            }
            if (err == ESP_OK) {
                gpio_pullup_dis(s_pins[first + k]);  // the PCNT driver enables a pull-up
                pcnt_channel_set_edge_action(chans[k], PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_HOLD);
                pcnt_unit_enable(units[k]);
                pcnt_unit_clear_count(units[k]);
                pcnt_unit_start(units[k]);
            }
        }
        if (err == ESP_OK) {
            printcart_bus_start(0);
            wait_bus_idle(100);
        }
        for (int k = 0; k < 4; k++) {
            int bit = first + k;
            int count = -1;
            if (err == ESP_OK) {
                pcnt_unit_get_count(units[k], &count);
            }
            int want = expected_edges(buf, n, bit);
            bool ok = err == ESP_OK && count == want;
            failures += !ok;
            printf("   %-5s IO%-2d  rising edges %4d, expected %4d  %s\n", s_names[bit], s_pins[bit], count, want,
                   ok ? "ok" : "FAIL");
            if (chans[k]) {
                pcnt_del_channel(chans[k]);
            }
            if (units[k]) {
                pcnt_unit_stop(units[k]);
                pcnt_unit_disable(units[k]);
                pcnt_del_unit(units[k]);
            }
            gpio_pullup_dis(s_pins[bit]);
        }
        if (err != ESP_OK) {
            printf("   PCNT setup failed: %s\n", esp_err_to_name(err));
        }
        if (fire && failures) {
            printf("   stopping: no more live columns after a failure\n");
            break;
        }
    }
    return failures;
}

static bool IRAM_ATTR on_rmt_done(rmt_channel_handle_t chan, const rmt_rx_done_event_data_t *edata, void *ctx)
{
    BaseType_t woken = pdFALSE;
    xQueueSendFromISR((QueueHandle_t)ctx, edata, &woken);
    return woken == pdTRUE;
}

// Measures every high pulse on one fire line during the column left in slot 0 by test_edge_counts(), the column of the
// configuration `cfg`.
static int test_fire_widths(int bit, const printcart_player_config_t *cfg)
{
    const uint32_t resolution = 40 * 1000 * 1000;
    const uint32_t hz = printcart_bus_get_clock();
    const uint32_t want_ns = (uint32_t)((uint64_t)cfg->fire_words * 1000000000ULL / hz);
    // A line's pulses come a packet apart: 12.25 us with the stock template at the stock clock, more with a longer
    // pulse or a fire gap.
    uint16_t tpl[PRINTCART_TEMPLATE_MAX_LEN];
    const int len = printcart_template_build_gap(tpl, PRINTCART_TEMPLATE_MAX_LEN, cfg->tpl, cfg->fire_words,
                                                 cfg->fire_gap);
    const uint32_t packet_ns =
        len > 0 ? (uint32_t)((uint64_t)PRINTCART_WAVEFORM_WORDS(len) / 14 * 1000000000ULL / hz) : 0;
    static rmt_symbol_word_t symbols[64];
    QueueHandle_t q = xQueueCreate(1, sizeof(rmt_rx_done_event_data_t));
    rmt_channel_handle_t rx = NULL;
    const rmt_rx_channel_config_t rcfg = {
        .gpio_num = s_pins[bit],
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = resolution,
        .mem_block_symbols = 64,
    };
    esp_err_t err = q ? rmt_new_rx_channel(&rcfg, &rx) : ESP_ERR_NO_MEM;
    if (err == ESP_OK && len <= 0) {
        err = ESP_ERR_INVALID_ARG;  // can't happen: the player built the same template
    }
    if (err == ESP_OK) {
        gpio_pullup_dis(s_pins[bit]);
        const rmt_rx_event_callbacks_t cbs = {.on_recv_done = on_rmt_done};
        rmt_rx_register_event_callbacks(rx, &cbs, q);
        rmt_enable(rx);
        // A pause 8 us longer than a packet ends the capture: 20 us with the stock template, as before the fire gap.
        const rmt_receive_config_t rxc = {.signal_range_min_ns = 100, .signal_range_max_ns = packet_ns + 8000};
        err = rmt_receive(rx, symbols, sizeof(symbols), &rxc);
    }
    int pulses = 0, bad = 0;
    uint32_t min_ns = UINT32_MAX, max_ns = 0;
    if (err == ESP_OK) {
        printcart_bus_start(0);
        wait_bus_idle(100);
        rmt_rx_done_event_data_t ev;
        if (xQueueReceive(q, &ev, pdMS_TO_TICKS(100)) == pdTRUE) {
            for (size_t i = 0; i < ev.num_symbols; i++) {
                const uint32_t lv[2] = {ev.received_symbols[i].level0, ev.received_symbols[i].level1};
                const uint32_t du[2] = {ev.received_symbols[i].duration0, ev.received_symbols[i].duration1};
                for (int h = 0; h < 2; h++) {
                    if (lv[h] && du[h]) {
                        uint32_t ns = (uint32_t)((uint64_t)du[h] * 1000000000ULL / resolution);
                        pulses++;
                        min_ns = ns < min_ns ? ns : min_ns;
                        max_ns = ns > max_ns ? ns : max_ns;
                        bad += (ns + 60 < want_ns || ns > want_ns + 60);
                    }
                }
            }
        } else {
            err = ESP_ERR_TIMEOUT;
        }
    }
    if (rx) {
        rmt_disable(rx);
        rmt_del_channel(rx);
    }
    if (q) {
        vQueueDelete(q);
    }
    gpio_pullup_dis(s_pins[bit]);
    bool ok = err == ESP_OK && pulses == 14 && bad == 0;
    if (err != ESP_OK) {
        printf("   %s: RMT capture failed: %s  FAIL\n", s_names[bit], esp_err_to_name(err));
    } else {
        printf("   %s IO%-2d  %d pulses, width %lu..%lu ns, expected %lu ns (+/-60)  %s\n", s_names[bit], s_pins[bit],
               pulses, (unsigned long)(pulses ? min_ns : 0), (unsigned long)max_ns, (unsigned long)want_ns,
               ok ? "ok" : "FAIL");
    }
    return !ok;
}

static esp_err_t selftest_reserved(bool fire);

esp_err_t printcart_selftest_run(bool fire)
{
    // The bus and the configuration are ours until the end: no run (a Klipper pass) can start or change the clock.
    ESP_RETURN_ON_FALSE(printcart_player_reserve() == ESP_OK, ESP_ERR_INVALID_STATE, TAG, "stop the run first");
    esp_err_t err = selftest_reserved(fire);
    printcart_player_release();
    return err;
}

static esp_err_t selftest_reserved(bool fire)
{
    ESP_RETURN_ON_FALSE(!fire || printcart_player_is_armed(), ESP_ERR_INVALID_STATE, TAG,
                        "`cart selftest fire` needs `cart arm` first");
    printcart_player_config_t cfg;
    printcart_player_get_config(&cfg);
    if (fire) {
        // The live steps run at the stock clock, like a live run, with the same limit.
        printcart_player_config_t at = cfg;
        at.clock = PRINTCART_CLOCK_STOCK;
        at.output = PRINTCART_OUT_LIVE;
        ESP_RETURN_ON_FALSE(printcart_player_pulse_ns(&at) <= PRINTCART_MAX_FIRE_NS, ESP_ERR_INVALID_SIZE, TAG,
                            "%d-word pulses are %lu ns at %d Hz, longer than %d ns: lower `cart pulse` first",
                            cfg.fire_words, (unsigned long)printcart_player_pulse_ns(&at), PRINTCART_BUS_HZ_STOCK,
                            PRINTCART_MAX_FIRE_NS);
    }

    int failures = 0;
    ESP_RETURN_ON_ERROR(printcart_bus_set_clock(MAP_HZ, NULL), TAG, "clock");
    esp_err_t err = printcart_bus_attach();
    if (err == ESP_OK) {
        int map_failures = test_bus_map();
        failures += map_failures;
        printcart_bus_detach();
        printcart_bus_set_clock_stock();
        if (map_failures && fire) {
            // The bus is known to be wrong: don't put live fire pulses on it.
            printf("   bus map failed: live steps skipped, disarmed\n");
            printcart_player_disarm();
            fire = false;
        }
        err = printcart_bus_attach();
    }
    if (err == ESP_OK) {
        int edge_failures = test_edge_counts(fire, cfg.fire_words);
        failures += edge_failures;
        if (fire && edge_failures == 0) {
            printf("3. fire pulse widths with RMT (%s, %d-word pulses)\n", printcart_templates[cfg.tpl].name,
                   cfg.fire_words);
            int f3 = test_fire_widths(10, &cfg);
            failures += f3;
            if (f3 == 0) {
                failures += test_fire_widths(11, &cfg);
            } else {
                printf("   F5 skipped after the F3 failure\n");
            }
        } else if (fire) {
            printf("3. skipped: step 2 failed\n");
        }
    }
    printcart_bus_detach();
    printcart_bus_set_clock_stock();
    if (err != ESP_OK) {
        printf("bus attach failed: %s\n", esp_err_to_name(err));
        failures++;
    } else {
        uint16_t idle = read_pads();
        if (idle) {
            failures++;
            printf("lines not LOW after the test: 0x%03x  FAIL\n", idle);
        }
    }
    if (fire && failures && printcart_player_is_armed()) {
        printcart_player_disarm();
        printf("disarmed because the self-test failed\n");
    }
    printf("self-test %s (%d failure%s)\n", failures ? "FAILED" : "passed", failures, failures == 1 ? "" : "s");
    return failures ? ESP_FAIL : ESP_OK;
}
