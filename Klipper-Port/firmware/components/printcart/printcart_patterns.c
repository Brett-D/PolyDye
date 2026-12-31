// Test patterns defined on the raw nozzle data (see printcart_patterns.h).
#include "printcart_patterns.h"

#include <string.h>
#include "printcart_genwaveform.h"

// MurmurHash3's 32-bit finalizer: spreads every input bit over the output.
static uint32_t fmix32(uint32_t h)
{
    h ^= h >> 16;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13;
    h *= 0xC2B2AE35u;
    h ^= h >> 16;
    return h;
}

#define SEED_DENSITY   0x5DEECE66u
#define SEED_PER_PULSE 0xA5F1523Bu
#define GOLDEN         0x9E3779B9u

void printcart_pattern_stock(uint8_t *noz, uint32_t k)
{
    static const printcart_random_plan_t stock = {.cfg = PRINTCART_RANDOM_STOCK};  // per_pulse 0 needs no slots
    printcart_pattern_random(noz, k, &stock);
}

bool printcart_random_valid(const printcart_random_t *r)
{
    return r->density <= PRINTCART_RANDOM_FULL && r->repeat >= 1 && r->repeat <= PRINTCART_RANDOM_REPEAT_MAX &&
           r->colors >= 1 && r->colors <= PRINTCART_RANDOM_COLORS && r->first <= r->last &&
           r->last < PRINTCART_COLOR_POSITIONS && r->per_pulse <= PRINTCART_RANDOM_PER_PULSE_MAX;
}

void printcart_random_plan(printcart_random_plan_t *plan, const printcart_random_t *r)
{
    memset(plan, 0, sizeof(*plan));
    plan->cfg = *r;
    for (int c = 0; c < 3; c++) {
        if (!((r->colors >> c) & 1)) {
            continue;
        }
        for (int p = r->first; p <= r->last; p++) {
            uint8_t one[PRINTCART_NOZDATA_SZ] = {0};
            printcart_fire_nozzle_color(one, p, c);
            for (int byte = 0; byte < PRINTCART_NOZDATA_SZ; byte++) {
                for (int bit = 0; bit < 8; bit++) {
                    if (one[byte] & (1u << bit)) {
                        const int packet = byte % 14, half = bit / 4;
                        uint8_t *n = &plan->count[packet][half];
                        if (*n < PRINTCART_RANDOM_PER_PULSE_MAX) {
                            plan->slot[packet][half][(*n)++] = (uint8_t)((byte / 14) * 8 + bit);
                        }
                    }
                }
            }
        }
    }
}

void printcart_pattern_random(uint8_t *noz, uint32_t k, const printcart_random_plan_t *plan)
{
    const printcart_random_t *r = &plan->cfg;
    memset(noz, 0, PRINTCART_NOZDATA_SZ);
    const uint32_t m = k / r->repeat;
    if (!r->per_pulse) {
        // The stock pattern's order: every position of every colour draws, so a colour fires the same on its own.
        uint32_t s = fmix32(m ^ SEED_DENSITY);
        for (int c = 0; c < 3; c++) {
            for (int p = r->first; p <= r->last; p++) {
                s += GOLDEN;
                if (((r->colors >> c) & 1) && (fmix32(s) >> 22) < r->density) {
                    printcart_fire_nozzle_color(noz, p, c);
                }
            }
        }
        return;
    }
    uint32_t s = fmix32(m ^ SEED_PER_PULSE);
    for (int packet = 0; packet < 14; packet++) {
        for (int half = 0; half < 2; half++) {
            const int n = plan->count[packet][half];
            const int want = r->per_pulse < n ? r->per_pulse : n;
            uint8_t pick[PRINTCART_RANDOM_PER_PULSE_MAX];
            memcpy(pick, plan->slot[packet][half], (size_t)n);
            for (int i = 0; i < want; i++) {  // a partial Fisher-Yates shuffle: `want` distinct heaters
                s += GOLDEN;
                const int j = i + (int)(fmix32(s) % (uint32_t)(n - i));
                const uint8_t t = pick[i];
                pick[i] = pick[j];
                pick[j] = t;
                noz[(pick[i] >> 3) * 14 + packet] |= (uint8_t)(1u << (pick[i] & 7));
            }
        }
    }
}

void printcart_pattern_pair(uint8_t *noz, uint32_t k, const printcart_random_plan_t *plan)
{
    const printcart_random_t *r = &plan->cfg;
    memset(noz, 0, PRINTCART_NOZDATA_SZ);
    const int p = ((k / r->repeat) & 1) ? r->last : r->first;
    for (int c = 0; c < 3; c++) {
        if ((r->colors >> c) & 1) {
            printcart_fire_nozzle_color(noz, p, c);
        }
    }
}
