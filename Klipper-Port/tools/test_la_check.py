#!/usr/bin/env python3
"""Tests for la_check.py and the sigrok decoder, on synthetic captures of the firmware's own waveforms.

    python3 tools/test_la_check.py --la-ref build-host/la_ref

la_ref (firmware/test/host) prints the bus words of a column from the firmware's C code. The tests turn them into
what an analyzer at the FFC would record: each line delayed through the level shifters (different rising and
falling delays per chip), and PWRA/PWRB as the fire stage drives them into about 260 ohm (a pulse starting with
each F3/F5 trigger, 4.2-5.1 us long), sampled at 100 MHz and exported like DSView/ATK-Logic, as a CSV of the rows
where something changes. The decoder test also needs sigrok-cli and is skipped without it.
"""

import contextlib
import io
import json
import os
import random
import shutil
import subprocess
import sys
import tempfile
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import la_check  # noqa: E402

LA_REF = os.environ.get("LA_REF", "")
SIGNALS = la_check.SIGNALS
OUTPUTS = la_check.OUTPUTS
RATE = 100e6
STOCK = 1 / 2.82e6     # the word period the board measures with the stock clock (2.857 MHz nominal)
# A random column of nozzle data (84 hex digits): data on D1-D3, F3 and F5 in most packets.
MIXED = random.Random(2).randbytes(42).hex()
# Rising and falling delay (ns): U1 (7.6 V) for the D lines and CSYNC, U2 (12.6 V) for S1-S5 and DCLK, the
# GPIOs straight to the header for F3/F5; for PWRA/PWRB the rise after the trigger's (the fall follows the load).
DELAY_NS = {"D1": (150, 105), "D2": (156, 110), "D3": (147, 101), "CSYNC": (152, 107),
            "S1": (121, 84), "S2": (119, 86), "S3": (124, 83), "S4": (118, 85), "S5": (122, 88), "DCLK": (120, 82),
            "F3": (5, 5), "F5": (5, 5), "PWRA": (61, 0), "PWRB": (63, 0)}
# The breakout's pin order (cartridge contact order, hardware/README.md section 4) on analyzer channels 0-15.
BREAKOUT = ("S3", "DCLK", "D1", "TS", "D2", "GND", "PWRA", "PWRB", "S5", "D3", "CSYNC", "S1", "S4", "S2", "GND",
            "ID")
# The same, with F3/F5 probed at the daughter board's header instead of PWRA/PWRB at the cable.
HEADER = tuple({"PWRA": "F3", "PWRB": "F5"}.get(s, s) for s in BREAKOUT)


def c_wave(template, pulse, noz, fire=True):
    out = subprocess.run([LA_REF, "wave", template, str(pulse), noz] + ([] if fire else ["nofire"]),
                         check=True, capture_output=True, text=True).stdout
    return [int(x, 16) for x in out.split()]


def high_intervals(words, bit, start, period, delay, slow_fall=0.0):
    """(rise, fall) times of a bus line over one column."""
    v = [(w >> bit) & 1 for w in words] + [0]
    out, prev, rise = [], 0, None
    for k, x in enumerate(v):
        if x and not prev:
            rise = start + k * period + delay[0] * 1e-9
        elif prev and not x:
            out.append((rise, start + k * period + delay[1] * 1e-9 + slow_fall))
        prev = x
    return out


def output_intervals(words, trigger, start, period, delay_ns, rnd, slow_fall=0.0, skip=()):
    """A fire output: a 4.2-5.1 us pulse starting with each trigger pulse (plus slow_fall for a light load), leaving
    out the pulses numbered in skip."""
    rises = high_intervals(words, la_check.REF.BUS_BITS[trigger], start, period, (delay_ns, 0))
    return [(a, a + rnd.uniform(4.2e-6, 5.1e-6) + slow_fall) for k, (a, _) in enumerate(rises) if k not in skip]


def synth(path, words, period, wiring, columns=4, col_period=400e-6, first=-60e-6, slow_fall=None, fmt="dsview",
          noise=None, invert=(), column_words=None, glitches=(), no_last_fall=()):
    """Writes a capture of `columns` identical columns. wiring[channel] = signal name (or anything else for a line
    that stays LOW). The first column starts at `first` (negative: cut off by the start of the capture).
    noise[name] = number of random pulses on that (floating) pin; signals in `invert` arrive inverted;
    column_words[c] replaces the words of column c; glitches = (signal, start, end) pulses added;
    slow_fall[name] lengthens a bus line's or fire output's pulses; the outputs in no_last_fall never fall after
    their last rise."""
    slow_fall = slow_fall or {}
    column_words = column_words or {}
    noise = noise or {}
    rnd = random.Random(11)
    span = first + columns * col_period
    edges = []
    for ch, sig in enumerate(wiring):
        iv = []
        for _ in range(noise.get(sig, 0)):
            a = rnd.uniform(0, span)
            iv.append((a, a + rnd.uniform(10e-9, 80e-9)))
        iv += [(a, b) for s, a, b in glitches if s == sig]
        if sig in SIGNALS:
            for c in range(columns):
                iv += high_intervals(column_words.get(c, words), la_check.REF.BUS_BITS[sig], first + c * col_period,
                                     period, DELAY_NS[sig], slow_fall.get(sig, 0.0))
        elif sig in OUTPUTS:
            for c in range(columns):
                iv += output_intervals(column_words.get(c, words), OUTPUTS[sig], first + c * col_period, period,
                                       DELAY_NS[sig][0], rnd, slow_fall.get(sig, 0.0))
            if sig in no_last_fall:
                iv[-1] = (iv[-1][0], 1.0)
        merged = []
        for a, b in sorted(iv):
            if merged and a <= merged[-1][1]:
                merged[-1][1] = max(merged[-1][1], b)
            else:
                merged.append([a, b])
        inv = sig in invert
        e = [(0, 1)] if inv else []
        for a, b in merged:
            e += [(int(np.ceil(a * RATE)), 0 if inv else 1), (int(np.ceil(b * RATE)), 1 if inv else 0)]
        edges.append(e)
    end = int(np.ceil((first + columns * col_period) * RATE))
    rows = sorted({0, end} | {s for e in edges for s, _ in e if 0 <= s <= end})
    levels = []
    for e in edges:
        if not e:
            levels.append(np.zeros(len(rows), dtype=np.int8))
            continue
        s = np.array([x for x, _ in e], dtype=np.int64)
        lv = np.array([v for _, v in e], dtype=np.int8)
        i = np.searchsorted(s, rows, side="right") - 1
        levels.append(np.where(i < 0, 0, lv[np.clip(i, 0, None)]))
    levels = np.array(levels).T
    with open(path, "w", encoding="utf-16" if fmt == "utf16" else "utf-8", newline="\n") as f:
        if fmt == "index":
            f.write("Sample," + ",".join(str(i) for i in range(len(wiring))) + "\n")
            for r, lv in zip(rows, levels):
                f.write("%d,%s\n" % (r, ",".join(map(str, lv))))
            return
        f.write("; CSV, generated by DSView, sampled on synthetic\n; Channels (%d/%d)\n; Sample rate: 100 MHz\n"
                "; Sample count: %d\n" % (len(wiring), len(wiring), end))
        f.write("Time(s)," + ",".join(" %d" % i for i in range(len(wiring))) + "\n")
        for r, lv in zip(rows, levels):
            f.write("%s,%s\n" % ("%0.15g" % (r / RATE), ",".join(map(str, lv))))


