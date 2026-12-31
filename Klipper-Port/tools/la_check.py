#!/usr/bin/env python3
"""Checks a logic-analyzer capture of the PolyDye cartridge bus against the waveform the firmware sends.

Export the capture from ATK-Logic, DSView or PulseView as CSV (a time column plus one column per channel; rows
for every sample or only where something changes), and say which analyzer channel is which signal in a map file,
YAML or JSON:

    # analyzer channel: signal
    0: DCLK
    1: S1
    5: GND
    7: unknown:J21      # a breakout pin that isn't identified yet

Signals: D1 D2 D3 CSYNC S1-S5 DCLK, the fire triggers F3 and F5 (at the daughter board's header), the fire outputs
PWRA and PWRB (at the cartridge cable), GND, ignore, or unknown:<label>. Channels left out of the map, or run
without --map, count as unknown.

The bus lines, F3 and F5 included, are compared word by word. PWRA and PWRB are the daughter board's fire stage:
each F3/F5 trigger switches the high rail onto them, but the pulse lasts as long as the pulse limiter and the load
let it (about 4-5 us into 260 Ohm). So they're checked for one pulse per trigger, rising with it, and no pulse
longer than --fire-window. Unloaded or lightly loaded they stay high; load them with about 260 Ohm to GND.

The report gives the bus word period; each line's activity; the packet and column structure from DCLK and CSYNC;
the fire pulses; and whether each mapped line carries the words the firmware sends for the template, fire pulse
and pattern, with the first mismatch per line. Template, pulse, pattern and fire are detected unless given.
Every channel is also matched against every signal, which names the unknown ones and catches swapped labels.

    python tools/la_check.py capture.csv --map channels.yaml [--template color_b_late] [--pulse 6]

Exit status: 0 if every mapped line matches and no channel looks mislabelled, 1 if not, 2 for unusable input.
"""

import argparse
import codecs
import importlib.util
import json
import math
import os
import re
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
REF_PATH = os.path.join(HERE, "sigrok-decoder", "polydye", "reference.py")


