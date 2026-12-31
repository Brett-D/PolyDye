#include "printcart_check.h"

#include "printcart_genwaveform.h"

typedef struct {
    int run;
    int pulses;
} fire_state_t;

// Updates one fire line's run and pulse counters for the next word, and reports a limit it exceeds.
static printcart_check_result_t track(fire_state_t *s, int high, int max_fire_words)
{
    if (high) {
        if (s->run == 0 && ++s->pulses > PRINTCART_MAX_PULSES_PER_COLUMN) {
            return PRINTCART_CHECK_TOO_MANY_PULSES;
        }
        if (++s->run > max_fire_words) {
            return PRINTCART_CHECK_FIRE_TOO_LONG;
        }
    } else {
        s->run = 0;
    }
    return PRINTCART_CHECK_OK;
}

printcart_check_result_t printcart_check_waveform(const uint16_t *w, int n, int max_fire_words)
{
    if (n <= 0) {
        return PRINTCART_CHECK_EMPTY;
    }
    fire_state_t f3 = {0}, f5 = {0};
    for (int i = 0; i < n; i++) {
        uint16_t v = w[i];
        if (v & 0xF000) {
            return PRINTCART_CHECK_UNUSED_BITS;
        }
        int h3 = (v & PRINTCART_OUT_F3) != 0;
        int h5 = (v & PRINTCART_OUT_F5) != 0;
        if (h3 && h5) {
            return PRINTCART_CHECK_FIRE_OVERLAP;
        }
        printcart_check_result_t r = track(&f3, h3, max_fire_words);
        if (r == PRINTCART_CHECK_OK) {
            r = track(&f5, h5, max_fire_words);
        }
        if (r != PRINTCART_CHECK_OK) {
            return r;
        }
    }
    if (w[n - 1] != 0) {
        return PRINTCART_CHECK_NOT_IDLE_AT_END;
    }
    return PRINTCART_CHECK_OK;
}

const char *printcart_check_str(printcart_check_result_t r)
{
    switch (r) {
    case PRINTCART_CHECK_OK: return "ok";
    case PRINTCART_CHECK_UNUSED_BITS: return "unused bus bits set";
    case PRINTCART_CHECK_FIRE_OVERLAP: return "F3 and F5 high together";
    case PRINTCART_CHECK_FIRE_TOO_LONG: return "fire pulse too long";
    case PRINTCART_CHECK_TOO_MANY_PULSES: return "too many fire pulses";
    case PRINTCART_CHECK_NOT_IDLE_AT_END: return "bus not idle at end";
    case PRINTCART_CHECK_EMPTY: return "empty waveform";
    default: return "unknown";
    }
}
