##
## PolyDye cartridge bus decoder for sigrok (sigrok-cli, PulseView), DSView and ATK-Logic.
## Part of polydye-firmware. SPDX-License-Identifier: GPL-3.0-or-later (see NOTICE.md).
##

import math

import sigrokdecode as srd

from .reference import (BUS_BITS, CLOCK_HZ, IDLE_WORDS, PACKETS, PULSE_MAX, PULSE_MAX_NS, PULSE_MIN, TEMPLATES,
                        TP_CSYNC_LAST, TP_CSYNC_NORM, TP_TOGGLE)

# Channel order: DCLK first (required), then the optional ones.
LINES = ('DCLK', 'S1', 'S2', 'S3', 'S4', 'S5', 'CSYNC', 'D1', 'D2', 'D3', 'F3', 'F5', 'PWRA', 'PWRB')
DESC = {'DCLK': 'Data clock', 'S1': 'Select 1', 'S2': 'Select 2', 'S3': 'Select 3', 'S4': 'Select 4',
        'S5': 'Select 5', 'CSYNC': 'Column sync', 'D1': 'Cyan data (active low)',
        'D2': 'Magenta data (active low)', 'D3': 'Yellow data (active low)',
        'F3': 'Fire trigger A (daughter header)', 'F5': 'Fire trigger B (daughter header)',
        'PWRA': 'Fire output A (cartridge cable, follows F3)', 'PWRB': 'Fire output B (cartridge cable, follows F5)'}
DCLK, CSYNC = 0, LINES.index('CSYNC')
DATA = tuple(LINES.index(n) for n in ('D1', 'D2', 'D3'))
# The fire triggers follow the template exactly.
FIRE = tuple(LINES.index(n) for n in ('F3', 'F5'))
# The fire stage's outputs: a pulse rising with each trigger, as long as the pulse limiter and the load let it.
OUTPUT = {LINES.index('PWRA'): LINES.index('F3'), LINES.index('PWRB'): LINES.index('F5')}
COLOURS = ('C', 'M', 'Y')
# DCLK pulses are 2 words apart inside a packet and 18+ words apart between packets.
NEW_PACKET_WORDS = 8
CLOCK_TOLERANCE = 0.08


class SamplerateError(Exception):
    pass


class Ann:
    PACKET, DATA, CSYNC, FIRE, WARNING = range(5)


def expected_levels(tpl, line, last):
    '''Template level of a line in each word of a packet (template words, then the idle words).'''
    name = LINES[line]
    if name == 'CSYNC':
        sel = TP_CSYNC_LAST if last else TP_CSYNC_NORM
        seq = [1 if w & sel else 0 for w in tpl]
    else:
        bit = 1 << BUS_BITS[name]
        seq = [1 if w & bit else 0 for w in tpl]
    return seq + [0] * IDLE_WORDS


def edges_of(seq):
    rises, falls = [], []
    prev = 0
    for i, v in enumerate(seq + [0]):
        if v and not prev:
            rises.append(i)
        elif prev and not v:
            falls.append(i)
        prev = v
    return rises, falls


