// Cartridge waveform templates (data from Sprite_tm's printercart_simple, Beer-ware, see printcart_templates.c), and
// SPDX-License-Identifier: Beerware AND LicenseRef-NCL-1.0. Sprite_tm's code is under the Beer-ware licence (notice in printcart_templates.c); PolyDye's changes and additions are under NCL-1.0 (see NOTICE.md).
// PolyDye's own templates and adjustable fire-pulse template builder (printcart_template.c).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The numbering is the Klipper link's (polydye_set_template). Only color_b_late (the stock PolyDye firmware's), black_a
// and black_b can be selected; color_a and deskjet were removed, and color_b is only the base of color_b_late.
typedef enum {
    PRINTCART_TPL_COLOR_A,       // removed
    PRINTCART_TPL_COLOR_B,       // the base of color_b_late, not selectable
    PRINTCART_TPL_BLACK_A,
    PRINTCART_TPL_BLACK_B,
    PRINTCART_TPL_COLOR_B_LATE,  // color_b with the stock PolyDye firmware's timing (printcart_template_delay())
    PRINTCART_TPL_DESKJET,       // removed
    PRINTCART_TEMPLATE_COUNT,
} printcart_template_id_t;

typedef struct {
    const char *name;
    const uint16_t *words;
    int len;
} printcart_template_t;

// Sprite_tm's templates. color_b_late has a name but no words here (build it with printcart_template_build_id()), and
// the removed ones neither.
extern const printcart_template_t printcart_templates[PRINTCART_TEMPLATE_COUNT];
// True for the templates a run may use: color_b_late, black_a, black_b.
bool printcart_template_selectable(printcart_template_id_t id);

// F3/F5 pulse length of every base template, in bus words (6 words = 2.1 us at the stock clock).
#define PRINTCART_BASE_FIRE_WORDS 6
// Shortest pulse the builder will produce (1.05 us at the stock clock; warm-up templates go shorter).
#define PRINTCART_MIN_FIRE_WORDS  3
// Longest pulse the builder will produce (7 us at the stock clock; a live run is held to PRINTCART_MAX_FIRE_NS).
#define PRINTCART_MAX_FIRE_WORDS  20
// Room for the console's longest pulse (PRINTCART_MAX_FIRE_WORDS: 55 words) with the longest fire gap
// (PRINTCART_FIRE_GAP_MAX_WORDS); the DMA slots follow it.
#define PRINTCART_TEMPLATE_MAX_LEN 104
// Longest warm-up pulse printcart_template_build_warm() makes, in words (see PRINTCART_WARM_MAX_NS in printcart_clock.h,
// the limit that counts). 2 before the warm-up took the normal pulse range.
#define PRINTCART_WARM_MAX_WORDS 12

// Builds a template whose F3 and F5 pulses are `fire_words` long instead of PRINTCART_BASE_FIRE_WORDS.
// A longer pulse repeats the last word of each fire run, which only holds the fire line and the current data-toggle
// state; a shorter one clears the fire bit from the last words of each run and keeps the template's length. Either
// way the data bits, CSYNC, the selects and the DCLK edges keep their timing; only the end of each pulse moves.
// Returns the new template length, or -1 if fire_words is out of range (PRINTCART_MIN_FIRE_WORDS..
// PRINTCART_MAX_FIRE_WORDS) or the base template doesn't have exactly one contiguous PRINTCART_BASE_FIRE_WORDS-word
// F3 run and one F5 run, each ending in such a word.
int printcart_template_build(uint16_t *out, int out_max, const printcart_template_t *base, int fire_words);

// The timing of the stock PolyDye firmware, derived by rule from a Sprite_tm template: the data-toggle bits, the
// normal-packet CSYNC select and F3 move one word later, and the last-packet CSYNC select two words later; DCLK,
// S1-S5 and F5 stay. So the data and CSYNC edges come a word after the DCLK edges instead of with them.
// Returns the new length (the base length, plus up to 2 words if shifted bits would fall off the end), or -1.
int printcart_template_delay(uint16_t *out, int out_max, const printcart_template_t *base);

// printcart_template_build() for any template id, deriving the base first where needed. Returns the length or -1.
int printcart_template_build_id(uint16_t *out, int out_max, printcart_template_id_t id, int fire_words);

// A warm-up template: template `id` with F3/F5 pulses of `warm_words` (1..PRINTCART_WARM_MAX_WORDS). From
// PRINTCART_MIN_FIRE_WORDS on that is printcart_template_build_id(); 1 or 2 words, shorter than it allows, cut each
// pulse to its first words, and everything else keeps its timing and the template's length. Returns the length or -1.
int printcart_template_build_warm(uint16_t *out, int out_max, printcart_template_id_t id, int warm_words);

// The fire gap: idle words between the end of the F3 pulse and S5/F5, so F5 fires that much later after F3. The two
// lines share the boost rail, and the stock timing leaves only 2 words (0.7 us at the stock clock) from F3's end to
// F5's start against 7.35 us from F5 to the next packet's F3: a full F3 left F5 short (ladder 904, 2026-11-25). Opt-in,
// 0 by default (stock). At most PRINTCART_FIRE_GAP_MAX_WORDS (16.8 us at the stock clock), so a column with the longest
// pulse still fits the stock column period (504 us) with its margin.
#define PRINTCART_FIRE_GAP_MAX_WORDS 48

// Holds a word between the F3 and F5 pulses of the template `tpl` (`len` words, room for `out_max`) for `gap_words`
// more words: the first after F3 that DCLK doesn't change into, so every clock edge keeps the data that follows it
// (color_b_late's comes a word late). Every line keeps its level, so none gets an extra edge and the data-toggle bits
// don't change (no data bit moves); only what follows (S5 and F5, the last packet's CSYNC) comes that much later, and
// F5 fires the same nozzles. With color_b_late's stock pulse the word has every line LOW. Returns the new length, or
// -1 if gap_words is out of range (0..PRINTCART_FIRE_GAP_MAX_WORDS), there's no room, or the template hasn't one F3 run
// and one F5 run after it with such a word between.
int printcart_template_add_gap(uint16_t *tpl, int len, int out_max, int gap_words);

// printcart_template_build_id() plus a fire gap of `gap_words` (printcart_template_add_gap()); -1 on failure.
int printcart_template_build_gap(uint16_t *out, int out_max, printcart_template_id_t id, int fire_words,
                                 int gap_words);

#ifdef __cplusplus
}
#endif
