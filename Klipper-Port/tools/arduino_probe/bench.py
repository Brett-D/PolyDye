"""Phase 2 bench tests: drives the PolyDye board's console and the Arduino Uno probe together.

Wiring: wiring.png (ribbon unplugged from J5, 1 kOhm in every probe wire). Upload arduino_probe.ino first.

  capture  Slow bus (20 kHz). Records one column on the Uno's D2..D7 and compares it word by word with the
           board's own `cart dump` of the same column. Capture set 1 also decodes the nozzle data from the
           DCLK edges. Move the wires between sets as shown in wiring.png.
             python bench.py --esp COM7 capture --set 1 --pattern walk
  timing   Full-speed bus. Measures the column period and pulse widths on D8.
             python bench.py --esp COM7 timing --line csync           (D8 on J5.6)
             python bench.py --esp COM7 timing --line dclk            (D8 on J5.14)
             python bench.py --esp COM7 timing --line f3 --live       (D8 on J5.7; arms the board, boost on)
             python bench.py --esp COM7 timing --line f5 --live       (D8 on J5.5)

The Uno's port is found automatically unless --uno is given.
"""
import argparse
import re
import sys
import time

import serial
import serial.tools.list_ports

PROMPT = "polydye> "
ANSI = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")

# Uno capture bit (D2..D7 = PIND bits 2..7) -> cartridge bus bit, per capture set (see wiring.png).
BUS = {"D1": 0, "D2": 1, "D3": 2, "CSYNC": 3, "S2": 4, "S4": 5, "S1": 6, "S5": 7, "DCLK": 8, "S3": 9}
SETS = {
    1: {2: "D1", 3: "D2", 4: "D3", 5: "CSYNC", 6: "DCLK", 7: "S1"},
    2: {2: "S2", 3: "S3", 4: "S4", 5: "S5", 6: "DCLK", 7: "S1"},
}


class Esp:
    def __init__(self, port):
        self.s = serial.Serial()
        self.s.port, self.s.baudrate, self.s.timeout = port, 115200, 0.05
        self.s.dtr = self.s.rts = False  # DTR/RTS drive IO0/EN through the FT232: keep the board running
        self.s.open()
        self.cmd("")

    def cmd(self, line, timeout=3.0):
        self.s.reset_input_buffer()
        self.s.write((line + "\r\n").encode())
        out, end, quiet = "", time.time() + timeout, None
        while time.time() < end:
            chunk = self.s.read(4096).decode("ascii", "replace")
            if chunk:
                out += ANSI.sub("", chunk)
                quiet = time.time()
            elif out.rstrip().endswith(PROMPT.strip()) and quiet and time.time() - quiet > 0.2:
                break
        return out

    def wait_run(self, timeout=30.0):
        end = time.time() + timeout
        while time.time() < end:
            if "idle" in self.cmd("cart wait 1000", 3):
                return
        raise RuntimeError("the board's run did not finish")


class Uno:
    def __init__(self, port):
        self.s = serial.Serial(port, 115200, timeout=0.1)  # opening the port resets the Uno
        if not self.read_until("ready", 5):
            raise RuntimeError(f"no 'PolyDye probe ready' banner on {port}: is arduino_probe.ino uploaded?")

    def read_until(self, marker, timeout):
        out, end = "", time.time() + timeout
        while time.time() < end:
            out += self.s.read(4096).decode("ascii", "replace")
            if marker in out:
                return out
        return None

    def start(self, line):
        self.s.reset_input_buffer()
        self.s.write((line + "\n").encode())
        if not self.read_until("armed", 2):
            raise RuntimeError("Uno did not arm")

    def result(self, until=None, timeout=15.0):
        out, end, last = "", time.time() + timeout, time.time()
        while time.time() < end:
            chunk = self.s.read(4096).decode("ascii", "replace")
            if chunk:
                out += chunk
                last = time.time()
                if until and until in out:
                    break
            elif out and not until and time.time() - last > 0.7:
                break
        return out


def find_uno():
    for p in serial.tools.list_ports.comports():
        if p.vid in (0x2341, 0x2A03, 0x1A86):  # Arduino, Arduino.org, CH340 clones
            return p.device
    raise SystemExit("Uno not found; pass --uno COMx")


def parse_dump(text):
    lines = text.splitlines()
    noz, words, mode = [], [], None
    for ln in lines:
        if ln.startswith("nozzle data"):
            mode = "noz"
        elif "live waveform" in ln:
            mode = "words"
        elif mode == "noz" and ln.startswith("  "):
            noz += [int(x, 16) for x in ln.split()]
        elif mode == "words" and re.fullmatch(r"[0-9a-f]{3}( [0-9a-f]{3})*", ln.strip()):
            words += [int(x, 16) for x in ln.split()]
    return noz, words


def decode_nozzles(samples):
    """samples: per-word dict of bus bits. Every DCLK edge latches one bit; a LOW D line means fire."""
    noz, edges, prev = [0] * 42, 0, 0
    for w in samples:
        clk = (w >> BUS["DCLK"]) & 1
        if clk != prev:
            packet, bit = divmod(edges, 8)
            if packet < 14:
                for c, name in enumerate(("D1", "D2", "D3")):
                    if not (w >> BUS[name]) & 1:
                        noz[c * 14 + packet] |= 1 << bit
            edges += 1
        prev = clk
    return noz, edges