def write_map(path, wiring, labels=None):
    with open(path, "w") as f:
        f.write("# analyzer channel: signal\n")
        for ch, sig in enumerate(labels or wiring):
            known = sig in SIGNALS or sig in OUTPUTS or sig in ("GND", "ignore") or sig.startswith("unknown:")
            f.write("%d: %s\n" % (ch, sig if known else "unknown:" + sig))


class LaCheck(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="la-check-")

    def tearDown(self):
        shutil.rmtree(self.tmp)

    def run_check(self, words, period, wiring, *args, labels=None, use_map=True, **kw):
        csv = os.path.join(self.tmp, "capture.csv")
        synth(csv, words, period, wiring, **kw)
        argv = [csv, "--json", os.path.join(self.tmp, "r.json")] + list(args)
        if use_map:
            write_map(os.path.join(self.tmp, "map.yaml"), wiring, labels)
            argv += ["--map", os.path.join(self.tmp, "map.yaml")]
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = la_check.main(argv)
        self.text = out.getvalue()
        with open(os.path.join(self.tmp, "r.json")) as f:
            r = json.load(f)
        r["rc"] = rc
        return r

    def assert_ok(self, r):
        self.assertTrue(r["ok"], self.text)
        self.assertEqual(r["rc"], 0)

    def test_generator_matches_the_firmware(self):
        rnd = random.Random(7)
        nozzle_data = ["all", "none"] + ["".join("%02x" % rnd.randrange(256) for _ in range(42)) for _ in range(3)]
        for template in la_check.TEMPLATE_ORDER:
            cart = "black" if template in la_check.REF.BLACK_TEMPLATES else "color"
            for pulse in la_check.PULSES:
                for noz in nozzle_data:
                    for fire in (True, False):
                        data = (la_check.REF.PATTERNS[noz][cart] if noz in la_check.REF.PATTERNS else
                                bytes(42) if noz == "none" else bytes.fromhex(noz))
                        self.assertEqual(
                            la_check.generate_waveform(la_check.REF.TEMPLATES[template][pulse], data, fire),
                            c_wave(template, pulse, noz, fire), (template, pulse, noz, fire))

    def test_clean_capture(self):
        r = self.run_check(c_wave("color_b_late", 6, "all"), STOCK, BREAKOUT)
        self.assert_ok(r)
        self.assertAlmostEqual(r["period_ns"], STOCK * 1e9, delta=0.3)
        self.assertEqual(r["clock"], "stock")
        self.assertEqual((r["template"], r["pulse"], r["pattern"], r["fire"]), ("color_b_late", 6, "all", True))
        # The first column started before the capture.
        self.assertEqual(r["columns"], {"complete": 3, "partial": 1})
        # At the cable: the fire outputs, 4.2-5.1 us, one with each trigger. Not held to the trigger's 6 words.
        for name in ("PWRA", "PWRB"):
            f = r["fire_outputs"][name]
            self.assertEqual(f["per_column"], [14, 14, 14])
            self.assertTrue(f["rises_ok"])
            self.assertTrue(4.15 <= f["width_min_us"] and f["width_max_us"] <= 5.15, f)
        self.assertEqual(r["fire_pulses"], {})
        self.assertTrue(r["packets"]["ok"], r["packets"])
        self.assertIn("14 packets, DCLK 4 pulse(s) of 2 word(s) per packet", r["packets"]["got"])
        lines = {ln["label"]: ln for ln in r["lines"] if ln["kind"] == "signal"}
        self.assertTrue(all(ln["mismatches"] == 0 for ln in lines.values()))
        self.assertIn("Result: OK", self.text)

    def test_wrong_bus_clock(self):
        # The 3.25 MHz the board measured with the removed faster clock.
        for args in ((), ("--clock", "stock")):
            r = self.run_check(c_wave("color_b_late", 6, "all"), 1 / 3.251e6, BREAKOUT, *args)
            self.assertFalse(r["ok"])
            self.assertIsNone(r["clock"])
            self.assertIn("the bus runs at 3.251 MHz, not the stock clock (2.857 MHz nominal, the board measures "
                          "about 2.82)", r["problems"])

    def test_longer_pulse_detected(self):
        r = self.run_check(c_wave("color_b_late", 8, "all"), STOCK, BREAKOUT)
        self.assert_ok(r)
        self.assertEqual((r["template"], r["pulse"], r["pattern"]), ("color_b_late", 8, "all"))
        self.assertTrue(r["fire_outputs"]["PWRA"]["rises_ok"])
        r = self.run_check(c_wave("color_b_late", 8, "all"), STOCK, HEADER)
        self.assert_ok(r)
        self.assertAlmostEqual(r["fire_pulses"]["F3"]["width_us"], 8 * STOCK * 1e6, delta=0.03)

    def test_fire_triggers_at_the_header(self):
        r = self.run_check(c_wave("color_b_late", 6, "all"), STOCK, HEADER)
        self.assert_ok(r)
        for name in ("F3", "F5"):
            f = r["fire_pulses"][name]
            self.assertEqual(f["per_column"], [14, 14, 14])
            self.assertAlmostEqual(f["width_words"], 6, delta=0.15)
        self.assertEqual(r["fire_outputs"], {})

    def test_given_template_that_doesnt_match(self):
        r = self.run_check(c_wave("color_b_late", 6, "all"), STOCK, BREAKOUT, "--template", "black_b", "--pulse", "6")
        self.assertFalse(r["ok"])
        self.assertEqual(r["rc"], 1)
        bad = {ln["label"] for ln in r["lines"] if ln.get("mismatches")}
        # color_b_late has CSYNC and F3 a word later than black_b, so PWRA rises a word later too; DCLK, S1-S5 and F5
        # are the same.
        self.assertIn("CSYNC", bad)
        self.assertFalse(bad & {"DCLK", "S1", "S2", "S3", "S4", "S5"}, bad)
        self.assertFalse(r["fire_outputs"]["PWRA"]["rises_ok"])
        self.assertTrue(r["fire_outputs"]["PWRB"]["rises_ok"])
        self.assertIn("PWRA (channel 6): in column 2 a pulse rises at word 13 (packet 0 word 13), its F3 trigger at "
                      "word 12 (packet 0 word 12)", r["problems"])

    def test_swapped_lines(self):
        wiring = list(BREAKOUT)
        labels = list(BREAKOUT)
        s2, s4 = wiring.index("S2"), wiring.index("S4")
        wiring[s2], wiring[s4] = "S4", "S2"
        r = self.run_check(c_wave("color_b_late", 6, "all"), STOCK, wiring, labels=labels)
        self.assertFalse(r["ok"])
        self.assertEqual(r["swaps"], [["S2", "S4"]])
        self.assertIn("S2 and S4 look swapped", r["problems"])
        bad = {ln["label"] for ln in r["lines"] if ln.get("mismatches")}
        self.assertEqual(bad, {"S2", "S4"})

    def test_missing_line(self):
        wiring = list(BREAKOUT)
        labels = list(BREAKOUT)
        wiring[wiring.index("S3")] = "open"
        r = self.run_check(c_wave("color_b_late", 6, "all"), STOCK, wiring, labels=labels)
        self.assertFalse(r["ok"])
        self.assertIn("S3", r["not_seen"])
        self.assertTrue(any("S3 (channel 0) never changes: stuck LOW" in p for p in r["problems"]), r["problems"])

    def test_identify_without_a_map(self):
        wiring = list(BREAKOUT)
        random.Random(3).shuffle(wiring)
        r = self.run_check(c_wave("color_b_late", 7, "all"), STOCK, wiring, "--expect-all", use_map=False)
        self.assertEqual((r["template"], r["pulse"], r["pattern"]), ("color_b_late", 7, "all"))
        got = {e["channel"]: e.get("signal") for e in r["identified"]}
        # With every nozzle firing, D1-D3 stay LOW like GND: they can't be told apart.
        found = [s for s in SIGNALS + tuple(OUTPUTS) if s not in ("D1", "D2", "D3")]
        for ch, sig in enumerate(wiring):
            self.assertEqual(got[str(ch)], sig if sig in found else None, (ch, sig, self.text))
        self.assertEqual(r["not_seen"], [])
        self.assert_ok(r)
        # The suggested map checks out as a map.
        with open(os.path.join(self.tmp, "m.yaml"), "w") as f:
            f.write("".join("%s: %s\n" % (m["channel"], m["signal"]) for m in r["suggested_map"]))
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = la_check.main([os.path.join(self.tmp, "capture.csv"), "--map", os.path.join(self.tmp, "m.yaml")])
        self.assertEqual(rc, 0, out.getvalue())

    def test_data_lines_idle_with_pattern_all(self):
        r = self.run_check(c_wave("color_b_late", 6, "all"), STOCK, BREAKOUT, use_map=False)
        self.assertEqual(r["not_seen"], [])
        notes = {e["channel"]: e.get("note", "") for e in r["identified"]}
        self.assertIn("D1/D2/D3 stay LOW too", notes[str(BREAKOUT.index("D1"))])

    def test_lightly_loaded_fire_output(self):
        # Each PWRA pulse runs into the next, as with 1 kOhm: one long high per column.
        r = self.run_check(c_wave("color_b_late", 6, "all"), STOCK, BREAKOUT, slow_fall={"PWRA": 30e-6})
        self.assertFalse(r["ok"])
        self.assertTrue(any(p.startswith("PWRA (channel 6): pulses up to") and "about 260 Ohm" in p
                            for p in r["problems"]), r["problems"])
        self.assertEqual({ln["label"] for ln in r["lines"] if ln.get("mismatches")}, set())
        self.assertTrue(r["fire_outputs"]["PWRB"]["rises_ok"])

    def test_unloaded_fire_output(self):
        wiring = ["HIGH" if s == "PWRA" else s for s in BREAKOUT]
        r = self.run_check(c_wave("color_b_late", 6, "all"), STOCK, wiring, labels=BREAKOUT, invert=("HIGH",))
        self.assertTrue(any(p.startswith("PWRA (channel 6) never changes: stuck HIGH") and "260 Ohm" in p
                            for p in r["problems"]), r["problems"])

    def test_no_fire_capture_at_the_cable(self):
        # Live ink off: the triggers stay LOW, so the mapped outputs idle LOW. That's a valid capture.
        r = self.run_check(c_wave("color_b_late", 6, "all", fire=False), STOCK, BREAKOUT)
        self.assert_ok(r)
        self.assertFalse(r["fire"])
        # An output held HIGH isn't, triggers or not.
        wiring = ["HIGH" if s == "PWRA" else s for s in BREAKOUT]
        r = self.run_check(c_wave("color_b_late", 6, "all", fire=False), STOCK, wiring, labels=BREAKOUT,
                           invert=("HIGH",))
        self.assertTrue(any(p.startswith("PWRA (channel 6) never changes: stuck HIGH") for p in r["problems"]),
                        r["problems"])

    def test_pulse_on_an_idle_data_line(self):
        # With PATTERN=all the D lines stay LOW; one D1 pulse between columns must still be reported.
        r = self.run_check(c_wave("color_b_late", 6, "all"), STOCK, BREAKOUT, glitches=(("D1", 600e-6, 600.5e-6),))
        self.assertFalse(r["ok"])
        self.assertIn("D1 (channel 2): 2 edge(s) between columns, at 600.0 us, 600.5 us", r["problems"])

    def test_last_output_pulse_never_falls(self):
        r = self.run_check(c_wave("color_b_late", 6, "all"), STOCK, BREAKOUT, no_last_fall=("PWRB",))
        self.assertTrue(any(p.startswith("PWRB (channel 7): pulses up to at least") and "longer than the 10 us"
                            in p for p in r["problems"]), r["problems"])

    def test_output_pulse_between_columns(self):
        r = self.run_check(c_wave("color_b_late", 6, "all"), STOCK, BREAKOUT, glitches=(("PWRA", 600e-6, 601e-6),))
        self.assertFalse(r["ok"])
        self.assertIn("PWRA (channel 6): 1 pulse(s) between columns, at 600.0 us", r["problems"])

    def test_swapped_fire_outputs(self):
        wiring = list(BREAKOUT)
        a, b = wiring.index("PWRA"), wiring.index("PWRB")
        wiring[a], wiring[b] = "PWRB", "PWRA"
        r = self.run_check(c_wave("color_b_late", 6, "all"), STOCK, wiring, labels=BREAKOUT)
        self.assertFalse(r["ok"])
        self.assertFalse(r["fire_outputs"]["PWRA"]["rises_ok"])
        self.assertFalse(r["fire_outputs"]["PWRB"]["rises_ok"])

    def test_crosstalk_copy_on_a_higher_channel(self):
        # Undriven ID (channel 15) picks up a copy of S2 (channel 13), as the cable's pins 8 and 13 did. The mapped
        # S2 keeps it, and the copy doesn't move into the suggested map.
        wiring = list(BREAKOUT)
        wiring[15] = "S2"
        r = self.run_check(c_wave("color_b_late", 6, "all"), STOCK, wiring, "--write-map",
                           os.path.join(self.tmp, "m.yaml"), labels=BREAKOUT)
        self.assert_ok(r)
        ids = {e["channel"]: e for e in r["identified"]}
        self.assertNotIn("duplicate", ids["13"])
        self.assertTrue(ids["15"]["duplicate"])
        self.assertIn("copies S2 from channel 13", ids["15"]["note"])
        with open(os.path.join(self.tmp, "m.yaml")) as f:
            text = f.read()
        self.assertIn("13: S2\n", text)
        self.assertIn("15: unknown:ID    # copies S2 from channel 13", text)

    def test_identified_lines_are_checked_word_by_word(self):
        # An extra S2 pulse in packet 3 still correlates well enough to identify S2, so its words are compared.
        words = c_wave("color_b_late", 6, "all")
        packet = len(words) // 14
        words[3 * packet + 24] |= 1 << la_check.REF.BUS_BITS["S2"]
        r = self.run_check(words, STOCK, BREAKOUT, use_map=False)
        self.assertFalse(r["ok"])
        ch = str(BREAKOUT.index("S2"))
        self.assertTrue(any(p.startswith("S2 (channel %s, identified): 3 word(s) differ; first in column 2, "
                                         "packet 3 word 24" % ch) for p in r["problems"]), r["problems"])

    def test_inverted_line(self):
        r = self.run_check(c_wave("color_b_late", 6, "all"), STOCK, BREAKOUT, "--expect-all", use_map=False,
                           invert=("S1",))
        self.assertFalse(r["ok"])
        self.assertIn("channel %d carries S1 inverted" % BREAKOUT.index("S1"), r["problems"])
        self.assertIn("S1", r["not_seen"])

    def test_long_pulses(self):
        # 9 words at 2.82 MHz is 3.19 us: over the limit, however little. The limit is on the F3/F5 triggers.
        r = self.run_check(c_wave("color_b_late", 9, "all"), STOCK, HEADER)
        self.assertTrue(any("over the 2.9 us live-ink limit" in p for p in r["problems"]), r["problems"])
        r = self.run_check(c_wave("color_b_late", 9, "all"), STOCK, BREAKOUT)
        self.assertFalse(any("live-ink limit" in p for p in r["problems"]), r["problems"])
        # With pulse 12 the last packet's CSYNC pulses reach well past its last DCLK pulse.
        r = self.run_check(c_wave("color_b_late", 12, "all"), STOCK, BREAKOUT)
        self.assertTrue(r["packets"]["ok"], r["packets"])

    def test_capture_starts_inside_a_column(self):
        # The capture begins one packet into the first column: that column is partial, not compared.
        r = self.run_check(c_wave("color_b_late", 6, "all"), STOCK, BREAKOUT, first=-13e-6)
        self.assert_ok(r)
        self.assertEqual(r["columns"], {"complete": 3, "partial": 1})

    def test_capture_starts_at_the_end_of_a_column(self):
        # Only the last F5 pulse's fall is left of the first column.
        r = self.run_check(c_wave("color_b_late", 6, "all"), STOCK, HEADER, first=-482 * STOCK)
        self.assert_ok(r)
        self.assertEqual(r["columns"], {"complete": 3, "partial": 1})

    def test_malformed_column_inside_the_capture(self):
        words = c_wave("color_b_late", 6, "all")
        packet = len(words) // 14
        short = words[:5 * packet] + [0] * packet + words[6 * packet:]
        r = self.run_check(words, STOCK, BREAKOUT, column_words={2: short})
        self.assertFalse(r["ok"])
        self.assertEqual(r["columns"], {"complete": 3, "partial": 1})
        self.assertTrue(any("first in column 3, packet 5" in p for p in r["problems"]), r["problems"])
        self.assertFalse(r["packets"]["ok"])

    def test_extra_packet_at_the_end_of_a_column(self):
        words = c_wave("color_b_late", 6, "all")
        packet = len(words) // 14
        r = self.run_check(words, STOCK, BREAKOUT, "--template", "color_b_late", "--pulse", "6",
                           column_words={2: words + words[:packet]})
        self.assertFalse(r["ok"])
        self.assertTrue(any(p.startswith("column 3: activity for") for p in r["problems"]), r["problems"])

    def test_glitch_between_columns(self):
        r = self.run_check(c_wave("color_b_late", 6, "all"), STOCK, BREAKOUT, glitches=(("S1", 600e-6, 600.5e-6),))
        self.assertFalse(r["ok"])
        self.assertIn("2 edge(s) between columns, at 600.0 us", r["problems"])

    def test_same_signal_on_two_channels(self):
        wiring = list(BREAKOUT)
        wiring[wiring.index("TS")] = "S2"
        r = self.run_check(c_wave("color_b_late", 6, "all"), STOCK, wiring, "--write-map",
                           os.path.join(self.tmp, "m.yaml"), use_map=False)
        self.assert_ok(r)
        with open(os.path.join(self.tmp, "m.yaml")) as f:
            text = f.read()
        # A tie with neither labelled: the lower channel keeps S2.
        self.assertEqual(text.count(": S2"), 1, text)
        self.assertIn("3: S2\n", text)
        self.assertIn("13: unknown:13    # copies S2 from channel 3", text)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = la_check.main([os.path.join(self.tmp, "capture.csv"), "--map", os.path.join(self.tmp, "m.yaml")])
        self.assertEqual(rc, 0, out.getvalue())

    def test_suggested_map_corrects_a_map(self):
        # Channel 3 (TS, never driven) was guessed to be S2, which is really on channel 13; channel 5 is ignored.
        labels = ["unknown:%d" % i for i in range(16)]
        labels[3], labels[5] = "S2", "ignore"
        r = self.run_check(c_wave("color_b_late", 6, "all"), STOCK, BREAKOUT, "--write-map",
                           os.path.join(self.tmp, "m.yaml"), labels=labels)
        self.assertFalse(r["ok"])
        with open(os.path.join(self.tmp, "m.yaml")) as f:
            text = f.read()
        self.assertEqual(text.count(": S2"), 1, text)
        self.assertIn("13: S2", text)
        self.assertIn("3: unknown:3    # was S2, found on another channel", text)
        self.assertIn("5: ignore", text)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = la_check.main([os.path.join(self.tmp, "capture.csv"), "--map", os.path.join(self.tmp, "m.yaml")])
        self.assertEqual(rc, 0, out.getvalue())

    def test_only_some_lines_connected(self):
        wiring = [s if s in ("DCLK", "S1") else "open" for s in BREAKOUT]
        labels = ["DCLK" if s == "DCLK" else "unknown:%d" % i for i, s in enumerate(wiring)]
        r = self.run_check(c_wave("color_b_late", 6, "all"), STOCK, wiring, labels=labels)
        self.assert_ok(r)
        self.assertIn("S2", r["not_seen"])
        r = self.run_check(c_wave("color_b_late", 6, "all"), STOCK, wiring, "--expect-all", labels=labels)
        self.assertFalse(r["ok"])

    def test_floating_pin(self):
        # TS left floating, glitching at random far more often than any bus line toggles.
        r = self.run_check(c_wave("color_b_late", 6, "all"), STOCK, BREAKOUT, noise={"TS": 20000})
        ts = [ln for ln in r["lines"] if ln["label"] == "TS"][0]
        self.assertGreater(ts["edges"], 20000)
        self.assertAlmostEqual(r["period_ns"], STOCK * 1e9, delta=0.3)
        self.assertEqual(r["columns"]["complete"], 3)
        self.assertFalse(ts["clocked"])
        self.assertTrue(all(ln["mismatches"] == 0 for ln in r["lines"] if ln["kind"] == "signal"), self.text)

    def test_nothing_recognised(self):
        # Clocked bursts, but nothing that looks like a cartridge line (DCLK alone, inverted).
        wiring = [s if s == "DCLK" else "open" for s in BREAKOUT]
        r = self.run_check(c_wave("color_b_late", 6, "all"), STOCK, wiring, use_map=False, invert=("DCLK",))
        self.assertFalse(r["ok"])
        self.assertIn("no cartridge signal recognised on any channel, so nothing was compared", r["problems"])

    def test_other_csv_layouts(self):
        for fmt, extra in (("utf16", []), ("index", ["--rate", "100e6"])):
            r = self.run_check(c_wave("black_a", 6, "all"), STOCK, BREAKOUT, *extra, fmt=fmt)
            self.assert_ok(r)
            self.assertEqual(r["template"], "black_a")

    def test_bad_input(self):
        csv = os.path.join(self.tmp, "x.csv")
        with open(csv, "w") as f:
            f.write("0,1,0\n1,0,1\n")
        good = os.path.join(self.tmp, "capture.csv")
        synth(good, c_wave("color_b_late", 6, "all"), STOCK, BREAKOUT, columns=2)
        with contextlib.redirect_stderr(io.StringIO()), contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(la_check.main([csv]), 2)
            for bad in (["--pulse", "eight"], ["--pulse", "13"], ["--gap", "0"], ["--gap", "inf"],
                        ["--fire-window", "nan"], ["--rate", "-1"],
                        ["--json", os.path.join(self.tmp, "no", "such", "dir.json")]):
                self.assertEqual(la_check.main([good] + bad), 2, bad)

    def test_one_fire_pulse_too_long(self):
        words = c_wave("color_b_late", 6, "all")
        packet = len(words) // 14
        f3 = 1 << la_check.REF.BUS_BITS["F3"]
        for k in range(2):  # packet 4's F3 pulse two words longer
            words[4 * packet + 19 + k] |= f3
        r = self.run_check(words, STOCK, HEADER, "--template", "color_b_late", "--pulse", "6")
        self.assertIn("F3: 3 of 42 pulse(s) are not 6 words long (8.0-8.0 words, 2.83-2.83 us)", r["problems"])


