// Safety check run on every column waveform before the bus may send it.
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PRINTCART_CHECK_OK = 0,
    PRINTCART_CHECK_UNUSED_BITS,      // a bit above F5 (bits 12-15) is set
    PRINTCART_CHECK_FIRE_OVERLAP,     // F3 and F5 high in the same word
    PRINTCART_CHECK_FIRE_TOO_LONG,    // an F3 or F5 pulse is longer than allowed
    PRINTCART_CHECK_TOO_MANY_PULSES,  // more than one F3 or F5 pulse per packet (14 per column)
    PRINTCART_CHECK_NOT_IDLE_AT_END,  // the last word is not all-zero, so the bus would not idle LOW
    PRINTCART_CHECK_EMPTY,            // no words
} printcart_check_result_t;

#define PRINTCART_MAX_PULSES_PER_COLUMN 14

// Checks a column waveform of n words. max_fire_words is the configured F3/F5 pulse length.
printcart_check_result_t printcart_check_waveform(const uint16_t *w, int n, int max_fire_words);

const char *printcart_check_str(printcart_check_result_t r);

#ifdef __cplusplus
}
#endif