class Decoder(srd.Decoder):
    api_version = 3
    id = 'polydye'
    name = 'PolyDye'
    longname = 'PolyDye HP 63/302 cartridge bus'
    desc = 'Drive signals of an HP 63/302/123/803 inkjet cartridge from the PolyDye board.'
    license = 'gplv3+'
    inputs = ['logic']
    outputs = []
    tags = ['Embedded/industrial']
    channels = (
        {'id': 'dclk', 'name': 'DCLK', 'desc': DESC['DCLK']},
    )
    optional_channels = tuple({'id': n.lower(), 'name': n, 'desc': DESC[n]} for n in LINES[1:])
    options = (
        {'id': 'template', 'desc': 'Waveform template', 'default': 'color_b_late', 'values': tuple(TEMPLATES)},
        {'id': 'pulse', 'desc': 'Fire pulse (bus words)', 'default': 6,
         'values': tuple(range(PULSE_MIN, PULSE_MAX + 1))},
        {'id': 'clock', 'desc': 'Bus clock', 'default': 'stock', 'values': tuple(CLOCK_HZ)},
        # Half a word: F3/F5 probed at the header lead the level-shifted lines (and DCLK) by the CD4504's delay,
        # about 0.3 words, and a whole-word error still stands out.
        {'id': 'tolerance', 'desc': 'Edge tolerance (bus words)', 'default': 0.5},
        {'id': 'fire_window', 'desc': 'Longest PWRA/PWRB pulse (us)', 'default': 10.0},
        # auto: live ink is on once any fire pulse has been seen in the capture.
        {'id': 'fire', 'desc': 'Live ink (PWRA/PWRB expected)', 'default': 'auto', 'values': ('auto', 'on', 'off')},
    )
    annotations = (
        ('packet', 'Packet'),
        ('data', 'Nozzle data'),
        ('csync', 'CSYNC pulse'),
        ('fire', 'Fire pulse'),
        ('warning', 'Timing violation'),
    )
    annotation_rows = (
        ('packets', 'Packets', (Ann.PACKET,)),
        ('data', 'Data', (Ann.DATA,)),
        ('csync', 'CSYNC', (Ann.CSYNC,)),
        ('fire', 'Fire', (Ann.FIRE,)),
        ('warnings', 'Warnings', (Ann.WARNING,)),
    )

    def __init__(self):
        self.reset()

    def reset(self):
        self.samplerate = None
        self.buf = []            # (sample, line, level) not yet in a finished packet
        self.levels = {}         # line levels before the first buffered edge
        self.open = False        # a packet has started (its first DCLK rise is buffered)
        self.rises = []          # DCLK rises of the open packet
        self.wake = None         # when the open packet is over: halfway through its idle words
        self.last_dclk = None
        self.packet_no = 0       # packets so far in this column
        self.column_start = None
        self.column_done = None  # last DCLK edge of a column that just had all 14 packets
        self.next_packet = None  # by when the next packet of the column has to start
        self.out_open = {}       # fire output line -> sample where its current pulse rose
        self.out_warned = set()  # (line, rise) of open pulses already reported as too long
        self.fire_seen = False   # a fire trigger or output has pulsed (live ink is on)

    def metadata(self, key, value):
        if key == srd.SRD_CONF_SAMPLERATE:
            self.samplerate = value

    def start(self):
        self.out_ann = self.register(srd.OUTPUT_ANN)

    def put_ann(self, ss, es, cls, texts):
        ss = int(ss)
        self.put(ss, max(ss + 1, int(es)), self.out_ann, [cls, texts])

    def warn(self, ss, es, text):
        self.put_ann(ss, es, Ann.WARNING, ['Timing: ' + text, text])

    def setup(self):
        self.template = self.options['template']
        self.pulse = int(self.options['pulse'])
        self.tol = float(self.options['tolerance'])
        self.window_us = float(self.options['fire_window'])
        for key, value in (('tolerance', self.tol), ('fire_window', self.window_us)):
            if not (math.isfinite(value) and value > 0):
                raise ValueError('PolyDye decoder: %s must be a positive number, not %r' % (key, value))
        self.tpl = TEMPLATES[self.template][self.pulse]
        self.plen = len(self.tpl) + IDLE_WORDS
        self.hz = CLOCK_HZ[self.options['clock']]
        self.word = self.samplerate / float(self.hz)
        self.dclk_rises, falls = edges_of(expected_levels(self.tpl, DCLK, False))
        # Words from a packet's last DCLK fall to the next packet's first DCLK rise.
        self.packet_gap = self.plen + self.dclk_rises[0] - falls[-1]
        self.last_word = self.word
        toggles = [w & TP_TOGGLE for w in self.tpl] + [0] * IDLE_WORDS
        # Words where the data lines may change (a new bit or the end of the data), and the bit slots.
        self.data_edges = [i for i in range(len(toggles)) if toggles[i] != (toggles[i - 1] if i else 0)]
        self.slots = []
        i = 0
        while i < len(toggles):
            j = i
            while j + 1 < len(toggles) and toggles[j + 1] == toggles[i]:
                j += 1
            if toggles[i]:
                self.slots.append((i, j))
            i = j + 1
        self.slots = self.slots[:8]
        # Words where the data lines must be LOW: before the data bits and in the idle words.
        self.outside_data = [0.5, len(self.tpl) + IDLE_WORDS / 2.0]

    def decode(self):
        if not self.samplerate:
            raise SamplerateError('Cannot decode without samplerate.')
        self.setup()
        lines = [i for i in range(len(LINES)) if self.has_channel(i)]
        pins = self.wait()
        cur = {i: pins[i] for i in lines}
        self.levels = dict(cur)
        for i in lines:
            if i in OUTPUT and cur[i]:
                self.out_open[i] = self.samplenum
        edges = [{i: 'e'} for i in lines]
        while True:
            # Deadlines are absolute, so edges on other lines (a floating pin) can't put them off.
            conds = list(edges)
            deadline = self.deadline()
            waits = [d for d in (deadline, self.output_deadline()) if d is not None]
            if waits:
                conds.append({'skip': max(1, int(min(waits) - self.samplenum))})
            pins = self.wait(conds)
            for i in lines:
                if pins[i] != cur[i]:
                    cur[i] = pins[i]
                    self.edge(self.samplenum, i, pins[i])
            # A fire output that stays HIGH past the window is reported without waiting for its fall.
            for line, r in list(self.out_open.items()):
                if (line, r) not in self.out_warned and self.samplenum >= r + self.window_samples():
                    self.out_warned.add((line, r))
                    self.warn(r, self.samplenum, "%s pulse still HIGH after %g us, longer than the %g us window: it "
                              "isn't pulled down between fires (about 260 ohm to GND shows the real pulses)"
                              % (LINES[line], self.window_us, self.window_us))
            deadline = self.deadline()
            if deadline is not None and self.samplenum >= deadline:
                if self.open:
                    # Each packet finishes at its own end, so the last one of a capture is checked too.
                    self.finish_open()
                else:
                    self.end_column()

    def window_samples(self):
        return self.window_us * 1e-6 * self.samplerate

    def output_deadline(self):
        due = [r + self.window_samples() for line, r in self.out_open.items() if (line, r) not in self.out_warned]
        return min(due) if due else None

    def deadline(self):
        if self.open:
            return self.wake
        if self.packet_no:
            return self.next_packet
        if self.buf:
            return self.buf[0][0] + 3 * self.plen * self.word
        return None

    def finish_open(self, before=None):
        done = [e for e in self.buf if before is None or e[0] < before]
        self.buf = [e for e in self.buf if before is not None and e[0] >= before]
        self.open = False
        self.finish(done)
        if self.packet_no == PACKETS:
            self.column_done = self.last_dclk
            self.end_column()
        else:
            # The next packet's first DCLK rise is due a few words after the middle of these idle words.
            self.next_packet = self.wake + (IDLE_WORDS / 2.0 + self.dclk_rises[0] + 4) * self.last_word

    def output_pulse(self, line, r, f):
        name = LINES[line]
        us = (f - r) / float(self.samplerate) * 1e6
        self.put_ann(r, f, Ann.FIRE, ['%s %.2f us' % (name, us), '%.2f us' % us])
        if (line, r) in self.out_warned:
            self.out_warned.discard((line, r))
        elif us > self.window_us:
            self.warn(r, f, "%s pulse %.1f us, longer than the %g us window: it isn't pulled down between fires "
                      "(about 260 ohm to GND shows the real pulses)" % (name, us, self.window_us))

    def edge(self, s, line, level):
        if level and (line in OUTPUT or line in FIRE):
            self.fire_seen = True
        if line in OUTPUT:
            # A fire output's pulse is paired here, since it can end after its packet. Only the rises go to the
            # packet, to be checked against the trigger's position.
            if not level:
                r = self.out_open.pop(line, None)
                if r is not None:
                    self.output_pulse(line, r, s)
                return
            self.out_open[line] = s
        if line == DCLK and level == 1:
            gap = None if self.last_dclk is None else s - self.last_dclk
            if gap is None or gap > NEW_PACKET_WORDS * self.word:
                if gap is not None and gap > 3 * self.plen * self.word:
                    self.end_column()
                # A 15th packet follows at the usual packet spacing; a new column comes later than that.
                if self.column_done is not None and s - self.column_done <= (self.packet_gap + 2) * self.last_word:
                    self.warn(s, s + self.word, 'more than %d packets in a column' % PACKETS)
                self.column_done = None
                # Edges from just before this packet's first DCLK rise (CSYNC) belong to it.
                split = s - (self.dclk_rises[0] + 0.75) * self.word
                if self.open:
                    self.finish_open(split)
                else:
                    stray = [e for e in self.buf if e[0] < split - self.word]
                    if stray:
                        self.warn(stray[0][0], stray[-1][0] + 1, '%d edge(s) outside packets' % len(stray))
                        self.apply(stray)
                    self.buf = [e for e in self.buf if e[0] >= split - self.word]
                self.open = True
                self.rises = []
                if self.column_start is None:
                    self.column_start = s
            if self.open:
                self.rises.append(s)
                # The open packet ends halfway through its idle words: after its last edge, before the next
                # packet's first. The word length comes from its DCLK rises: each is matched to the nearest
                # template rise (so a missing pulse doesn't shift the rest), and only a plausible estimate
                # (0.8-1.25 times the selected clock's word) replaces the nominal word.
                since = s - self.rises[0]
                rel = [r - self.dclk_rises[0] for r in self.dclk_rises]
                k = min(range(len(rel)), key=lambda j: abs(rel[j] - since / self.word))
                word = self.word
                if rel[k] > 0 and 0.8 * self.word <= since / float(rel[k]) <= 1.25 * self.word:
                    word = since / float(rel[k])
                self.wake = self.rises[0] + (len(self.tpl) + IDLE_WORDS / 2.0 - self.dclk_rises[0]) * word
        if line == DCLK:
            self.last_dclk = s
        self.buf.append((s, line, level))

    def apply(self, edges):
        for _, line, level in edges:
            self.levels[line] = level

    def end_column(self):
        if self.open:
            self.open = False
            self.finish(self.buf)
            self.buf = []
        elif self.buf:
            self.warn(self.buf[0][0], self.buf[-1][0] + 1, '%d edge(s) outside packets' % len(self.buf))
            self.apply(self.buf)
            self.buf = []
        if self.packet_no and self.packet_no != PACKETS:
            self.warn(self.column_start, self.column_start + self.word,
                      'column with %d packets, expected %d' % (self.packet_no, PACKETS))
        self.open = False
        self.packet_no = 0
        self.column_start = None
        self.last_dclk = None

    def finish(self, edges):
        '''Checks and annotates one packet.'''
        before = dict(self.levels)
        self.apply(edges)
        if not edges:
            return
        no = self.packet_no
        self.packet_no += 1
        last = no == PACKETS - 1
        rises = [s for s, line, level in edges if line == DCLK and level == 1]
        want = self.dclk_rises
        if len(rises) == len(want) and len(want) >= 2:
            word = (rises[-1] - rises[0]) / float(want[-1] - want[0])
        else:
            word = self.word
            self.warn(edges[0][0], edges[-1][0], 'DCLK: %d pulse(s) in a packet, %s has %d' % (
                len(rises), self.template, len(want)))
        self.last_word = word
        anchor = rises[0] if rises else edges[0][0]
        start = anchor - want[0] * word
        end = start + self.plen * word
        hz = self.samplerate / word

        def pos(s):
            return want[0] + (s - anchor) / word

        def at(w):
            return anchor + (w - want[0]) * word

        self.put_ann(start, end, Ann.PACKET, ['Packet %d, %.3f MHz' % (no, hz / 1e6), 'Packet %d' % no,
                                               'P%d' % no])
        if abs(hz / self.hz - 1) > CLOCK_TOLERANCE:
            self.warn(start, end, 'bus at %.3f MHz, the %s clock is %.3f' % (hz / 1e6, self.options['clock'],
                                                                             self.hz / 1e6))

        by_line = {}
        for s, line, level in edges:
            by_line.setdefault(line, []).append((s, level))

        # Nozzle data: a data line LOW in a bit slot fires that nozzle.
        nozzles = {}
        for colour, line in zip(COLOURS, DATA):
            if self.has_channel(line):
                value = 0
                for b, (a, z) in enumerate(self.slots):
                    if not self.level_at(before, edges, line, at((a + z + 1) / 2.0)):
                        value |= 1 << b
                nozzles[colour] = value
        # The firmware enables F3 when nozzle bits 0-3 of the packet fire, F5 for bits 4-7.
        power = nozzles['C'] | nozzles['M'] | nozzles['Y'] if len(nozzles) == 3 else None
        nibble = {LINES.index('F3'): 0x0F, LINES.index('F5'): 0xF0}
        fire_mode = self.options['fire']
        expect_fire = fire_mode == 'on' or (fire_mode == 'auto' and self.fire_seen)
        nozzle_text = ' '.join('%s %02X' % (c, nozzles[c]) for c in COLOURS) if power is not None else ''

        def half(trigger):
            return '0-3' if nibble[trigger] == 0x0F else '4-7'

        def data_says(trigger):
            """Whether the nozzle data and live-ink state say this trigger fires in this packet (None: unknown).
            With live ink declared off nothing fires, whether or not the data lines are on the analyzer."""
            if fire_mode == 'off':
                return False
            return expect_fire and bool(power & nibble[trigger]) if power is not None else None

        def unexpected(name, trigger):
            if fire_mode == 'off':
                return '%s pulse while live ink is off' % name
            return "%s pulse, though nozzle bits %s don't fire (%s)" % (name, half(trigger), nozzle_text)
        for line in sorted(set(by_line) | set(i for i in range(len(LINES)) if self.has_channel(i))):
            got = by_line.get(line, [])
            name = LINES[line]
            if line in DATA:
                for s, level in got:
                    w = pos(s)
                    if not any(abs(w - d) <= self.tol for d in self.data_edges):
                        self.warn(s, s + word / 2, '%s %s at word %.1f, between data bits' % (
                            name, 'rise' if level else 'fall', w))
                # The data lines are LOW outside the data bits: before them and in the idle words.
                for w in self.outside_data:
                    if self.level_at(before, edges, line, at(w)):
                        self.warn(at(w), at(w) + word / 2, '%s HIGH outside the data bits (word %.1f)' % (name, w))
                continue
            if line in OUTPUT:
                trigger = OUTPUT[line]
                exp_r = edges_of(expected_levels(self.tpl, trigger, last))[0]
                # Whether this output should pulse: its trigger says so if it's on the analyzer, otherwise the
                # nozzle data and live-ink state.
                if self.has_channel(trigger):
                    active = any(level for _, level in by_line.get(trigger, []))
                else:
                    active = data_says(trigger)
                if not got:
                    r = self.out_open.get(line)
                    if r is not None and r < start:
                        self.warn(start, end, '%s HIGH for the whole packet' % name)
                    elif active and self.has_channel(trigger):
                        self.warn(start, end, 'no %s pulse for this packet\'s %s trigger' % (name, LINES[trigger]))
                    elif active:
                        self.warn(start, end, 'no %s pulse, though nozzle bits %s fire (%s)' % (
                            name, half(trigger), nozzle_text))
                    continue  # no nozzle of this half fires in this packet
                if active is False:
                    self.warn(got[0][0], got[0][0] + word, '%s pulse without a %s trigger in this packet' % (
                        name, LINES[trigger]) if self.has_channel(trigger) else unexpected(name, trigger))
                if len(got) > 1:
                    self.warn(got[1][0], got[-1][0] + word, '%d %s rises in a packet, expected one' % (len(got), name))
                for s, _ in got:
                    w = pos(s)
                    if not any(abs(w - e) <= self.tol for e in exp_r):
                        e = min(exp_r, key=lambda e: abs(w - e)) if exp_r else None
                        self.warn(s, s + word / 2, '%s rise at word %.1f, %s' % (
                            name, w, 'its %s trigger is at %d (%.1f %s)' % (
                                LINES[trigger], e, abs(w - e), 'late' if w > e else 'early') if e is not None
                            else '%s has no %s pulse' % (self.template, LINES[trigger])))
                continue
            if line in FIRE:
                active = data_says(line)
                if not got:
                    if before.get(line):
                        self.warn(start, end, '%s HIGH for the whole packet' % name)
                    elif active:
                        self.warn(start, end, 'no %s pulse, though nozzle bits %s fire (%s)' % (
                            name, half(line), nozzle_text))
                    continue  # no nozzle of this half fires in this packet
                if active is False and any(level for _, level in got):
                    self.warn(got[0][0], got[0][0] + word, unexpected(name, line))
            exp_r, exp_f = edges_of(expected_levels(self.tpl, line, last))
            for kind, exp, level_wanted in (('rise', exp_r, 1), ('fall', exp_f, 0)):
                seen = [s for s, level in got if level == level_wanted]
                matched = set()
                for s in seen:
                    w = pos(s)
                    near = [e for e in exp if abs(w - e) <= self.tol]
                    if near:
                        matched.add(near[0])
                    else:
                        if exp:
                            e = min(exp, key=lambda e: abs(w - e))
                            text = '%s %s at word %.1f, expected %d (%.1f %s)' % (
                                name, kind, w, e, abs(w - e), 'late' if w > e else 'early')
                        else:
                            text = '%s %s at word %.1f, %s has none' % (name, kind, w, self.template)
                        self.warn(s, s + word / 2, text)
                for e in exp:
                    if e not in matched:
                        self.warn(at(e), at(e) + word / 2, 'no %s %s near word %d' % (name, kind, e))
            if line == CSYNC:
                for r, f in self.pulses(got):
                    self.put_ann(r, f, Ann.CSYNC, ['CSYNC %.1f words' % ((f - r) / word), 'CSYNC'])
            elif line in FIRE:
                for r, f in self.pulses(got):
                    us = (f - r) / float(self.samplerate) * 1e6
                    words = (f - r) / word
                    self.put_ann(r, f, Ann.FIRE, ['%s %.2f us (%.1f words)' % (name, us, words), '%.2f us' % us])
                    if us * 1e3 > PULSE_MAX_NS:
                        self.warn(r, f, '%s %.2f us, over the %.1f us limit' % (name, us, PULSE_MAX_NS / 1e3))
                    elif abs(words - self.pulse) > self.tol + 0.2:
                        self.warn(r, f, '%s pulse %.1f words, the pulse is %d' % (name, words, self.pulse))

        if nozzles:
            texts = ['%s %02X' % (c, nozzles[c]) if c in nozzles else '%s ??' % c for c in COLOURS]
            self.put_ann(at(self.slots[0][0]) if self.slots else start, at(self.slots[-1][1] + 1) if self.slots
                         else end, Ann.DATA, [' '.join(texts)])

    @staticmethod
    def pulses(got):
        out, rise = [], None
        for s, level in got:
            if level:
                rise = s
            elif rise is not None:
                out.append((rise, s))
                rise = None
        return out

    @staticmethod
    def level_at(before, edges, line, s):
        level = before.get(line, 0)
        for e, l, v in edges:
            if e > s:
                break
            if l == line:
                level = v
        return level