VCD_LINES = SIGNALS + tuple(OUTPUTS)


def write_vcd(path, words, period, columns=3, col_period=400e-6, first=20e-6, tail=None, stuck_high=(),
              glitches=(), slow_fall=None, no_last_fall=(), skip_output=None, output_words=None):
    """The same synthetic bus as a VCD for sigrok-cli (10 ns timescale = 100 MHz), the fire triggers and their outputs
    included. The capture ends `tail` after the last column's words (default: a column period after its start);
    lines in stuck_high stay HIGH; slow_fall[name] lengthens a fire output's pulses; the outputs in no_last_fall
    never fall after their last rise; skip_output[name] = pulse numbers missing from every column; the outputs
    follow output_words' triggers if given."""
    slow_fall = slow_fall or {}
    skip_output = skip_output or {}
    rnd = random.Random(5)
    events = []
    for i, sig in enumerate(VCD_LINES):
        if sig in stuck_high:
            continue
        for c in range(columns):
            if sig in OUTPUTS:
                iv = output_intervals(output_words or words, OUTPUTS[sig], first + c * col_period, period,
                                      DELAY_NS[sig][0], rnd, slow_fall.get(sig, 0.0), skip_output.get(sig, ()))
                if sig in no_last_fall and c == columns - 1:
                    iv[-1] = (iv[-1][0], 1.0)
            else:
                iv = high_intervals(words, la_check.REF.BUS_BITS[sig], first + c * col_period, period, DELAY_NS[sig])
            merged = []
            for a, b in iv:
                if merged and a <= merged[-1][1]:
                    merged[-1][1] = max(merged[-1][1], b)
                else:
                    merged.append([a, b])
            for a, b in merged:
                events += [(int(np.ceil(a * RATE)), i, 1), (int(np.ceil(b * RATE)), i, 0)]
        for s, a, b in glitches:
            if s == sig:
                events += [(int(np.ceil(a * RATE)), i, 1), (int(np.ceil(b * RATE)), i, 0)]
    last = first + (columns - 1) * col_period
    end = int((last + (len(words) * period + tail if tail is not None else col_period)) * RATE)
    # Nothing after the end of the capture (VCD time only moves forward).
    events = sorted(e for e in events if e[0] < end)
    with open(path, "w") as f:
        f.write("$timescale 10 ns $end\n$scope module polydye $end\n")
        for i, sig in enumerate(VCD_LINES):
            f.write("$var wire 1 %s %s $end\n" % (chr(33 + i), sig))
        f.write("$upscope $end\n$enddefinitions $end\n#0\n")
        f.write("".join("%d%s\n" % (sig in stuck_high, chr(33 + i)) for i, sig in enumerate(VCD_LINES)))
        t = None
        for s, i, v in events:
            if s != t:
                f.write("#%d\n" % s)
                t = s
            f.write("%d%s\n" % (v, chr(33 + i)))
        f.write("#%d\n" % end)