def capture(esp, uno, args):
    lines = SETS[args.set]
    mask = sum(1 << BUS[n] for n in lines.values())
    print(f"capture set {args.set}: " + ", ".join(f"D{k}={v}" for k, v in lines.items()))
    esp.cmd("cart stop")
    esp.cmd("cart mode slow")
    esp.cmd(f"cart clock {args.hz}")
    noz, words = parse_dump(esp.cmd(f"cart dump {args.pattern}", 5))
    if not words:
        raise RuntimeError("could not read `cart dump` from the board")
    uno.start("c")
    esp.cmd(f"cart run {args.pattern} 1")
    text = uno.result(until="END", timeout=10 + len(words) / args.hz * 2)
    esp.wait_run()
    changes = [(int(t), int(v, 16)) for t, v in re.findall(r"^(\d+) ([0-9A-F]+)\s*$", text, re.M)]
    if not changes:
        print(text)
        raise RuntimeError("the Uno saw no changes (check wiring and that the board is in slow mode)")

    def to_bus(v):
        return sum(1 << BUS[name] for bit, name in lines.items() if (v >> bit) & 1)

    first = next(i for i, w in enumerate(words) if w & mask)
    tick_per_word = 1e6 / args.hz / 4.0
    samples, ci = [], 0
    for k in range(len(words)):
        t = (k - first + 0.5) * tick_per_word
        if t < 0:
            samples.append(0)
            continue
        while ci + 1 < len(changes) and changes[ci + 1][0] <= t:
            ci += 1
        samples.append(to_bus(changes[ci][1]))
    bad = [(k, words[k] & mask, samples[k]) for k in range(len(words)) if (words[k] & mask) != samples[k]]
    print(f"{len(changes)} changes captured, {len(words)} words compared, {len(bad)} mismatches")
    for k, want, got in bad[:10]:
        print(f"  word {k}: expected 0x{want:03x}, captured 0x{got:03x}")
    ok = not bad
    if args.set == 1:
        got_noz, edges = decode_nozzles(samples)
        same = got_noz == noz
        print(f"decoded {edges} DCLK edges; nozzle data from the capture "
              f"{'matches' if same else 'DIFFERS from'} the board's dump")
        ok = ok and same and edges == 112
    print("PASS" if ok else "FAIL")
    return ok


def timing(esp, uno, args):
    live = args.line in ("f3", "f5")
    if live and not args.live:
        raise SystemExit("F3/F5 need --live (the board arms itself for this test; ribbon must be unplugged)")
    esp.cmd("cart stop")
    status = esp.cmd("cart")
    m = re.search(r"fire pulse (\d+) words = (\d+) ns", status)
    fire_ns = int(m.group(2)) if m else None
    try:
        if live:
            esp.cmd("boost on")
            esp.cmd("cart mode live")
            token = re.search(r"cart arm (\d+)", esp.cmd("cart arm"))
            if not token or "ARMED" not in esp.cmd(f"cart arm {token.group(1)}"):
                raise RuntimeError("could not arm the board")
        else:
            esp.cmd("cart mode nofire")
        uno.start("w" if live else "r")
        esp.cmd(f"cart run all {args.columns} {args.period}")
        esp.wait_run()
        report = uno.result(timeout=5 + args.columns * args.period / 1e6)
    finally:
        if live:
            # Every exit after the boost went on, including a failed arm, turns it back off.
            esp.cmd("cart stop")
            esp.cmd("cart disarm")
            esp.cmd("cart mode nofire")
            esp.cmd("boost off")
    print(report.strip())
    expect = {"csync": 18, "dclk": 56, "f3": 14, "f5": 14}[args.line]
    print(f"expected: column period {args.period} us, {expect} rising edges per column"
          + (f", pulse width {fire_ns / 1000:.3f} us" if live and fire_ns else ""))
    count = re.search(r"(?:pulses|rising edges): (\d+)", report)
    per = re.search(r"edges per column \(complete ones\): (\d+)\.\.(\d+)", report)
    ok = bool(count and int(count.group(1)) > 0 and per and int(per.group(1)) == int(per.group(2)) == expect)
    print("PASS" if ok else "FAIL (no edges, or the wrong number per column: check D8's wire and J5 pin)")
    return ok


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--esp", default="COM7", help="PolyDye board console (FT232 on J1)")
    ap.add_argument("--uno", help="Arduino Uno port (default: auto-detect)")
    sub = ap.add_subparsers(dest="test", required=True)
    c = sub.add_parser("capture")
    c.add_argument("--set", type=int, choices=(1, 2), default=1)
    c.add_argument("--pattern", default="walk", help="all, walk, checker, nozzle:<n>")
    c.add_argument("--hz", type=int, default=20000, help="slow bus clock")
    t = sub.add_parser("timing")
    t.add_argument("--line", choices=("csync", "dclk", "f3", "f5"), required=True)
    t.add_argument("--period", type=int, default=1000, help="column period in us")
    t.add_argument("--columns", type=int, default=20)
    t.add_argument("--live", action="store_true", help="allow the F3/F5 test to arm the board")
    args = ap.parse_args()

    esp = Esp(args.esp)
    uno = Uno(args.uno or find_uno())
    ok = capture(esp, uno, args) if args.test == "capture" else timing(esp, uno, args)
    esp.cmd("cart mode sim")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
