// PolyDye cartridge-bus probe for an Arduino Uno (ATmega328P, 16 MHz).
//
// Measures the PolyDye main board's 3.3 V cartridge signals on J5, with the ribbon to the daughter board
// unplugged. Wiring: wiring.png in this folder. Every probe pin stays a plain INPUT and is never driven;
// each probe wire has a 1 kOhm series resistor. Never connect the Uno's 5V, 3V3 or VIN to the PolyDye board.
//
// Serial: 115200 baud, one command per line.
//   w [n]   pulse widths and rising-edge times on D8 (input capture ICP1), up to 200 pulses.
//           For F3/F5 (pulses of 1.8 us or longer).
//   r [n]   rising-edge times only on D8, up to 300 edges. For short pulses such as CSYNC and DCLK.
//   c       records every change on D2..D7 during one column (4 us resolution), for the slow bus mode.
//   Add "raw" after w/r to also print every timestamp.
//
// Timer1 runs at 16 MHz (62.5 ns) for w/r. Interrupts are off while capturing, so nothing is printed until
// the capture ends (buffer full, or no edge for 0.5 s after the first one, or none at all for 10 s).

#include <avr/io.h>
#include <avr/interrupt.h>

static const uint16_t kMaxPulses = 200;  // 6 bytes each
static const uint16_t kMaxEdges = 300;   // 4 bytes each
static const uint16_t kMaxChanges = 400; // 3 bytes each
static uint8_t s_buf[1200];

static uint32_t *const s_rise = (uint32_t *)s_buf;
static uint16_t *const s_width = (uint16_t *)(s_buf + 4 * kMaxPulses);

// ---- D8 input capture ---------------------------------------------------------------------------------------

// Captures up to n rising edges (exact, by input capture) and, if widths, the following falling edge.
// The falling edge is found by polling D8 right after the rising capture: switching the capture edge in
// software is too slow for 1.8 us pulses. Returns the count captured.
static uint16_t capture_edges(uint16_t n, bool widths)
{
    const uint16_t first_timeout = 2441;  // overflows of 4.096 ms: 10 s
    const uint16_t idle_timeout = 122;    // 0.5 s
    uint16_t count = 0, ovf = 0, idle = 0;

    cli();
    TCCR1A = 0;
    TCCR1B = _BV(ICES1) | _BV(CS10);  // rising edge, no prescaler
    TIMSK1 = 0;
    TCNT1 = 0;
    TIFR1 = _BV(ICF1) | _BV(TOV1);
    while (count < n) {
        uint8_t f = TIFR1;
        if (f & _BV(ICF1)) {
            uint16_t fall = 0;
            bool fall_ok = true;
            if (widths) {
                // Unrolled: each check costs 2 cycles (125 ns) while D8 is high. Gives up after ~170 us.
                uint8_t guard = 0;
                do {
                    if (!(PINB & 1)) goto low;
                    if (!(PINB & 1)) goto low;
                    if (!(PINB & 1)) goto low;
                    if (!(PINB & 1)) goto low;
                } while (--guard);
                fall_ok = false;
            low:
                fall = TCNT1;
            }
            uint16_t t = ICR1;
            TIFR1 = _BV(ICF1);
            uint16_t o = ovf;
            if ((f & _BV(TOV1)) && t < 0x8000) {
                o++;  // the timer wrapped before this capture but the overflow isn't counted yet
            }
            s_rise[count] = ((uint32_t)o << 16) | t;
            if (widths) {
                s_width[count] = fall_ok ? (uint16_t)(fall - t) : 0xFFFF;
            }
            count++;
            idle = 0;
        }
        if (f & _BV(TOV1)) {
            TIFR1 = _BV(TOV1);
            ovf++;
            if (++idle > (count ? idle_timeout : first_timeout)) {
                break;
            }
        }
    }
    TCCR1B = 0;
    sei();
    return count;
}

static void print_us(uint32_t ticks)
{
    Serial.print(ticks / 16);
    Serial.print('.');
    uint8_t frac = (ticks % 16) * 10000UL / 16 / 100;  // two decimals
    if (frac < 10) {
        Serial.print('0');
    }
    Serial.print(frac);
}