# CI sets LA_REQUIRE_SIGROK so a missing sigrok-cli fails instead of skipping.
@unittest.skipUnless(shutil.which("sigrok-cli") or os.environ.get("LA_REQUIRE_SIGROK"), "sigrok-cli not installed")
class Decoder(unittest.TestCase):
    def decode(self, words, period, vcd_args=None, lines=VCD_LINES, raw=False, **options):
        with tempfile.TemporaryDirectory() as tmp:
            vcd = os.path.join(tmp, "bus.vcd")
            write_vcd(vcd, words, period, **(vcd_args or {}))
            pd = "polydye:" + ":".join("%s=%s" % (s.lower(), s) for s in lines)
            pd += "".join(":%s=%s" % kv for kv in options.items())
            env = dict(os.environ, SIGROKDECODE_DIR=os.path.join(HERE, "sigrok-decoder"))
            out = subprocess.run(["sigrok-cli", "-I", "vcd", "-i", vcd, "-P", pd, "-A", "polydye"],
                                 capture_output=True, text=True, env=env)
            if raw:
                return out
            self.assertEqual(out.returncode, 0, out.stderr)
            self.assertNotIn("Traceback", out.stderr + out.stdout)
            return out.stdout.splitlines()

    def test_rejects_non_finite_options(self):
        for key, value in (("fire_window", "nan"), ("tolerance", "inf"), ("fire_window", "-1")):
            out = self.decode(c_wave("color_b_late", 6, "all"), STOCK, raw=True, **{key: value})
            self.assertIn("%s must be a positive number" % key, out.stdout + out.stderr)
            self.assertNotIn("Packet 0", out.stdout)

    def test_clean_bus(self):
        lines = self.decode(c_wave("color_b_late", 6, MIXED), STOCK, template="color_b_late", pulse=6)
        text = "\n".join(lines)
        self.assertEqual(sum("Packet 13" in x for x in lines), 3, text)
        self.assertIn("C ", text)
        self.assertIn("F3 2.1", text)
        self.assertRegex(text, r"PWRA [45]\.\d\d us")
        self.assertNotIn("Timing", text)
        # Nozzle data of packet 0, as the data lines carry it (active LOW).
        noz = bytes.fromhex(MIXED)
        self.assertIn("C %02X M %02X Y %02X" % (noz[0], noz[14], noz[28]), text)

    def test_flags_timing_against_the_template(self):
        lines = self.decode(c_wave("color_b_late", 6, "all"), STOCK, template="black_b", pulse=6)
        text = "\n".join(lines)
        # color_b_late has CSYNC and F3 (so PWRA) a word later than black_b.
        self.assertRegex(text, r"Timing: CSYNC rise at word 2\.\d, expected 1 \(\d\.\d late\)")
        self.assertRegex(text, r"Timing: F3 rise at word 12\.\d, expected 12 \(0\.\d late\)")
        self.assertRegex(text, r"Timing: PWRA rise at word 12\.\d, its F3 trigger is at 12 \(0\.\d late\)")
        for line in ("DCLK", "S1", "S2", "S3", "S4", "S5", "F5", "PWRB"):
            self.assertNotIn("Timing: %s" % line, text)

    def test_capture_ending_right_after_a_column(self):
        # 1 us after the last column's idle words: its last packet is still finished and checked.
        lines = self.decode(c_wave("color_b_late", 6, "all"), STOCK, vcd_args={"tail": 1e-6}, template="color_b_late",
                            pulse=6)
        text = "\n".join(lines)
        self.assertEqual(sum("Packet 13" in x for x in lines), 3, text)
        self.assertNotIn("Timing", text)

    def test_edges_after_a_column(self):
        # A pulse after the first column's last packet, well before the next column.
        start = 20e-6 + len(c_wave("color_b_late", 6, "all")) * STOCK + 5e-6
        lines = self.decode(c_wave("color_b_late", 6, "all"), STOCK,
                            vcd_args={"glitches": (("S1", start, start + 1e-6),)}, template="color_b_late", pulse=6)
        self.assertIn("Timing: 2 edge(s) outside packets", "\n".join(lines))

    def test_back_to_back_columns(self):
        # Columns 40 words apart: new columns, not a 15th packet. An extra packet at the usual spacing is.
        words = c_wave("color_b_late", 6, "all")
        lines = self.decode(words, STOCK, vcd_args={"col_period": (len(words) + 40) * STOCK}, template="color_b_late",
                            pulse=6)
        text = "\n".join(lines)
        self.assertEqual(sum("Packet 13" in x for x in lines), 3, text)
        self.assertNotIn("Timing", text)
        packet = len(words) // 14
        lines = self.decode(words + words[:packet], STOCK, template="color_b_late", pulse=6)
        self.assertIn("Timing: more than 14 packets in a column", "\n".join(lines))

    def test_missing_dclk_pulse_in_the_last_packet(self):
        # The DCLK pulse at words 6-7 of packet 13 is missing, and the capture ends 1 us after the column: the
        # packet is still finished, annotated and flagged.
        words = c_wave("color_b_late", 6, "all")
        packet = len(words) // 14
        for w in (13 * packet + 6, 13 * packet + 7):
            words[w] &= ~(1 << la_check.REF.BUS_BITS["DCLK"])
        lines = self.decode(words, STOCK, vcd_args={"tail": 1e-6}, template="color_b_late", pulse=6)
        text = "\n".join(lines)
        self.assertEqual(sum("Packet 13" in x for x in lines), 3, text)
        self.assertEqual(sum("DCLK: 3 pulse(s) in a packet, color_b_late has 4" in x for x in lines), 3, text)

    def test_short_column_at_the_end_of_the_capture(self):
        # Every column stops after 9 packets; the capture ends 4 us after the last one, just past the time the
        # 10th packet was due.
        words = c_wave("color_b_late", 6, "all")
        short = words[:9 * (len(words) // 14)]
        lines = self.decode(short, STOCK, vcd_args={"tail": 4e-6}, template="color_b_late", pulse=6)
        self.assertEqual(sum("column with 9 packets" in x for x in lines), 3, "\n".join(lines))

    def test_busy_floating_pin(self):
        # S5 glitching every 2 us through the whole capture: packets and (short) columns still finish.
        words = c_wave("color_b_late", 6, "all")
        short = words[:9 * (len(words) // 14)]
        glitches = tuple(("S5", 1e-6 + k * 2e-6, 1e-6 + k * 2e-6 + 50e-9) for k in range(600))
        lines = self.decode(short, STOCK, vcd_args={"glitches": glitches, "tail": 4e-6}, template="color_b_late",
                            pulse=6)
        self.assertEqual(sum("Packet 8" in x for x in lines), 3, "\n".join(lines[:40]))
        self.assertEqual(sum("column with 9 packets" in x for x in lines), 3)

    def test_data_line_stuck_high(self):
        lines = self.decode(c_wave("color_b_late", 6, "all"), STOCK, vcd_args={"stuck_high": ("D1",)},
                            template="color_b_late", pulse=6)
        self.assertIn("Timing: D1 HIGH outside the data bits", "\n".join(lines))

    def test_fire_line_stuck_high(self):
        for line in ("F3", "PWRA"):
            lines = self.decode(c_wave("color_b_late", 6, "all"), STOCK, vcd_args={"stuck_high": (line,)},
                                template="color_b_late", pulse=6)
            self.assertIn("Timing: %s HIGH for the whole packet" % line, "\n".join(lines))

    def test_lightly_loaded_fire_output(self):
        # Each PWRB pulse runs on 30 us: into the next ones, the whole column long.
        lines = self.decode(c_wave("color_b_late", 6, "all"), STOCK, vcd_args={"slow_fall": {"PWRB": 30e-6}},
                            template="color_b_late", pulse=6)
        text = "\n".join(lines)
        # Reported once per held pulse (one per column), when it passes the window.
        self.assertEqual(sum("Timing: PWRB pulse still HIGH after 10 us, longer than the 10 us window" in x
                             for x in lines), 3, text)
        self.assertNotIn("Timing: PWRA", text)

    def test_last_output_pulse_never_falls(self):
        # The final packet's PWRB rises on time and stays HIGH to the end of the capture, 20 us later.
        lines = self.decode(c_wave("color_b_late", 6, "all"), STOCK,
                            vcd_args={"no_last_fall": ("PWRB",), "tail": 20e-6}, template="color_b_late", pulse=6)
        text = "\n".join(lines)
        self.assertEqual(sum("Timing: PWRB pulse still HIGH after 10 us" in x for x in lines), 1, text)
        self.assertNotIn("Timing: PWRA", text)

    def test_missing_output_pulse(self):
        # F3 fires in packet 3 of every column, but PWRA doesn't follow.
        lines = self.decode(c_wave("color_b_late", 6, "all"), STOCK, vcd_args={"skip_output": {"PWRA": (3,)}},
                            template="color_b_late", pulse=6)
        text = "\n".join(lines)
        self.assertEqual(sum("Timing: no PWRA pulse for this packet's F3 trigger" in x for x in lines), 3, text)
        self.assertNotIn("Timing: no PWRB", text)

    def test_missing_output_pulse_at_the_cable(self):
        # No F3/F5 on the analyzer: the nozzle data says packet 3 fires, and PWRB pulses, so PWRA is missing.
        cable = tuple(s for s in VCD_LINES if s not in ("F3", "F5"))
        lines = self.decode(c_wave("color_b_late", 6, "all"), STOCK, vcd_args={"skip_output": {"PWRA": (3,)}},
                            lines=cable, template="color_b_late", pulse=6)
        text = "\n".join(lines)
        self.assertEqual(sum("Timing: no PWRA pulse, though nozzle bits 0-3 fire (C FF M FF Y FF)" in x
                             for x in lines), 3, text)
        self.assertNotIn("Timing: no PWRB", text)
        # A capture without live ink: nozzle data but no fire pulses at all, and nothing to flag.
        lines = self.decode(c_wave("color_b_late", 6, "all", fire=False), STOCK, lines=cable, template="color_b_late",
                            pulse=6)
        self.assertNotIn("Timing", "\n".join(lines))
        # Unless live ink is declared on.
        lines = self.decode(c_wave("color_b_late", 6, "all", fire=False), STOCK, lines=cable, template="color_b_late",
                            pulse=6, fire="on")
        self.assertEqual(sum("Timing: no PWRA pulse" in x for x in lines), 42)

    def test_both_outputs_held_from_the_start(self):
        # Both HIGH from the first sample and never falling: each is reported, not just the first.
        lines = self.decode(c_wave("color_b_late", 6, "all"), STOCK, vcd_args={"stuck_high": ("PWRA", "PWRB")},
                            template="color_b_late", pulse=6)
        for name in ("PWRA", "PWRB"):
            self.assertEqual(sum("Timing: %s pulse still HIGH after 10 us" % name in x for x in lines), 1, name)

    def test_output_pulse_without_its_trigger(self):
        # Packet 3's nozzle bits 0-3 don't fire, so F3 stays LOW there, but PWRA pulses anyway (and twice in
        # packet 5).
        noz = ["ff"] * 42
        for j in (3, 17, 31):
            noz[j] = "f0"
        words = c_wave("color_b_late", 6, "".join(noz))
        packet = len(words) // 14
        # After packet 5's own PWRA pulse (at most 5.1 us from word 13) and before the packet ends.
        start = 20e-6 + (5 * packet + 29.3) * STOCK
        vcd = {"output_words": c_wave("color_b_late", 6, "all"), "glitches": (("PWRA", start, start + 0.3e-6),)}
        lines = self.decode(words, STOCK, vcd_args=vcd, template="color_b_late", pulse=6)
        text = "\n".join(lines)
        self.assertEqual(sum("Timing: PWRA pulse without a F3 trigger in this packet" in x for x in lines), 3, text)
        self.assertEqual(sum("Timing: 2 PWRA rises in a packet, expected one" in x for x in lines), 1, text)
        # The same at the cable, judged by the nozzle data.
        cable = tuple(s for s in VCD_LINES if s not in ("F3", "F5"))
        lines = self.decode(words, STOCK, vcd_args=vcd, lines=cable, template="color_b_late", pulse=6)
        self.assertEqual(sum("Timing: PWRA pulse, though nozzle bits 0-3 don't fire (C F0 M F0 Y F0)" in x
                             for x in lines), 3, "\n".join(lines))

    def test_trigger_missing_while_nozzles_fire(self):
        # F3 (and so PWRA) never fires in packet 3, though its nozzle bits do; F5/PWRB work.
        words = c_wave("color_b_late", 6, "all")
        packet = len(words) // 14
        for w in range(3 * packet, 4 * packet):
            words[w] &= ~(1 << la_check.REF.BUS_BITS["F3"])
        lines = self.decode(words, STOCK, template="color_b_late", pulse=6)
        text = "\n".join(lines)
        self.assertEqual(sum("Timing: no F3 pulse, though nozzle bits 0-3 fire (C FF M FF Y FF)" in x
                             for x in lines), 3, text)
        self.assertNotIn("Timing: no F5", text)
        # Without live ink there's nothing to flag.
        lines = self.decode(c_wave("color_b_late", 6, "all", fire=False), STOCK, template="color_b_late", pulse=6)
        self.assertNotIn("Timing", "\n".join(lines))

    def test_fire_pulses_while_live_ink_is_off(self):
        # Live ink declared off, no data lines on the analyzer: any fire pulse is wrong.
        for lines_on, name in ((("DCLK", "F3"), "F3"), (("DCLK", "PWRA"), "PWRA")):
            lines = self.decode(c_wave("color_b_late", 6, "all"), STOCK, lines=lines_on, template="color_b_late",
                                pulse=6, fire="off")
            self.assertEqual(sum("Timing: %s pulse while live ink is off" % name in x for x in lines), 42,
                             "\n".join(lines[:30]))

    def test_flags_long_pulses(self):
        lines = self.decode(c_wave("color_b_late", 9, "all"), STOCK, template="color_b_late", pulse=9)
        text = "\n".join(lines)
        self.assertRegex(text, r"F3 3\.[12]\d us \(9\.0 words\)")
        self.assertIn("over the 2.9 us limit", text)
        # The limit is on the triggers; the outputs' 4-5 us pulses are within their window.
        self.assertFalse([x for x in lines if "Timing: PWR" in x], text)


if __name__ == "__main__":
    args = sys.argv[1:]
    if "--la-ref" in args:
        i = args.index("--la-ref")
        LA_REF = os.path.abspath(args[i + 1])
        del args[i:i + 2]
    if not os.path.isfile(LA_REF):
        sys.exit("give --la-ref <path to la_ref> (build it with the host tests, firmware/test/host)")
    unittest.main(argv=[sys.argv[0]] + args)
