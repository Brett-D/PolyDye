// Builds cartridge templates with an adjustable F3/F5 fire-pulse length, and derives color_b_late.
#include "printcart_templates.h"

#include <string.h>
#include "printcart_genwaveform.h"

typedef struct {
    int first;
    int last;
} run_t;

// Finds the single contiguous run of `bit`. Returns -1 if there is none or more than one.
static int find_run(const uint16_t *w, int len, uint16_t bit, run_t *run)
{
    run->first = -1;
    run->last = -1;
    for (int i = 0; i < len; i++) {
        if (w[i] & bit) {
            if (run->first < 0) {
                run->first = i;
            } else if (run->last != i - 1) {
                return -1;
            }
            run->last = i;
        }
    }
    return run->first < 0 ? -1 : 0;
}

static int run_is_stretchable(const uint16_t *w, const run_t *run, uint16_t fire_bit)
{
    const uint16_t holdable = fire_bit | PRINTCART_TP_BIT_TOGGLE1 | PRINTCART_TP_BIT_TOGGLE2;
    return run->last - run->first + 1 == PRINTCART_BASE_FIRE_WORDS && (w[run->last] & ~holdable) == 0;
}

int printcart_template_delay(uint16_t *out, int out_max, const printcart_template_t *base)
{
    const uint16_t late1 = PRINTCART_TP_BIT_TOGGLE1 | PRINTCART_TP_BIT_TOGGLE2 | PRINTCART_TP_CSYNC_NORM |
                           PRINTCART_OUT_F3;
    const uint16_t late2 = PRINTCART_TP_CSYNC_LAST;
    const int len = base->len;
    if (!base->words || len < 1 || len + 2 > out_max) {
        return -1;
    }
    int n = len + 2;
    for (int i = 0; i < n; i++) {
        uint16_t w = i < len ? (uint16_t)(base->words[i] & ~(late1 | late2)) : 0;
        if (i >= 1 && i - 1 < len) {
            w |= base->words[i - 1] & late1;
        }
        if (i >= 2 && i - 2 < len) {
            w |= base->words[i - 2] & late2;
        }
        out[i] = w;
    }
    // Keep the base length unless shifted bits ran past its end.
    while (n > len && out[n - 1] == 0) {
        n--;
    }
    return n;
}

int printcart_template_build_id(uint16_t *out, int out_max, printcart_template_id_t id, int fire_words)
{
    if (id < 0 || id >= PRINTCART_TEMPLATE_COUNT) {
        return -1;
    }
    printcart_template_t base = printcart_templates[id];
    uint16_t late[PRINTCART_TEMPLATE_MAX_LEN];
    if (id == PRINTCART_TPL_COLOR_B_LATE) {
        base.len = printcart_template_delay(late, PRINTCART_TEMPLATE_MAX_LEN,
                                            &printcart_templates[PRINTCART_TPL_COLOR_B]);
        if (base.len < 0) {
            return -1;
        }
        base.words = late;
    }
    return printcart_template_build(out, out_max, &base, fire_words);
}

int printcart_template_build_warm(uint16_t *out, int out_max, printcart_template_id_t id, int warm_words)
{
    if (warm_words < 1 || warm_words > PRINTCART_WARM_MAX_WORDS) {
        return -1;
    }
    if (warm_words >= PRINTCART_MIN_FIRE_WORDS) {
        return printcart_template_build_id(out, out_max, id, warm_words);
    }
    const int len = printcart_template_build_id(out, out_max, id, PRINTCART_BASE_FIRE_WORDS);
    if (len < 0) {
        return -1;
    }
    static const uint16_t fire[2] = {PRINTCART_OUT_F3, PRINTCART_OUT_F5};
    for (int f = 0; f < 2; f++) {
        run_t run;
        if (find_run(out, len, fire[f], &run) != 0) {
            return -1;
        }
        for (int i = run.first + warm_words; i <= run.last; i++) {
            out[i] &= (uint16_t)~fire[f];
        }
    }
    return len;
}

int printcart_template_add_gap(uint16_t *tpl, int len, int out_max, int gap_words)
{
    if (gap_words < 0 || gap_words > PRINTCART_FIRE_GAP_MAX_WORDS || len < 1 || len + gap_words > out_max) {
        return -1;
    }
    run_t f3, f5;
    if (find_run(tpl, len, PRINTCART_OUT_F3, &f3) != 0 || find_run(tpl, len, PRINTCART_OUT_F5, &f5) != 0) {
        return -1;
    }
    // Between the runs, so the held word has neither fire line.
    int hold = -1;
    for (int p = f3.last + 1; p < f5.first && hold < 0; p++) {
        if (((tpl[p - 1] ^ tpl[p]) & PRINTCART_OUT_DCLK) == 0) {
            hold = p;
        }
    }
    if (hold < 0) {
        return -1;
    }
    memmove(&tpl[hold + 1 + gap_words], &tpl[hold + 1], (size_t)(len - hold - 1) * sizeof(tpl[0]));
    for (int i = 1; i <= gap_words; i++) {
        tpl[hold + i] = tpl[hold];
    }
    return len + gap_words;
}

int printcart_template_build_gap(uint16_t *out, int out_max, printcart_template_id_t id, int fire_words,
                                 int gap_words)
{
    const int len = printcart_template_build_id(out, out_max, id, fire_words);
    return len < 0 ? -1 : printcart_template_add_gap(out, len, out_max, gap_words);
}

int printcart_template_build(uint16_t *out, int out_max, const printcart_template_t *base, int fire_words)
{
    if (fire_words < PRINTCART_MIN_FIRE_WORDS || fire_words > PRINTCART_MAX_FIRE_WORDS) {
        return -1;
    }
    run_t f3, f5;
    if (!base->words || find_run(base->words, base->len, PRINTCART_OUT_F3, &f3) != 0 ||
        find_run(base->words, base->len, PRINTCART_OUT_F5, &f5) != 0 ||
        !run_is_stretchable(base->words, &f3, PRINTCART_OUT_F3) ||
        !run_is_stretchable(base->words, &f5, PRINTCART_OUT_F5)) {
        return -1;
    }
    if (fire_words < PRINTCART_BASE_FIRE_WORDS) {
        if (base->len > out_max) {
            return -1;
        }
        memcpy(out, base->words, (size_t)base->len * sizeof(out[0]));
        for (int k = fire_words; k < PRINTCART_BASE_FIRE_WORDS; k++) {
            out[f3.first + k] &= (uint16_t)~PRINTCART_OUT_F3;
            out[f5.first + k] &= (uint16_t)~PRINTCART_OUT_F5;
        }
        return base->len;
    }
    const int extra = fire_words - PRINTCART_BASE_FIRE_WORDS;
    if (base->len + 2 * extra > out_max) {
        return -1;
    }
    int o = 0;
    for (int i = 0; i < base->len; i++) {
        out[o++] = base->words[i];
        if (i == f3.last || i == f5.last) {
            for (int k = 0; k < extra; k++) {
                out[o++] = base->words[i];
            }
        }
    }
    return o;
}