// Groups edges into columns (a gap longer than 30 us starts a new one) and prints the statistics.
static void report_edges(uint16_t count, bool widths, bool raw)
{
    Serial.print(widths ? F("pulses: ") : F("rising edges: "));
    Serial.println(count);
    if (!count) {
        Serial.println(F("nothing seen on D8 (is the ESP32 sending? is the wire on the right J5 pin?)"));
        return;
    }
    if (widths) {
        uint16_t wmin = 0xFFFF, wmax = 0;
        uint32_t wsum = 0;
        for (uint16_t i = 0; i < count; i++) {
            wmin = min(wmin, s_width[i]);
            wmax = max(wmax, s_width[i]);
            wsum += s_width[i];
        }
        Serial.print(F("width us: min "));
        print_us(wmin);
        Serial.print(F("  avg "));
        print_us(wsum / count);
        Serial.print(F("  max "));
        print_us(wmax);
        Serial.println();
    }

    const uint32_t gap = 30UL * 16;
    uint16_t groups = 1, per = 1, per_min = 0xFFFF, per_max = 0;
    uint32_t in_min = 0xFFFFFFFF, in_max = 0;
    uint32_t col_min = 0xFFFFFFFF, col_max = 0, col_first = s_rise[0], col_last = s_rise[0];
    for (uint16_t i = 1; i < count; i++) {
        uint32_t d = s_rise[i] - s_rise[i - 1];
        if (d > gap) {
            uint32_t p = s_rise[i] - col_last;
            col_min = min(col_min, p);
            col_max = max(col_max, p);
            col_last = s_rise[i];
            per_min = min(per_min, per);
            per_max = max(per_max, per);
            per = 1;
            groups++;
        } else {
            in_min = min(in_min, d);
            in_max = max(in_max, d);
            per++;
        }
    }
    Serial.print(F("columns seen: "));
    Serial.println(groups);
    if (groups > 2) {
        // The first and last columns may be cut off by the start/end of the capture.
        Serial.print(F("edges per column (complete ones): "));
        Serial.print(per_min);
        Serial.print(F(".."));
        Serial.println(per_max);
    }
    if (groups > 1) {
        Serial.print(F("column period us: min "));
        print_us(col_min);
        Serial.print(F("  avg "));
        print_us((col_last - col_first) / (groups - 1));
        Serial.print(F("  max "));
        print_us(col_max);
        Serial.println();
    }
    if (in_max) {
        Serial.print(F("edge spacing inside a column us: min "));
        print_us(in_min);
        Serial.print(F("  max "));
        print_us(in_max);
        Serial.println();
    }
    if (raw) {
        Serial.println(F("RAW rise_ticks [width_ticks] (62.5 ns)"));
        for (uint16_t i = 0; i < count; i++) {
            Serial.print(s_rise[i] - s_rise[0]);
            if (widths) {
                Serial.print(' ');
                Serial.print(s_width[i]);
            }
            Serial.println();
        }
        Serial.println(F("END"));
    }
}

// ---- D2..D7 change capture ----------------------------------------------------------------------------------

static void capture_changes()
{
    uint16_t *dt = (uint16_t *)s_buf;
    uint8_t *val = s_buf + 2 * kMaxChanges;
    uint16_t count = 0, ovf = 0;

    cli();
    TCCR1A = 0;
    TCCR1B = _BV(CS11) | _BV(CS10);  // /64: 4 us per tick
    TIMSK1 = 0;
    TCNT1 = 0;
    TIFR1 = _BV(TOV1);
    uint8_t last = PIND & 0xFC;
    // Wait (up to about 10 s) for the first change, which marks the start of a column.
    while ((PIND & 0xFC) == last) {
        if (TIFR1 & _BV(TOV1)) {
            TIFR1 = _BV(TOV1);
            if (++ovf > 38) {
                break;
            }
        }
    }
    uint16_t t_last = TCNT1;
    while (count < kMaxChanges) {
        uint8_t v = PIND & 0xFC;
        uint16_t now = TCNT1;
        if (v != last) {
            dt[count] = count ? now - t_last : 0;
            val[count] = v;
            count++;
            last = v;
            t_last = now;
        } else if ((uint16_t)(now - t_last) > 25000) {
            break;  // 100 ms without a change: the column is over
        }
    }
    TCCR1B = 0;
    sei();

    Serial.print(F("CAPTURE "));
    Serial.print(count);
    Serial.println(F(" changes, tick 4 us, columns: ticks_since_first value(D7..D2 as bits 7..2)"));
    uint32_t t = 0;
    for (uint16_t i = 0; i < count; i++) {
        t += dt[i];
        Serial.print(t);
        Serial.print(' ');
        Serial.println(val[i], HEX);
    }
    Serial.println(F("END"));
}

// ---- command line -------------------------------------------------------------------------------------------

void setup()
{
    DDRD &= ~0xFC;  // D2..D7 inputs, no pull-ups
    PORTD &= ~0xFC;
    DDRB &= ~_BV(0);  // D8 input, no pull-up
    PORTB &= ~_BV(0);
    Serial.begin(115200);
    Serial.println(F("PolyDye probe ready. w [n] [raw] | r [n] [raw] | c"));
}

void loop()
{
    if (!Serial.available()) {
        return;
    }
    String line = Serial.readStringUntil('\n');
    line.trim();
    if (!line.length()) {
        return;
    }
    char cmd = line[0];
    long n = line.length() > 2 ? line.substring(2).toInt() : 0;
    bool raw = line.indexOf(F("raw")) >= 0;
    if (cmd == 'w' || cmd == 'r') {
        bool widths = cmd == 'w';
        uint16_t max_n = widths ? kMaxPulses : kMaxEdges;
        if (n <= 0 || n > (long)max_n) {
            n = max_n;
        }
        Serial.println(F("armed, waiting for edges on D8..."));
        Serial.flush();
        report_edges(capture_edges((uint16_t)n, widths), widths, raw);
    } else if (cmd == 'c') {
        Serial.println(F("armed, waiting for D2..D7 to change..."));
        Serial.flush();
        capture_changes();
    } else {
        Serial.println(F("commands: w [n] [raw] | r [n] [raw] | c"));
    }
}
