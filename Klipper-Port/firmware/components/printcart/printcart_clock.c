// Cartridge bus clocks and the timing limits that follow from them (see printcart_clock.h).
#include "printcart_clock.h"

#include <stddef.h>
#include "printcart_genwaveform.h"

uint32_t printcart_clock_hz(printcart_clock_t clock)
{
    return clock == PRINTCART_CLOCK_STOCK ? PRINTCART_BUS_HZ_STOCK : 0;
}

const char *printcart_clock_name(printcart_clock_t clock)
{
    static const char *const names[PRINTCART_CLOCK_COUNT] = {"ours", "stock", "half"};
    return (unsigned)clock < PRINTCART_CLOCK_COUNT ? names[clock] : "?";
}

uint32_t printcart_pulse_ns(int words, uint32_t hz)
{
    if (words <= 0) {
        return 0;
    }
    if (hz == 0) {
        return UINT32_MAX;
    }
    return (uint32_t)(((uint64_t)words * 1000000000ULL + hz - 1) / hz);
}

bool printcart_pulse_within_limit(int words, uint32_t hz)
{
    return printcart_pulse_ns(words, hz) <= PRINTCART_MAX_FIRE_NS;
}

uint32_t printcart_column_us(int tpl_len, uint32_t hz)
{
    if (hz == 0) {
        return UINT32_MAX;
    }
    const uint64_t words = (uint64_t)PRINTCART_WAVEFORM_WORDS(tpl_len);
    return (uint32_t)((words * 1000000 + hz - 1) / hz);
}

uint32_t printcart_min_period_us(int tpl_len, uint32_t hz)
{
    const uint32_t col = printcart_column_us(tpl_len, hz);
    return col == UINT32_MAX ? UINT32_MAX : col + PRINTCART_PERIOD_MARGIN_US;
}

bool printcart_warm_duty_ok(uint32_t pulse_ns, uint32_t period_us)
{
    return (uint64_t)pulse_ns * 1000 <= (uint64_t)PRINTCART_WARM_MAX_DUTY_PPM * period_us;
}

// Integer dividers N (2..256) and pixel dividers MO (1..64) with src / (N * MO) closest to want; the first on a tie.
static uint32_t pick_divider(uint32_t src_hz, uint32_t want_hz, int *n_out, int *mo_out)
{
    uint32_t best_hz = 0;
    uint32_t best_err = UINT32_MAX;
    for (int mo = 1; mo <= PRINTCART_LCD_PIXEL_DIV_MAX; mo++) {
        uint64_t div = ((uint64_t)src_hz + (uint64_t)want_hz * mo / 2) / ((uint64_t)want_hz * mo);
        if (div < 2) {
            div = 2;
        } else if (div > PRINTCART_LCD_DIV_MAX) {
            div = PRINTCART_LCD_DIV_MAX;
        }
        uint32_t hz = src_hz / (uint32_t)(div * mo);
        uint32_t err = hz > want_hz ? hz - want_hz : want_hz - hz;
        if (err < best_err) {
            best_err = err;
            best_hz = hz;
            *n_out = (int)div;
            *mo_out = mo;
        }
    }
    return best_hz;
}

printcart_lcd_clock_t printcart_lcd_clock_for_hz(uint32_t hz)
{
    static const struct {
        printcart_lcd_src_t src;
        uint32_t hz;
    } sources[] = {{PRINTCART_LCD_SRC_PLL160M, PRINTCART_LCD_PLL160M_HZ}, {PRINTCART_LCD_SRC_XTAL, PRINTCART_LCD_XTAL_HZ}};
    printcart_lcd_clock_t best = {PRINTCART_LCD_SRC_PLL160M, 2, 1, false};
    uint32_t best_err = UINT32_MAX;
    for (size_t i = 0; i < sizeof(sources) / sizeof(sources[0]); i++) {
        int n = 2, mo = 1;
        const uint32_t f = pick_divider(sources[i].hz, hz, &n, &mo);
        const uint32_t err = f > hz ? f - hz : hz - f;
        if (err < best_err) {
            best_err = err;
            best = (printcart_lcd_clock_t){sources[i].src, (uint16_t)n, (uint8_t)mo, false};
        }
    }
    return best;
}

printcart_lcd_clock_t printcart_lcd_clock_stock(void)
{
    return (printcart_lcd_clock_t){PRINTCART_LCD_SRC_XTAL, 1, 7, true};
}

uint32_t printcart_lcd_clock_hz(const printcart_lcd_clock_t *c)
{
    const uint32_t src = c->src == PRINTCART_LCD_SRC_XTAL ? PRINTCART_LCD_XTAL_HZ : PRINTCART_LCD_PLL160M_HZ;
    const uint32_t div = c->div_num < 2 ? 2 : c->div_num;  // the hardware runs a divider of 1 as 2 (measured)
    return src / (div * (c->pixel_div ? c->pixel_div : 1));
}

bool printcart_bus_hz_ok(uint32_t measured_hz, uint32_t nominal_hz)
{
    return (uint64_t)measured_hz * 100 <= (uint64_t)nominal_hz * (100 + PRINTCART_BUS_HZ_FAST_PCT) &&
           (uint64_t)measured_hz * 100 >= (uint64_t)nominal_hz * (100 - PRINTCART_BUS_HZ_SLOW_PCT);
}