def _load_reference(path):
    spec = importlib.util.spec_from_file_location("polydye_reference", path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


# Generated from the firmware's own code by firmware/test/host/la_ref.c.
REF = _load_reference(REF_PATH)

SIGNALS = ("DCLK", "S1", "S2", "S3", "S4", "S5", "CSYNC", "D1", "D2", "D3", "F3", "F5")
FIRE_LINES = ("F3", "F5")
# The fire stage's outputs and the trigger each one follows.
OUTPUTS = {"PWRA": "F3", "PWRB": "F5"}
LOAD_HINT = "load each fire output with about 260 Ohm to GND (1 kOhm still looks stuck high)"
# Most likely first: wins ties between candidates the capture can't tell apart.
TEMPLATE_ORDER = ("color_b_late", "black_b", "black_a")
PULSES = tuple(range(REF.PULSE_MIN, REF.PULSE_MAX + 1))
PATTERNS = ("all",)
# Word periods the period search considers: 2-5 MHz.
PERIOD_MIN, PERIOD_MAX = 200e-9, 500e-9
# Expected-word window margin around a column, and the alignment offsets tried (expected word of captured word 0).
MARGIN = 4
OFFSETS = range(-2, 11)
KMIN = -16
# Words between DCLK pulses that start a new packet (8 idle words separate packets; inside one, DCLK pulses are 2
# words apart).
PACKET_GAP = 6
# Board-measured bus rate (its self-test), for the report.
MEASURED_HZ = {"stock": 2.82e6}


class InputError(Exception):
    pass


# ---- the firmware's waveform ------------------------------------------------------------------------------------

def generate_waveform(tpl, noz, fire=True):
    """One column's bus words: a Python twin of printcart_generate_waveform() (from Sprite_tm's printercart_simple,
    Beer-ware; see firmware/components/printcart/printcart_genwaveform.c). The tests check it word for word
    against the C code. fire=False clears F3/F5 as a run without live ink does."""
    bits = REF.BUS_BITS
    data = [1 << bits["D1"], 1 << bits["D2"], 1 << bits["D3"]]
    csync, f3, f5 = 1 << bits["CSYNC"], 1 << bits["F3"], 1 << bits["F5"]
    empty = not any(noz)
    out = []
    for j in range(REF.PACKETS):
        d = (noz[j], noz[14 + j], noz[28 + j])
        mask = 0xFFFF & ~(csync | data[0] | data[1] | data[2] | REF.TP_CSYNC_NORM | REF.TP_CSYNC_LAST)
        power = d[0] | d[1] | d[2]
        if not power & 0x0F:
            mask &= ~f3
        if not power & 0xF0:
            mask &= ~f5
        sel = REF.TP_CSYNC_LAST if j == REF.PACKETS - 1 else REF.TP_CSYNC_NORM
        bit = 0
        prev = 0
        for v in tpl:
            if empty:
                out.append(0)
                continue
            toggle = v & REF.TP_TOGGLE
            if toggle != prev:
                bit = 1 if not bit else (bit << 1) & 0xFF
                prev = toggle
            w = v & mask
            if toggle:
                for k in range(3):
                    if not d[k] & bit:
                        w |= data[k]
            if v & sel:
                w |= csync
            out.append(w)
        out.extend([0] * REF.IDLE_WORDS)
    if not fire:
        out = [w & ~(f3 | f5) for w in out]
    return out


def expected_words(template, pulse, pattern, fire):
    cart = "black" if template in REF.BLACK_TEMPLATES else "color"
    return generate_waveform(REF.TEMPLATES[template][pulse], REF.PATTERNS[pattern][cart], fire)


def line_bits(words):
    w = np.asarray(words, dtype=np.int64)
    return np.array([(w >> REF.BUS_BITS[s]) & 1 for s in SIGNALS], dtype=np.int8)


# ---- input ------------------------------------------------------------------------------------------------------

TIME_UNITS = {"s": 1.0, "ms": 1e-3, "us": 1e-6, "µs": 1e-6, "ns": 1e-9, "ps": 1e-12}
RATE_PREFIX = {"": 1.0, "k": 1e3, "K": 1e3, "M": 1e6, "G": 1e9}


def _decode(raw):
    for bom, enc in ((codecs.BOM_UTF8, "utf-8-sig"), (codecs.BOM_UTF16_LE, "utf-16"),
                     (codecs.BOM_UTF16_BE, "utf-16")):
        if raw.startswith(bom):
            return raw.decode(enc)
    try:
        return raw.decode("utf-8")
    except UnicodeDecodeError:
        return raw.decode("latin-1")


def _is_number(s):
    try:
        float(s)
        return True
    except ValueError:
        return False


class Capture:
    """Rows where any channel changes: times t (s), levels v[row, channel]; end of the capture (s) if known."""

    def __init__(self, names, t, v, rate, end=None):
        self.names, self.t, self.v, self.rate, self.end = names, t, v, rate, end


def read_csv(path, rate=None):
    with open(path, "rb") as f:
        text = _decode(f.read())
    header, rows, comment_rate, count = None, [], None, None
    for line in text.splitlines():
        s = line.strip()
        if not s:
            continue
        if s[0] in ";#" or s.startswith("//"):
            m = re.search(r"sample\s*rate\s*[:=]\s*([\d.]+)\s*([kKMG]?)\s*Hz", s, re.I)
            if m:
                comment_rate = float(m.group(1)) * RATE_PREFIX[m.group(2)]
            m = re.search(r"sample\s*count\s*[:=]\s*([\d.]+)\s*([kKMG]?)\b", s, re.I)
            if m:
                # DSView may round (1 M for 1048576 samples): this is a lower bound.
                count = float(m.group(1)) * RATE_PREFIX[m.group(2)]
            continue
        if header is None:
            fields = [x.strip().strip('"') for x in s.split(",")]
            if all(_is_number(x) for x in fields if x):
                raise InputError("%s: no header line (expected something like 'Time(s), 0, 1, ...')" % path)
            header = fields
            continue
        rows.append(s.rstrip(","))
    if header is None or not rows:
        raise InputError("%s: no samples" % path)
    while header and not header[-1]:
        header.pop()
    try:
        data = np.loadtxt(rows, delimiter=",", ndmin=2, dtype=float)
    except ValueError as e:
        raise InputError("%s: unreadable sample row (%s)" % (path, e))
    if data.shape[1] != len(header):
        raise InputError("%s: %d columns in the header but %d in the rows" % (path, len(header), data.shape[1]))
    rate = rate or comment_rate
    tcol = next((i for i, h in enumerate(header) if re.search(r"time", h, re.I)), None)
    scol = None if tcol is not None else next(
        (i for i, h in enumerate(header) if re.search(r"sample|index", h, re.I)), None)
    if tcol is not None:
        m = re.search(r"[(\[]\s*([^)\]\s]+)\s*[)\]]", header[tcol])
        name = m.group(1) if m else "s"
        unit = TIME_UNITS.get(name, TIME_UNITS.get(name.lower()))
        if unit is None:
            raise InputError("%s: unknown time unit in %r" % (path, header[tcol]))
        t = data[:, tcol] * unit
    else:
        if not rate:
            raise InputError("%s: no time column and no sample rate; give --rate" % path)
        t = (data[:, scol] if scol is not None else np.arange(len(data))) / rate
    cols = [i for i in range(len(header)) if i not in (tcol, scol)]
    names = [header[i] or str(k) for k, i in enumerate(cols)]
    v = (data[:, cols] > 0.5).astype(np.int8)
    order = np.argsort(t, kind="stable")
    t, v = t[order], v[order]
    end = None
    if rate and len(t) > 1 and abs((t[-1] - t[0]) * rate - (len(t) - 1)) < 1.5:
        end = float(t[-1])  # a row for every sample
    elif rate and count:
        end = float(t[0] + count / rate)
    keep = np.ones(len(t), dtype=bool)
    keep[1:] = np.any(v[1:] != v[:-1], axis=1)
    return Capture(names, t[keep], v[keep], rate, end)


def parse_label(value):
    u = value.strip()
    if u.lower().startswith("unknown"):
        return "unknown", u.split(":", 1)[1].strip() if ":" in u else ""
    up = u.upper()
    if up in SIGNALS:
        return "signal", up
    if up in OUTPUTS:
        return "output", up
    if up == "GND":
        return "gnd", "GND"
    if up in ("IGNORE", "NC", "-"):
        return "ignore", ""
    raise InputError("map: unknown signal %r (use D1-D3, CSYNC, S1-S5, DCLK, F3, F5, PWRA, PWRB, GND, ignore or "
                     "unknown:<label>)" % value)


def read_map(path):
    with open(path, "rb") as f:
        text = _decode(f.read()).strip()
    if text.startswith("{"):
        try:
            return {str(k).strip(): str(v).strip() for k, v in json.loads(text).items()}
        except ValueError as e:
            raise InputError("%s: %s" % (path, e))
    out = {}
    for n, line in enumerate(text.splitlines(), 1):
        line = line.split("#", 1)[0].strip()
        if line.startswith("- "):
            line = line[2:].strip()
        if not line:
            continue
        if ":" not in line:
            raise InputError("%s:%d: expected 'channel: signal'" % (path, n))
        key, value = line.split(":", 1)
        out[key.strip().strip("'\"")] = value.strip().strip("'\"")
    return out


def match_channel(key, names):
    if key in names:
        return names.index(key)
    low = [n.lower() for n in names]
    if key.lower() in low:
        return low.index(key.lower())
    m = re.fullmatch(r"(?:ch|channel|d)?\s*(\d+)", key.lower())
    if m:
        hits = [i for i, n in enumerate(low) if re.fullmatch(r"(?:ch|channel|d)?\s*0*%s" % int(m.group(1)), n)]
        if len(hits) == 1:
            return hits[0]
    raise InputError("map: channel %r is not in the capture (channels: %s)" % (key, ", ".join(names)))


# ---- edges, word period, columns --------------------------------------------------------------------------------

class Channel:
    def __init__(self, cap, idx, kind, label):
        self.name = cap.names[idx]
        self.kind, self.label = kind, label
        self.lv = cap.v[:, idx]
        pos = np.nonzero(np.diff(self.lv))[0] + 1
        self.edge_t = cap.t[pos]
        self.edge_rise = self.lv[pos] == 1
        self.initial = int(self.lv[0])
        self.clocked = False

    @property
    def signal(self):
        return self.label if self.kind == "signal" else None

    @property
    def output(self):
        return self.label if self.kind == "output" else None

    def levels(self):
        return sorted(int(x) for x in np.unique(self.lv))

    def level_at(self, cap_t, times):
        i = np.searchsorted(cap_t, times, side="right") - 1
        return np.where(i < 0, self.initial, self.lv[np.clip(i, 0, None)]).astype(np.int8)


def split_runs(t, gap):
    if not len(t):
        return []
    return np.split(t, np.nonzero(np.diff(t) > gap)[0] + 1)


def _word_counts(g, period):
    return np.concatenate([[0.0], np.cumsum(np.rint(np.diff(g) / period))])


def _group_rms(g, period):
    if len(g) < 2:
        return 0.0
    k = _word_counts(g, period)
    resid = (g - g.mean()) - period * (k - k.mean())
    return float(np.sqrt(np.mean(resid * resid)) / period)


def _grid_error(r):
    """How far spacings r (in words) are from whole words. Edges of one direction on the bus are at least two words
    apart, so spacings under half a word (noise, ringing) count as the worst case."""
    return np.where(r < 0.5, 0.5, np.abs(r - np.rint(r)))


def _on_grid(g, period):
    """Edges a whole number of words apart, both locally (each spacing) and over the whole group."""
    if len(g) < 2:
        return True
    return float(np.mean(_grid_error(np.diff(g) / period))) < 0.1 and _group_rms(g, period) < 0.15


def fit_period(groups, owners):
    """Bus word period from edge groups (one channel, one direction, one burst): every difference between edges in a
    group is a whole number of words. Each channel gets the same weight, so a floating pin's random edges can't
    outvote the bus. Returns (period, per-group 'on the word grid' flags) or (None, [])."""
    per_channel = {}
    for g, ci in zip(groups, owners):
        if len(g) > 1:
            d = np.diff(g)
            per_channel.setdefault(ci, []).append(d[d < 48 * PERIOD_MAX])
    diffs = []
    for parts in per_channel.values():
        d = np.concatenate(parts)
        if len(d) > 400:
            d = d[np.linspace(0, len(d) - 1, 400).astype(int)]
        if len(d):
            diffs.append(d)
    if not diffs or sum(len(d) for d in diffs) < 4:
        return None, []
    periods = np.arange(PERIOD_MIN, PERIOD_MAX, 0.05e-9)
    scores = np.empty((len(diffs), len(periods)))
    for c, d in enumerate(diffs):
        for i in range(0, len(periods), 500):
            scores[c, i:i + 500] = np.mean(_grid_error(d[None, :] / periods[i:i + 500, None]), axis=1)
    best = int(np.argmin(scores.mean(axis=0)))
    if scores[:, best].min() > 0.1:
        return None, []
    period = periods[best]
    # Only groups already on the coarse grid go into the fit, so a floating pin's edges can't pull it away.
    flags = [_on_grid(g, period) for g in groups]
    for _ in range(4):
        num = den = 0.0
        for g, ok in zip(groups, flags):
            if len(g) < 2 or not ok:
                continue
            k = _word_counts(g, period)
            dk = k - k.mean()
            num += float((dk * (g - g.mean())).sum())
            den += float((dk * dk).sum())
        if den == 0:
            break
        period = num / den
        flags = [_on_grid(g, period) for g in groups]
    return period, flags


class Burst:
    """One column: a run of bus activity, with its word grid."""

    def __init__(self, start, end):
        self.start, self.end = start, end
        self.base = start      # start of word 0 (the word of the first edge)
        self.words = 0         # words from word 0 to the last edge
        self.bits = None       # bits[channel][k - KMIN]
        self.offset = 0        # expected word index of captured word 0
        self.complete = True
        self.edges = 0


def find_bursts(channels, gap):
    times = [c.edge_t for c in channels if c.clocked and len(c.edge_t)]
    if not times:
        return []
    t = np.sort(np.concatenate(times))
    cuts = np.nonzero(np.diff(t) > gap)[0]
    starts = np.r_[t[0], t[cuts + 1]]
    ends = np.r_[t[cuts], t[-1]]
    return [Burst(s, e) for s, e in zip(starts, ends)]


def _edges_in(channels, burst):
    return sum(int(((c.edge_t >= burst.start) & (c.edge_t <= burst.end)).sum()) for c in channels if c.clocked)


def burst_grid(burst, channels, period, cap_t, kmax):
    """Places the word grid on a burst: each line's delay through the level shifters is the mean phase of its edges,
    the grid origin goes just before the earliest one, and each line is sampled halfway between its rising and
    falling delays plus half a word, which stays inside the word as long as the two delays differ by less than a
    word."""
    phases = {}
    for ci, ch in enumerate(channels):
        if not ch.clocked:
            continue
        inside = (ch.edge_t >= burst.start) & (ch.edge_t <= burst.end)
        burst.edges += int(inside.sum())
        for rise in (True, False):
            t = ch.edge_t[inside & (ch.edge_rise == rise)]
            if not len(t):
                continue
            ang = 2 * np.pi * (((t - burst.start) / period) % 1.0)
            c, s = np.cos(ang).mean(), np.sin(ang).mean()
            if np.hypot(c, s) < 0.9:
                continue  # not on the word grid: a slow edge (an unloaded fire line) or noise
            phases[(ci, rise)] = (np.arctan2(s, c) / (2 * np.pi)) % 1.0
    origin = 0.0
    if phases:
        p = np.sort(np.array(list(phases.values())))
        gaps = np.diff(np.r_[p, p[0] + 1.0])
        origin = (p[(int(np.argmax(gaps)) + 1) % len(p)] - 0.05) % 1.0
    delay = {key: (ph - origin) % 1.0 for key, ph in phases.items()}
    fallback = float(np.median(list(delay.values()))) if delay else 0.0
    # Sampling point of each line within a word, from the grid origin.
    offsets = []
    for ci in range(len(channels)):
        d = [delay[(ci, r)] for r in (True, False) if (ci, r) in delay]
        offsets.append((sum(d) / len(d) if d else fallback) + 0.5)
    burst.base = burst.start - ((-origin) % 1.0) * period
    burst.words = int((burst.end - burst.base) / period) + 1
    k = np.arange(KMIN, kmax)
    burst.bits = np.array([ch.level_at(cap_t, burst.base + (k + off) * period)
                           for ch, off in zip(channels, offsets)])


# ---- matching ---------------------------------------------------------------------------------------------------

def window(burst, offset, length):
    """Captured bits for expected words -MARGIN .. length+MARGIN-1 with captured word 0 at expected word offset."""
    a = -MARGIN - offset - KMIN
    return burst.bits[:, a:a + length + 2 * MARGIN]


def padded(exp):
    return np.pad(exp, ((0, 0), (MARGIN, MARGIN)))


def mcc_matrix(cap, exp):
    """Matthews correlation of every captured channel (rows of cap) with every expected line (rows of exp); NaN where
    either side is constant."""
    n = cap.shape[1]
    c = cap.astype(np.float64)
    e = exp.astype(np.float64)
    sc, se = c.sum(1), e.sum(1)
    num = n * (c @ e.T) - np.outer(sc, se)
    den = np.sqrt(np.outer(sc * (n - sc), se * (n - se)))
    with np.errstate(divide="ignore", invalid="ignore"):
        return np.where(den > 0, num / den, np.nan)


def line_score(cap_row, exp_row, mcc):
    if exp_row.min() != exp_row.max():
        return 0.0 if np.isnan(mcc) else float(mcc)
    return float(max(-1.0, 1.0 - 10.0 * np.mean(cap_row != exp_row)))


def score_window(cap, exp, mapped, unknown):
    m = mcc_matrix(cap, exp)
    total = 0.0
    for ci, si in mapped:
        total += line_score(cap[ci], exp[si], m[ci, si])
    for ci in unknown:
        row = m[ci]
        if not np.all(np.isnan(row)):
            total += float(np.nanmax(row))
    return total


def best_offset(burst, exp, mapped, unknown):
    best = None
    for off in OFFSETS:
        s = score_window(window(burst, off, exp.shape[1] - 2 * MARGIN), exp, mapped, unknown)
        if best is None or s > best[0] + 1e-9:
            best = (s, off)
    return best


def output_rise_words(ch, b, period, offset):
    """Expected-word positions of a fire output's rises in column b, with captured word 0 at expected word offset."""
    m = (ch.edge_t >= b.start - period) & (ch.edge_t <= b.end + period) & ch.edge_rise
    return np.rint((ch.edge_t[m] - b.base) / period + offset).astype(int).tolist()


def trigger_rise_words(exp, trigger):
    return [s - MARGIN for s, _ in runs(exp[SIGNALS.index(trigger)])]


def column_span(exp):
    active = np.nonzero(exp.any(axis=0))[0]
    return int(active[-1] - active[0] + 1) if len(active) else 0


# ---- reports ----------------------------------------------------------------------------------------------------

def runs(bits):
    """(start, length) of each run of 1s."""
    b = np.r_[0, np.asarray(bits, dtype=np.int8), 0]
    d = np.diff(b)
    starts, ends = np.nonzero(d == 1)[0], np.nonzero(d == -1)[0]
    return list(zip(starts.tolist(), (ends - starts).tolist()))


def packet_structure(dclk, csync):
    """Packets from DCLK pulse groups, with DCLK and CSYNC pulses per packet."""
    pulses = runs(dclk)
    packets = []
    for start, length in pulses:
        if packets and start - packets[-1]["end"] < PACKET_GAP:
            packets[-1]["dclk"].append(length)
            packets[-1]["end"] = start + length
        else:
            packets.append({"start": start, "end": start + length, "dclk": [length], "csync": []})
    outside = 0
    if csync is not None:
        for start, length in runs(csync):
            for j, p in enumerate(packets):
                nxt = packets[j + 1]["start"] - 4 if j + 1 < len(packets) else float("inf")
                if p["start"] - 4 <= start < nxt:
                    p["csync"].append(length)
                    break
            else:
                outside += 1
    return {"packets": len(packets), "dclk": [p["dclk"] for p in packets],
            "csync": [p["csync"] for p in packets] if csync is not None else None, "csync_outside": outside}


def describe_structure(s):
    if not s["packets"]:
        return "no DCLK pulses"
    counts = sorted(set(len(d) for d in s["dclk"]))
    widths = sorted(set(w for d in s["dclk"] for w in d))
    text = "%d packets, DCLK %s pulse(s) of %s word(s) per packet" % (
        s["packets"], "/".join(map(str, counts)), "/".join(map(str, widths)))
    if s["csync"] is not None:
        per = [len(c) for c in s["csync"]]
        last = per[-1] if per else 0
        body = sorted(set(per[:-1]))
        text += ", CSYNC %s pulse(s) per packet and %d in the last" % ("/".join(map(str, body)) or "0", last)
        if s["csync_outside"]:
            text += " (+%d outside packets)" % s["csync_outside"]
    return text


def fire_pulses(ch, bursts, cap_end):
    """Rising-to-falling pulses of a fire line in each complete column (falls may come after the column's last
    clocked edge if the line discharges slowly)."""
    per_column, widths = [], []
    for i, b in enumerate(bursts):
        if not b.complete:
            continue
        stop = bursts[i + 1].start if i + 1 < len(bursts) else cap_end + 1.0
        m = (ch.edge_t >= b.start - 1e-6) & (ch.edge_t < stop)
        t, rise = ch.edge_t[m], ch.edge_rise[m]
        n = 0
        for j in np.nonzero(rise)[0]:
            if j + 1 < len(t) and not rise[j + 1]:
                widths.append(float(t[j + 1] - t[j]))
                n += 1
        per_column.append(n)
    return per_column, widths


def signature(ch, bursts, period):
    """A few numbers describing a line's activity, for lines that match nothing."""
    cols = [b for b in bursts if b.complete]
    if not cols or not len(ch.edge_t):
        return ""
    n = []
    widths = []
    for b in cols:
        m = (ch.edge_t >= b.start) & (ch.edge_t <= b.end)
        r = ch.edge_t[m & ch.edge_rise]
        f = ch.edge_t[m & ~ch.edge_rise]
        n.append(len(r))
        if len(r) and len(f):
            k = np.searchsorted(f, r)
            ok = k < len(f)
            widths.extend(((f[k[ok]] - r[ok]) / period).tolist())
    w = np.round(widths).astype(int)
    common = int(np.bincount(w).argmax()) if len(w) and w.min() >= 0 else None
    return "%.0f pulses per column%s" % (np.mean(n), ", mostly %d word(s) wide" % common if common is not None else "")


def analyze(cap, labels, opts):
    channels = [Channel(cap, i, *labels.get(i, ("unknown", cap.names[i]))) for i in range(len(cap.names))]
    result = {"capture": {"channels": len(channels), "rows": int(len(cap.t)),
                          "span_s": float(cap.t[-1] - cap.t[0]) if len(cap.t) > 1 else 0.0,
                          "rate": cap.rate},
              "problems": [], "notes": []}
    problems, notes = result["problems"], result["notes"]
    gap = opts.gap * 1e-6

    groups, owner = [], []
    for ci, ch in enumerate(channels):
        if ch.kind == "ignore":
            continue
        for run in split_runs(ch.edge_t, gap):
            for rise in (True, False):
                g = run[ch.edge_rise[np.searchsorted(ch.edge_t, run)] == rise]
                if len(g):
                    groups.append(g)
                    owner.append(ci)
    period, flags = fit_period(groups, owner)
    lines = []
    result["lines"] = lines
    for ci, ch in enumerate(channels):
        lines.append({"channel": ch.name, "kind": ch.kind, "label": ch.label, "edges": int(len(ch.edge_t)),
                      "levels": ch.levels(), "idle": ch.initial})
    if period is None:
        problems.append("no clocked bus activity: no channel's edges fall on a 2-5 MHz word grid")
        result["ok"] = False
        return result
    on_grid = np.zeros(len(channels))
    total = np.zeros(len(channels))
    for g, ci, ok in zip(groups, owner, flags):
        if len(g) > 1:  # a lone edge says nothing about the grid
            total[ci] += len(g)
            on_grid[ci] += len(g) if ok else 0
    for ci, ch in enumerate(channels):
        # A fire output's falls follow its load, not the bus: it doesn't define the columns or the word grid.
        ch.clocked = ch.kind != "output" and total[ci] > 0 and on_grid[ci] >= 0.5 * total[ci]
    result["period_ns"] = period * 1e9
    result["bus_mhz"] = 1e-6 / period
    nearest = min(REF.CLOCK_HZ, key=lambda k: abs(1.0 / period - MEASURED_HZ[k]))
    result["clock"] = nearest if abs(1.0 / period / MEASURED_HZ[nearest] - 1) < 0.08 else None
    clocks = list(REF.CLOCK_HZ) if opts.clock == "auto" else [opts.clock]
    if result["clock"] not in clocks:
        problems.append("the bus runs at %.3f MHz, not the %s" % (1e-6 / period, " or the ".join(
            "%s clock (%.3f MHz nominal, the board measures about %.2f)" % (k, REF.CLOCK_HZ[k] / 1e6,
                                                                            MEASURED_HZ[k] / 1e6) for k in clocks)))

    bursts = find_bursts(channels, gap)
    # A few edges between columns (a fire line falling slowly, a glitch) aren't a column. At either end of the
    # capture they're the cut-off rest of a column instead.
    def at_boundary(i, b):
        if b.start - float(cap.t[0]) < gap:
            return True
        return cap.end - b.end < gap if cap.end is not None else i + 1 == len(bursts)

    few = [(i, b) for i, b in enumerate(bursts) if _edges_in(channels, b) < 20]
    fragments = [b for i, b in few if at_boundary(i, b)]
    stray = [b for i, b in few if not at_boundary(i, b)]
    bursts = [b for b in bursts if b not in stray and b not in fragments]
    if stray:
        problems.append("%d edge(s) between columns, at %s" % (
            sum(_edges_in(channels, b) for b in stray), ", ".join("%.1f us" % (b.start * 1e6) for b in stray[:5])))
    if not bursts:
        problems.append("no column-sized bursts of activity")
        result["ok"] = False
        return result
    cap_end = cap.end
    for i, b in enumerate(bursts):
        before = b.start - float(cap.t[0]) >= gap
        after = cap_end - b.end >= gap if cap_end is not None else i + 1 < len(bursts)
        b.complete = before and after
        # Without the capture's end, the last column is whole if it's as long as a column.
        b.check_span = before and cap_end is None and i + 1 == len(bursts)
    longest = max(len(expected_words(t, PULSES[-1], "all", True)) for t in TEMPLATE_ORDER)
    kmax = longest + 2 * MARGIN + max(OFFSETS) + 8
    for b in bursts:
        burst_grid(b, channels, period, cap.t, kmax)
    mapped = [(ci, SIGNALS.index(ch.signal)) for ci, ch in enumerate(channels) if ch.signal]
    unknown = [ci for ci, ch in enumerate(channels) if ch.kind == "unknown" and len(ch.edge_t)]
    mapped_outputs = [ch for ch in channels if ch.output]

    def candidate_score(b, exp):
        score, off = best_offset(b, exp, mapped, unknown)
        # A mapped fire output counts when its rises are exactly its trigger's (none if fire is off).
        for ch in mapped_outputs:
            if output_rise_words(ch, b, period, off) == trigger_rise_words(exp, OUTPUTS[ch.output]):
                score += 1.0
        return score

    # Detect template, pulse, pattern and fire on the busiest columns.
    pool = [b for b in bursts if b.complete or b.check_span] or bursts
    most = max(b.edges for b in pool)
    sample = [b for b in pool if b.edges >= 0.9 * most][:3]
    templates = [opts.template] if opts.template != "auto" else list(TEMPLATE_ORDER)
    pulses = [opts.pulse] if opts.pulse != "auto" else list(PULSES)
    patterns = [opts.pattern] if opts.pattern != "auto" else list(PATTERNS)
    fires = {"auto": [True, False], "on": [True], "off": [False]}[opts.fire]
    scored = []
    for tpl in templates:
        for pulse in pulses:
            for pattern in patterns:
                for fire in fires:
                    exp = padded(line_bits(expected_words(tpl, pulse, pattern, fire)))
                    s = sum(candidate_score(b, exp) for b in sample)
                    scored.append((s, tpl, pulse, pattern, fire))
    order = sorted(range(len(scored)), key=lambda i: (-round(scored[i][0], 6), i))
    best = scored[order[0]]
    _, tpl, pulse, pattern, fire = best
    result.update({"template": tpl, "pulse": pulse, "pattern": pattern, "fire": fire,
                   "pulse_us": pulse * period * 1e6})
    result["alternatives"] = [
        {"template": s[1], "pulse": s[2], "pattern": s[3], "fire": s[4]}
        for s in (scored[i] for i in order[1:]) if s[0] >= best[0] - 1e-6][:6]

    words = expected_words(tpl, pulse, pattern, fire)
    length = len(words)
    packet_words = length // REF.PACKETS
    exp = padded(line_bits(words))
    span = column_span(exp[[si for _, si in mapped]] if mapped else exp)
    for b in bursts:
        b.offset = best_offset(b, exp, mapped, unknown)[1]
        if b.check_span:
            b.complete = b.words >= span - 2
    complete = [b for b in bursts if b.complete]
    result["columns"] = {"complete": len(complete), "partial": len(bursts) - len(complete) + len(fragments)}
    if not complete:
        problems.append("no complete column in the capture (each needs %.0f us of idle bus before and after it "
                        "inside the capture)" % opts.gap)
        result["ok"] = False
        return result
    offsets = sorted(set(b.offset for b in complete))
    if len(offsets) > 1:
        notes.append("columns line up at different words (%s): a line may be glitching" % offsets)
    caps = [window(b, b.offset, length) for b in complete]
    for ci, ch in enumerate(channels):
        lines[ci]["clocked"] = bool(ch.clocked)
        lines[ci]["pulses_per_column"] = float(np.mean([len(runs(c[ci])) for c in caps]))

    # Identify every channel by matching it against every signal.
    cap_all = np.concatenate(caps, axis=1)
    exp_all = np.concatenate([exp] * len(caps), axis=1)
    mcc = mcc_matrix(cap_all, exp_all)
    constant_exp = [SIGNALS[i] for i in range(len(SIGNALS)) if exp[i].min() == exp[i].max()]

    def label_matches(ci, si):
        ch = channels[ci]
        return ch.signal == SIGNALS[si] or OUTPUTS.get(ch.output) == SIGNALS[si]

    # Strongest match first. On a tie (a crosstalk copy on an undriven pin matches as well as the line itself), the
    # channel already labelled with that signal keeps it, then the lower channel number.
    cands = sorted(((abs(mcc[ci, si]), ci, si) for ci in range(len(channels)) for si in range(len(SIGNALS))
                    if not np.isnan(mcc[ci, si]) and channels[ci].kind != "ignore" and abs(mcc[ci, si]) >= 0.9),
                   key=lambda c: (-round(c[0], 2), not label_matches(c[1], c[2]), c[1]))
    holder, ident = {}, {}
    for score, ci, si in cands:
        if ci not in ident and si not in holder:
            ident[ci] = (si, score, mcc[ci, si] < 0, None)
            holder[si] = ci
    # A channel whose matches are all taken carries a copy of a signal found on another channel (the last field).
    for score, ci, si in cands:
        if ci not in ident:
            ident[ci] = (si, score, mcc[ci, si] < 0, holder[si])

    # Unknown channels whose rises come with every F3 or F5 trigger: the fire stage's PWRA/PWRB outputs.
    trigger_rises = {f: trigger_rise_words(exp, f) for f in FIRE_LINES}

    def rise_words(ch, b):
        return output_rise_words(ch, b, period, b.offset)

    out_ident = {}
    taken_out = {ch.output for ch in channels if ch.output}
    for ci, ch in enumerate(channels):
        if ch.kind != "unknown" or ci in ident or cap_all[ci].min() == cap_all[ci].max():
            continue
        for name, trigger in OUTPUTS.items():
            want = trigger_rises[trigger]
            if want and name not in taken_out and all(rise_words(ch, b) == want for b in complete):
                out_ident[ci] = name
                taken_out.add(name)
                break
    identified = []
    result["identified"] = identified
    for ci, ch in enumerate(channels):
        if ch.kind == "ignore":
            continue
        entry = {"channel": ch.name, "label": ch.label if ch.kind != "unknown" else "unknown:" + ch.label}
        row = mcc[ci]
        if cap_all[ci].min() == cap_all[ci].max():
            level = int(cap_all[ci][0]) if cap_all.shape[1] else ch.initial
            entry.update({"signal": None, "constant": level})
            entry["note"] = "constant %s (GND, TS/ID, an open pin or an undriven line" % ("HIGH" if level else "LOW")
            if level:
                entry["note"] += ", or an unloaded PWRA/PWRB fire output"
            if level == 0 and constant_exp:
                entry["note"] += "; with this pattern %s stay LOW too" % "/".join(constant_exp)
            entry["note"] += ")"
        elif ci in ident:
            si, score, inv, dup = ident[ci]
            entry.update({"signal": SIGNALS[si], "score": round(float(score), 3), "inverted": bool(inv)})
            if inv:
                entry["note"] = "inverted: the level shifters and fire switches don't invert, so this is a fault"
            if dup is not None:
                entry["duplicate"] = True
                entry["copies"] = channels[dup].name
                entry["note"] = ("copies %s from channel %s: crosstalk onto an undriven pin, or a short"
                                 % (SIGNALS[si], channels[dup].name))
            elif ch.output and SIGNALS[si] == OUTPUTS[ch.output]:
                entry["note"] = "follows %s exactly: a heavy load on %s" % (SIGNALS[si], ch.output)
            close = [SIGNALS[j] for j in range(len(SIGNALS)) if j != si and not np.isnan(row[j])
                     and abs(row[j]) >= score - 0.02]
            if close:
                entry["ambiguous"] = close
        elif ci in out_ident:
            name = out_ident[ci]
            entry.update({"signal": name, "score": None, "output": True})
            entry["note"] = "fire output: a pulse rising with every %s trigger" % OUTPUTS[name]
        elif ch.output:
            entry.update({"signal": None})
            entry["note"] = "fire output, checked against its %s trigger below" % OUTPUTS[ch.output]
        else:
            j = int(np.nanargmax(np.abs(row))) if not np.all(np.isnan(row)) else None
            entry.update({"signal": None, "best": SIGNALS[j] if j is not None else None,
                          "score": round(float(abs(row[j])), 3) if j is not None else None})
            entry["note"] = "matches no signal; " + signature(ch, bursts, period)
        identified.append(entry)
    for ci, (si, score, inv, dup) in ident.items():
        if inv:
            problems.append("channel %s carries %s inverted" % (channels[ci].name, SIGNALS[si]))

    # Word-by-word comparison: mapped channels, and unknown ones identified in normal polarity (correlation alone
    # would pass a select line with an extra or short pulse).
    compare = {}
    for ci, ch in enumerate(channels):
        if ch.kind == "signal":
            compare[ci] = SIGNALS.index(ch.signal)
        elif ch.kind == "gnd":
            compare[ci] = None
        elif ch.kind == "unknown" and ci in ident and not ident[ci][2] and ident[ci][3] is None:
            compare[ci] = ident[ci][0]
    for ci, si in compare.items():
        ch, line = channels[ci], lines[ci]
        first, count = None, 0
        for b, c in zip(complete, caps):
            want = exp[si] if si is not None else np.zeros(c.shape[1], dtype=np.int8)
            bad = np.nonzero(c[ci] != want)[0]
            count += len(bad)
            if len(bad) and first is None:
                i = int(bad[0]) - MARGIN
                where = ("before the column" if i < 0 else "after the column" if i >= length else
                         "packet %d word %d" % (i // packet_words, i % packet_words))
                first = {"column": bursts.index(b) + 1, "word": i, "where": where, "expected": int(want[bad[0]]),
                         "got": int(c[ci][bad[0]])}
        line["compared_as"] = SIGNALS[si] if si is not None else "GND"
        line["mismatches"] = count
        line["first_mismatch"] = first
        if count:
            problems.append("%s (channel %s%s): %d word(s) differ; first in column %d, %s: expected %d, got %d" % (
                line["compared_as"], ch.name, ", identified" if ch.kind == "unknown" else "", count,
                first["column"], first["where"], first["expected"], first["got"]))

    word_channels = [ci for ci, si in compare.items() if si is not None]
    # Edges outside every column on a compared line that is too quiet to be part of the column search (a single
    # pulse on an otherwise idle D line); edges on clocked lines are in the columns or reported above.
    spans = [(b.start - MARGIN * period, b.end + MARGIN * period) for b in bursts + fragments + stray]
    for ci in compare:
        ch = channels[ci]
        if ch.clocked or not len(ch.edge_t):
            continue
        inside = np.zeros(len(ch.edge_t), dtype=bool)
        for a, z in spans:
            inside |= (ch.edge_t >= a) & (ch.edge_t <= z)
        out = ch.edge_t[~inside]
        if len(out):
            problems.append("%s (channel %s): %d edge(s) between columns, at %s" % (
                ch.signal or "GND", ch.name, len(out), ", ".join("%.1f us" % (x * 1e6) for x in out[:5])))
    # A fire output's pulses must start inside a column (their falls follow the load and may come later).
    for ci, ch in enumerate(channels):
        name = ch.output or out_ident.get(ci)
        if not name or not len(ch.edge_t):
            continue
        rises = ch.edge_t[ch.edge_rise]
        inside = np.zeros(len(rises), dtype=bool)
        for a, z in spans:
            inside |= (rises >= a) & (rises <= z)
        out = rises[~inside]
        if len(out):
            problems.append("%s (channel %s): %d pulse(s) between columns, at %s" % (
                name, ch.name, len(out), ", ".join("%.1f us" % (x * 1e6) for x in out[:5])))
    for b in complete:
        # Activity past the expected column (an extra packet, a late pulse) is outside the compared words.
        last = [channels[ci].edge_t[(channels[ci].edge_t >= b.start) & (channels[ci].edge_t <= b.end)]
                for ci in word_channels]
        last = [x[-1] for x in last if len(x)]
        if last:
            extra = int((max(last) - b.base) / period) + 1 + b.offset - (length + MARGIN)
            if extra > 0:
                problems.append("column %d: activity for %d word(s) after the column's end" % (
                    bursts.index(b) + 1, extra))

    # Fire outputs: one pulse per trigger, rising with it, none longer than the window.
    result["fire_outputs"] = {}
    window_s = opts.fire_window * 1e-6
    for ci, ch in enumerate(channels):
        name = ch.output or out_ident.get(ci)
        if not name:
            continue
        trigger = OUTPUTS[name]
        want = trigger_rises[trigger]
        per_col, widths = fire_pulses(ch, bursts, float(cap.t[-1]))
        bad = None
        for b in complete:
            got = rise_words(ch, b)
            if got != want:
                i = next((k for k in range(min(len(got), len(want))) if got[k] != want[k]),
                         min(len(got), len(want)))
                bad = (bursts.index(b) + 1, got[i] if i < len(got) else None, want[i] if i < len(want) else None)
                break
        entry = {"channel": ch.name, "trigger": trigger, "per_column": per_col, "expected_per_column": len(want),
                 "window_us": opts.fire_window, "rises_ok": bad is None}
        if widths:
            w = np.array(widths)
            entry.update({"width_us": float(np.median(w)) * 1e6, "width_min_us": float(w.min()) * 1e6,
                          "width_max_us": float(w.max()) * 1e6})
        where = "%s (channel %s%s)" % (name, ch.name, ", identified" if ch.kind == "unknown" else "")

        def word_text(w):
            return "word %d (packet %d word %d)" % (w, w // packet_words, w % packet_words)

        # Every pulse in the capture, including one HIGH from its start or still HIGH at its end (at least that
        # long).
        held, rise_t = [], float(cap.t[0]) if ch.initial else None
        for tt, rr in zip(ch.edge_t, ch.edge_rise):
            if rr:
                rise_t = tt
            elif rise_t is not None:
                held.append(tt - rise_t)
                rise_t = None
        if rise_t is not None:
            held.append((cap.end if cap.end is not None else float(cap.t[-1])) - rise_t)
        if not len(ch.edge_t):
            verdict = "never changes"
        elif max(held, default=0.0) > window_s:
            verdict = "held high"
            problems.append("%s: pulses up to %s%.1f us, longer than the %g us window, so it isn't pulled down "
                            "between fires: %s" % (where, "at least " if rise_t is not None or ch.initial else "",
                                                   max(held) * 1e6, opts.fire_window, LOAD_HINT))
        elif any(n != len(want) for n in per_col):
            verdict = "%s pulses per column" % "/".join(map(str, sorted(set(per_col))))
            problems.append("%s: %s pulse(s) per column, expected %d (one per %s trigger)" % (
                where, "/".join(map(str, sorted(set(per_col)))), len(want), trigger))
        elif bad:
            col, got_w, want_w = bad
            verdict = "rises off"
            if got_w is not None and want_w is not None:
                problems.append("%s: in column %d a pulse rises at %s, its %s trigger at %s" % (
                    where, col, word_text(got_w), trigger, word_text(want_w)))
            else:
                problems.append("%s: in column %d the rises don't follow the %s triggers" % (where, col, trigger))
        else:
            verdict = "OK, %d per column with %s" % (len(want), trigger)
        lines[ci]["output_check"] = verdict
        result["fire_outputs"][name] = entry
    outputs_seen = {OUTPUTS[n] for n, e in result["fire_outputs"].items() if any(e["per_column"])}

    # Mislabelled and missing lines.
    by_channel = {e["channel"]: e for e in identified}
    result["mislabelled"] = []
    for ch in channels:
        e = by_channel.get(ch.name)
        if ch.signal and e and e.get("signal") and e["signal"] != ch.signal and not e.get("ambiguous"):
            result["mislabelled"].append({"channel": ch.name, "label": ch.signal, "carries": e["signal"]})
    swaps = []
    for a in result["mislabelled"]:
        for b in result["mislabelled"]:
            if a["label"] == b["carries"] and b["label"] == a["carries"] and a["label"] < b["label"]:
                swaps.append([a["label"], b["label"]])
    result["swaps"] = swaps
    for a, b in swaps:
        problems.append("%s and %s look swapped" % (a, b))
    for m in result["mislabelled"]:
        if not any(m["label"] in s for s in swaps):
            problems.append("channel %s is labelled %s but carries %s" % (m["channel"], m["label"], m["carries"]))
    seen = {e["signal"] for e in identified if e.get("signal") and not e.get("inverted")} | outputs_seen
    result["not_seen"] = [s for s in SIGNALS if s not in seen and s not in constant_exp]
    # A map to use next time: each confidently identified signal on its channel; other channels keep their label
    # unless that signal is now on another channel; ignored channels stay ignored.
    confident = {}
    for ch in channels:
        e = by_channel.get(ch.name)
        if ch.output and (not e or e.get("signal") in (None, ch.output, OUTPUTS[ch.output])):
            continue  # a fire output keeps its label, even under a load heavy enough to follow its trigger
        if e and e.get("signal") and not (e.get("inverted") or e.get("ambiguous") or e.get("duplicate")):
            confident[ch.name] = e["signal"]
    used = set(confident.values())
    suggested = []
    for ch in channels:
        was = {"ignore": "ignore", "unknown": "unknown:" + ch.label}.get(ch.kind, ch.label)
        e = by_channel.get(ch.name) or {}
        comment = None
        if ch.kind == "ignore":
            value = "ignore"
        elif ch.name in confident:
            value = confident[ch.name]
        elif ch.kind in ("signal", "output") and ch.label in used:
            value = "unknown:" + ch.name
            comment = "was %s, found on another channel" % ch.label
        else:
            value = was
            if ch.kind in ("signal", "output"):
                used.add(ch.label)
        if e.get("duplicate"):
            comment = "copies %s from channel %s" % (e["signal"], e["copies"])
        suggested.append({"channel": ch.name, "signal": value, "was": was, "comment": comment})
    result["suggested_map"] = suggested
    if not word_channels and not result["fire_outputs"]:
        problems.append("no cartridge signal recognised on any channel, so nothing was compared")
    missing = [s for s in result["not_seen"] if opts.expect_all or any(ch.signal == s for ch in channels)]
    if missing:
        problems.append("not seen on any channel: %s" % ", ".join(missing))
    if len(missing) < len(result["not_seen"]):
        notes.append("not on any channel: %s (use --expect-all if every line is connected)" % ", ".join(
            s for s in result["not_seen"] if s not in missing))
    for ch in channels:
        if ch.signal and not len(ch.edge_t) and ch.signal not in constant_exp:
            problems.append("%s (channel %s) never changes: stuck %s" % (ch.signal, ch.name,
                                                                         "HIGH" if ch.initial else "LOW"))
        # A fire output idles LOW: stuck HIGH is always wrong, stuck LOW only when its trigger fires.
        if ch.output and not len(ch.edge_t) and (ch.initial or OUTPUTS[ch.output] not in constant_exp):
            problems.append("%s (channel %s) never changes: stuck %s%s" % (
                ch.output, ch.name, "HIGH" if ch.initial else "LOW",
                "; an unloaded fire output stays high: " + LOAD_HINT if ch.initial else ""))

    # Signals by their mapped or identified channel.
    carrier = {}
    for ci, ch in enumerate(channels):
        if ch.signal:
            carrier.setdefault(ch.signal, ci)
    for ci, (si, score, inv, dup) in ident.items():
        if not inv and dup is None and not channels[ci].output:
            carrier.setdefault(SIGNALS[si], ci)

    # Packet structure.
    di, ci_cs = carrier.get("DCLK"), carrier.get("CSYNC")
    if di is not None:
        got = [packet_structure(c[di], c[ci_cs] if ci_cs is not None else None) for c in caps]
        want = packet_structure(exp[SIGNALS.index("DCLK")], exp[SIGNALS.index("CSYNC")] if ci_cs is not None
                                else None)
        same = all(g == want for g in got)
        result["packets"] = {"expected": describe_structure(want), "ok": same,
                             "got": describe_structure(got[0]) if same else
                             [describe_structure(g) for g in got if g != want][0]}
        if not same:
            problems.append("packet structure: %s, expected %s" % (result["packets"]["got"],
                                                                   result["packets"]["expected"]))
    else:
        result["packets"] = None

    # Fire pulses.
    result["fire_pulses"] = {}
    for name in FIRE_LINES:
        ci = carrier.get(name)
        if ci is None:
            continue
        si = SIGNALS.index(name)
        want = runs(exp[si])
        per_col, widths = fire_pulses(channels[ci], bursts, float(cap.t[-1]))
        entry = {"channel": channels[ci].name, "per_column": per_col, "expected_per_column": len(want),
                 "expected_words": pulse if want else 0}
        if widths:
            w = np.array(widths)
            entry.update({"width_us": float(np.median(w)) * 1e6, "width_min_us": float(w.min()) * 1e6,
                          "width_max_us": float(w.max()) * 1e6, "width_words": float(np.median(w) / period)})
        if any(n != len(want) for n in per_col):
            problems.append("%s: %s pulse(s) per column, expected %d" % (
                name, "/".join(map(str, sorted(set(per_col)))), len(want)))
        if widths:
            if entry["width_max_us"] * 1e3 > REF.PULSE_MAX_NS:
                problems.append("%s: pulses up to %.2f us, over the %.1f us live-ink limit" % (
                    name, entry["width_max_us"], REF.PULSE_MAX_NS / 1e3))
            off = [x / period for x in widths if abs(x / period - pulse) > 0.6] if want else []
            entry["off_length"] = len(off)
            if off:
                msg = "%s: %d of %d pulse(s) are not %d words long (%.1f-%.1f words, %.2f-%.2f us)" % (
                    name, len(off), len(widths), pulse, min(off), max(off), min(off) * period * 1e6,
                    max(off) * period * 1e6)
                if max(off) > PULSES[-1] + 1:
                    # Longer than any trigger can be.
                    msg += (" (if this channel is on the cartridge cable, label it %s: the fire stage stretches "
                            "each trigger)" % {v: k for k, v in OUTPUTS.items()}[name])
                problems.append(msg)
        result["fire_pulses"][name] = entry

    result["ok"] = not problems
    return result


# ---- text report ------------------------------------------------------------------------------------------------

def report(path, r, out=None):
    out = out or sys.stdout
    p = lambda *a: print(*a, file=out)  # noqa: E731
    c = r["capture"]
    p("PolyDye capture check: %s" % path)
    p("  %d channels, %d rows, %.3f ms%s" % (c["channels"], c["rows"], c["span_s"] * 1e3,
                                            ", %g MHz sampling" % (c["rate"] / 1e6) if c["rate"] else ""))
    if "period_ns" in r:
        clock = ("the %s clock: %.3f MHz nominal, the board measures about %.2f" % (
            r["clock"], REF.CLOCK_HZ[r["clock"]] / 1e6, MEASURED_HZ[r["clock"]] / 1e6) if r["clock"] else
            "unknown clock")
        p("  Bus word period %.1f ns = %.3f MHz (%s)" % (r["period_ns"], r["bus_mhz"], clock))
    if "template" in r:
        p("  Columns: %d complete, %d partial" % (r["columns"]["complete"], r["columns"]["partial"]))
        p("  Waveform: %s, fire pulse %d words (%.2f us at this clock), pattern %s, fire %s" % (
            r["template"], r["pulse"], r["pulse_us"], r["pattern"], "on" if r["fire"] else "off"))
        if r["alternatives"]:
            p("    fits equally well: %s" % "; ".join("%s pulse %d %s fire %s" % (
                a["template"], a["pulse"], a["pattern"], "on" if a["fire"] else "off") for a in r["alternatives"]))
    p("")
    p("  %-10s %-16s %6s %-7s %-9s %s" % ("channel", "label", "edges", "levels", "pulses", "words vs expected"))
    for ln in r["lines"]:
        label = {"unknown": "unknown:" + ln["label"], "ignore": "ignore"}.get(ln["kind"], ln["label"])
        levels = "/".join(map(str, ln["levels"])) if len(ln["levels"]) > 1 else ("LOW" if ln["levels"] == [0]
                                                                                 else "HIGH")
        if "output_check" in ln:
            verdict = "fire output: " + ln["output_check"]
        elif "mismatches" in ln:
            m = ln["first_mismatch"]
            verdict = "OK" if not ln["mismatches"] else "%d differ, first: column %d %s (expected %d, got %d)" % (
                ln["mismatches"], m["column"], m["where"], m["expected"], m["got"])
            if ln["kind"] == "unknown":
                verdict += " (as %s)" % ln["compared_as"]
        else:
            verdict = "-"
        pulses = "%.1f" % ln["pulses_per_column"] if "pulses_per_column" in ln else "-"
        p("  %-10s %-16s %6d %-7s %-9s %s" % (ln["channel"], label[:16], ln["edges"], levels, pulses, verdict))
    if r.get("packets"):
        p("")
        p("  Packets: %s%s" % (r["packets"]["got"], " (as expected)" if r["packets"]["ok"] else
                               "; expected %s" % r["packets"]["expected"]))
    for name, f in r.get("fire_pulses", {}).items():
        width = (", %.2f us = %.1f words (%.2f-%.2f us)" % (f["width_us"], f["width_words"], f["width_min_us"],
                                                            f["width_max_us"]) if "width_us" in f else "")
        p("  %s (channel %s): %s pulse(s) per column, expected %d of %d words%s" % (
            name, f["channel"], "/".join(map(str, sorted(set(f["per_column"])))) or "0", f["expected_per_column"],
            f["expected_words"], width))
    for name, f in r.get("fire_outputs", {}).items():
        width = (", %.2f us (%.2f-%.2f us)" % (f["width_us"], f["width_min_us"], f["width_max_us"])
                 if "width_us" in f else "")
        p("  %s (channel %s, fire output of %s): %s pulse(s) per column, expected %d%s; rises %s; window %g us" % (
            name, f["channel"], f["trigger"], "/".join(map(str, sorted(set(f["per_column"])))) or "0",
            f["expected_per_column"], width, "with their triggers" if f["rises_ok"] else "off", f["window_us"]))
    if r.get("identified"):
        p("")
        p("  Identification (every channel matched against every signal):")
        for e in r["identified"]:
            if e.get("signal") and e.get("output"):
                what = "%s (rises with every %s)" % (e["signal"], OUTPUTS[e["signal"]])
            elif e.get("signal"):
                what = "%s (match %.2f)" % (e["signal"], e["score"])
                if e.get("ambiguous"):
                    what += ", or %s" % "/".join(e["ambiguous"])
            else:
                what = "-"
            note = ("; " + e["note"]) if e.get("note") else ""
            p("    %-10s %-18s %s%s" % (e["channel"], e["label"][:18], what, note))
    if r.get("suggested_map") and any(m["signal"] != m["was"] for m in r["suggested_map"]):
        p("")
        p("  Channel map from this capture (save it and pass it with --map):")
        for m in r["suggested_map"]:
            comment = m["comment"] or ("was %s" % m["was"] if m["signal"] != m["was"] else None)
            p("    %s: %s%s" % (m["channel"], m["signal"], "    # " + comment if comment else ""))
    for n in r["notes"]:
        p("  Note: %s" % n)
    p("")
    if r["ok"]:
        p("Result: OK, the capture matches the firmware's waveform")
    else:
        p("Result: %d problem(s)" % len(r["problems"]))
        for x in r["problems"]:
            p("  - %s" % x)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("capture", help="CSV export from ATK-Logic, DSView or PulseView")
    ap.add_argument("--map", help="channel map (YAML or JSON): analyzer channel -> signal")
    ap.add_argument("--template", default="auto", choices=("auto",) + TEMPLATE_ORDER)
    ap.add_argument("--pulse", default="auto", help="fire pulse in words (%d-%d) or auto" % (PULSES[0], PULSES[-1]))
    ap.add_argument("--pattern", default="auto", choices=("auto",) + PATTERNS,
                    help="POLYDYE_SPIT PATTERN: all (the stock and random patterns change every column, so they "
                    "can't be checked)")
    ap.add_argument("--clock", default="auto", choices=("auto",) + tuple(REF.CLOCK_HZ),
                    help="bus clock: stock, the only one (auto checks against it too)")
    ap.add_argument("--fire", default="auto", choices=("auto", "on", "off"),
                    help="off for a run without live ink (F3/F5 held low)")
    ap.add_argument("--rate", type=float, help="sample rate in Hz, if the CSV has no time column")
    ap.add_argument("--gap", type=float, default=20.0, help="idle time between columns, us (default 20)")
    ap.add_argument("--fire-window", type=float, default=10.0,
                    help="longest PWRA/PWRB pulse in us (default 10, the cartridge's 4-10 us)")
    ap.add_argument("--expect-all", action="store_true",
                    help="all 12 bus lines are on the analyzer (F3/F5 or their PWRA/PWRB outputs): report any "
                    "that isn't found")
    ap.add_argument("--json", help="also write the results as JSON to this file")
    ap.add_argument("--write-map", help="write the channel map this capture suggests to this file")
    args = ap.parse_args(argv)
    try:
        if args.pulse != "auto":
            if not args.pulse.isdigit() or int(args.pulse) not in PULSES:
                raise InputError("--pulse must be auto or %d-%d" % (PULSES[0], PULSES[-1]))
            args.pulse = int(args.pulse)
        for flag, value in (("--gap", args.gap), ("--fire-window", args.fire_window), ("--rate", args.rate)):
            if value is not None and not (math.isfinite(value) and value > 0):
                raise InputError("%s must be a positive number" % flag)
        cap = read_csv(args.capture, args.rate)
        labels = {}
        if args.map:
            used = {}
            for key, value in read_map(args.map).items():
                ci = match_channel(key, cap.names)
                kind, label = parse_label(value)
                if kind in ("signal", "output"):
                    if label in used:
                        raise InputError("map: %s is on both channel %s and %s" % (label, used[label], key))
                    used[label] = key
                labels[ci] = (kind, label)
        r = analyze(cap, labels, args)
    except (InputError, OSError) as e:
        print("la_check: %s" % e, file=sys.stderr)
        return 2
    report(args.capture, r)
    try:
        if args.json:
            with open(args.json, "w") as f:
                json.dump(r, f, indent=1)
        if args.write_map and r.get("suggested_map"):
            with open(args.write_map, "w") as f:
                f.write("# analyzer channel: signal (from la_check.py %s)\n" % os.path.basename(args.capture))
                for m in r["suggested_map"]:
                    f.write("%s: %s%s\n" % (m["channel"], m["signal"],
                                             "    # " + m["comment"] if m["comment"] else ""))
    except OSError as e:
        print("la_check: %s" % e, file=sys.stderr)
        return 2
    return 0 if r["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
