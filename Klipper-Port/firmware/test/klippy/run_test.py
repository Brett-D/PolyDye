#!/usr/bin/env python3
"""Integration test: real klippy against two simulated MCUs (firmware/test/host/kl_sim).

The main [mcu] and [mcu polydye] are both kl_sim instances on pseudo-terminals, with kinematics: none. The test
loads the Klipper add-on and macros from a polydye-klipper checkout into klippy and checks connection,
clock-synced pass scheduling, error handling and shutdown propagation.

Usage: run_test.py --klipper ~/klipper --python ~/klippy-env/bin/python --sim build-host/kl_sim
                   [--addon ~/polydye-klipper]

This file is part of polydye-firmware. SPDX-License-Identifier: GPL-3.0-only (see NOTICE.md).
"""
import argparse
import json
import os
import pty
import re
import select
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import tty
import types
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
DEFAULT_ADDON = os.path.join(os.path.dirname(REPO), "polydye-klipper")
CLOCK_FREQ = 10000000
# Groups: layer, pass, columns, axis, print_time, clock, period, t0, run-up, toolhead x, toolhead y
PLAN_RE = (r"polydye: layer (\d+) pass (\d+): (\d+) columns along ([xy]), first at print_time ([\d.]+) "
           r"\(clock (\d+)\), period ([\d.]+) ticks, t0 ([\d.]+), run-up ([\d.]+) mm, "
           r"toolhead first column ([-\d.]+),([-\d.]+)")

PRINTER_CFG = """
[mcu]
serial: {tmp}/main
# kl_sim restarts on the reset command; a pseudo-terminal can't take the DTR pulse of Klipper's default Arduino reset.
restart_method: command

[mcu polydye]
serial: {tmp}/polydye
{mcu_options}
[printer]
kinematics: none
max_velocity: 500
max_accel: 3000

# Loaded with the steppers on a real printer; kinematics: none has none. toolhead_moves() reads the moves from it.
[motion_report]

[input_shaper]
shaper_type: mzv
shaper_freq_x: 50
shaper_freq_y: 40

[polydye]
pass_axis: {axis}
offset_x: {offset_x}
offset_y: {offset_y}
dpi: 600
pass_speed: 50
{extra}
[include {addon}/config/polydye_macros.cfg]
"""


class Klippy:
    def __init__(self, path, timeout=30.):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        # Before connecting: connect() itself blocks while the listener's backlog is full.
        self.sock.settimeout(timeout)
        try:
            self.sock.connect(path)
        except OSError:
            self.sock.close()
            raise
        self.buf = b""
        self.next_id = 1

    def _limit(self, deadline):
        """With a deadline (time.monotonic()), the next socket operation may use only the time left before it."""
        if deadline is not None:
            left = deadline - time.monotonic()
            if left <= 0:
                raise socket.timeout("no answer from klippy before the deadline")
            self.sock.settimeout(left)

    def call(self, method, params=None, deadline=None):
        req_id = self.next_id
        self.next_id += 1
        msg = json.dumps({"id": req_id, "method": method, "params": params or {}}).encode() + b"\x03"
        self._limit(deadline)
        self.sock.sendall(msg)
        while True:
            while b"\x03" not in self.buf:
                self._limit(deadline)
                data = self.sock.recv(65536)
                if not data:
                    raise RuntimeError("klippy closed the API socket")
                self.buf += data
            raw, _, self.buf = self.buf.partition(b"\x03")
            resp = json.loads(raw)
            if resp.get("id") == req_id:
                # A reply read late (say the test was descheduled in recv) still misses the deadline.
                if deadline is not None and time.monotonic() > deadline:
                    raise socket.timeout("klippy answered after the deadline")
                return resp

    def gcode(self, script):
        return self.call("gcode/script", {"script": script})

    def state(self, deadline=None):
        try:
            return self.call("info", deadline=deadline)["result"]["state"]
        except (KeyError, OSError, RuntimeError):
            return None


failures = []


def check(cond, what):
    print(("PASS  " if cond else "FAIL  ") + what)
    if not cond:
        failures.append(what)


def wait_for(fn, timeout, what):
    end = time.time() + timeout
    while time.time() < end:
        try:
            if fn():
                check(True, what)
                return True
        except (OSError, RuntimeError):
            pass
        time.sleep(0.2)
    check(False, what + " (timed out)")
    return False


def read(path):
    with open(path) as f:
        return f.read()


def connect(api, timeout=30.):
    """A connection to the klippy instance now serving the API socket. On a restart the old instance closes its
    clients before its listening socket, so a connection made in between waits on the dying instance and is then
    dropped. Only a connection that answers counts."""
    end = time.monotonic() + timeout
    while True:
        left = end - time.monotonic()
        if left <= 0:
            break
        try:
            # Connecting and the info probe each wait at most 5 s, and never past the deadline.
            k = Klippy(api, min(5., left))
        except OSError:
            time.sleep(0.2)
            continue
        if k.state(min(end, time.monotonic() + 5.)) is not None:
            k.sock.settimeout(30.)
            return k
        k.sock.close()
        time.sleep(0.2)
    # Recorded as a failure so the logs are kept.
    check(False, "the klippy API answers within %g s" % timeout)
    raise RuntimeError("klippy API did not answer")


def toolhead_moves(api, run):
    """run()'s result, and the toolhead's moves meanwhile from Klipper's motion_report/dump_trapq on a second API
    connection: [(start print time, end print time, start position, end position)], each a run of trapq segments in
    one direction (a G1 move's acceleration, cruise and deceleration)."""
    k2 = connect(api)
    segments, stop = {}, threading.Event()

    def reader():
        k2.sock.settimeout(0.2)
        while not stop.is_set():
            try:
                data = k2.sock.recv(65536)
            except socket.timeout:
                continue
            if not data:
                return
            k2.buf += data
            while b"\x03" in k2.buf:
                raw, _, k2.buf = k2.buf.partition(b"\x03")
                msg = json.loads(raw)
                if msg.get("q") == "trapq":
                    # A batch can repeat the last segment of the one before.
                    segments.update((round(s[0], 9), s) for s in msg["params"]["data"])
    try:
        resp = k2.call("motion_report/dump_trapq", {"name": "toolhead", "response_template": {"q": "trapq"}})
        if "error" in resp:
            raise RuntimeError("motion_report/dump_trapq: %s" % (resp["error"],))
        t = threading.Thread(target=reader, daemon=True)
        t.start()
        try:
            result = run()
            time.sleep(1.5)  # the last moves reach the dump in its next batch
        finally:
            stop.set()
            t.join(2.)
    finally:
        k2.sock.close()
    moves = []
    for t0, dt, v0, accel, start, way in (segments[key] for key in sorted(segments)):
        dist = (v0 + 0.5 * accel * dt) * dt
        end = [p + r * dist for p, r in zip(start, way)]
        if moves and abs(moves[-1][1] - t0) < 1e-6 and moves[-1][4] == way:
            moves[-1] = (moves[-1][0], t0 + dt, moves[-1][2], end, way)
        else:
            moves.append((t0, t0 + dt, start, end, way))
    return result, [m[:4] for m in moves]


def test_off(k):
    """A test ended as the add-on leaves it: live ink off and the boost on (as the stock firmware keeps it on)."""
    st = pd_status(k)
    return not st.get("live") and bool(st.get("boost"))


def pd_status(k):
    return k.call("objects/query", {"objects": {"polydye": None}})["result"]["status"]["polydye"]


class FakeDataPort(threading.Thread):
    """The board's data port on a pseudo-terminal (the simulator has none), as firmware/main/data_port.h describes it:
    HELLO, PUT, DELETE and CLEAR on a store of pass sizes, replies of type 0x80 (OK) or 0xFF (error) with the board's
    JSON (a request whose CRC doesn't match is refused); a colour cartridge, 8 MB free. Keeps the frames it got. It holds the terminal's other end open, so the
    add-on can open and close it for each request."""

    def __init__(self):
        threading.Thread.__init__(self, daemon=True)
        self.master, self.slave = pty.openpty()
        tty.setraw(self.slave)
        self.path = os.ttyname(self.slave)
        self.frames = []  # (type, payload)
        self.store = {}  # (layer, pass): columns
        self.stopping = threading.Event()

    def reply(self, ftype, payload):
        """(reply type, JSON) for a request, like the board's."""
        if ftype == 0x01:
            return 0x80, {"protocol": 2, "firmware": "fake", "nozdata_size": 42, "cart": "color",
                          "passes": len(self.store), "max_passes": 1024, "free": 8000000, "partition": "ota_0",
                          "app_state": "valid", "rolled_back": None}
        if ftype == 0x10 and len(payload) >= 8:
            layer, n, cart, _, columns = struct.unpack("<HHBBH", payload[:8])
            if len(payload) != 8 + columns * 42:
                return 0xFF, {"error": "length doesn't match the column count"}
            if columns == 0:
                return 0xFF, {"error": "a pass needs at least one column"}
            if cart > 1:  # colour 0, black 1
                return 0xFF, {"error": "unknown cartridge type"}
            self.store[(layer, n)] = columns
            return 0x80, {"stored": [layer, n], "columns": columns}
        if ftype == 0x11 and len(payload) == 4:
            key = struct.unpack("<HH", payload)
            if self.store.pop(key, None) is None:
                return 0xFF, {"error": "no such pass"}
            return 0x80, {}
        if ftype == 0x12:
            deleted = len(self.store)
            self.store.clear()
            return 0x80, {"deleted": deleted}
        return 0xFF, {"error": "unknown request 0x%02x" % (ftype,)}

    def run(self):
        buf = b""
        while not self.stopping.is_set():
            if not select.select([self.master], [], [], 0.2)[0]:
                continue
            try:
                buf += os.read(self.master, 65536)
            except OSError:
                continue
            while True:
                k = buf.find(b"PD")
                if k < 0 or len(buf) < k + 8:
                    buf = buf[max(k, len(buf) - 1):] if k < 0 else buf[k:]
                    break
                ftype, seq, length = struct.unpack("<BBI", buf[k + 2:k + 8])
                if len(buf) < k + 12 + length:
                    buf = buf[k:]
                    break
                payload = buf[k + 8:k + 8 + length]
                crc = struct.unpack("<I", buf[k + 8 + length:k + 12 + length])[0]
                good = crc == zlib.crc32(payload, zlib.crc32(buf[k + 2:k + 8])) & 0xffffffff
                buf = buf[k + 12 + length:]
                if good:
                    self.frames.append((ftype, payload))
                    rtype, answer = self.reply(ftype, payload)
                else:  # like the board: refused, nothing stored
                    rtype, answer = 0xFF, {"error": "CRC mismatch"}
                body = json.dumps(answer).encode()
                head = struct.pack("<BBI", rtype, seq, len(body))
                os.write(self.master, b"PD" + head + body + struct.pack("<I", zlib.crc32(body, zlib.crc32(head))))

    def close(self):
        self.stopping.set()
        self.join(2.)
        os.close(self.master)
        os.close(self.slave)


def colour_gcode(layers=5, colour_from=2):
    """Orca-like G-code: a 10 x 10 mm block at X 95-105, Y 95-105, white (T0) but for a band along its -Y edge from
    layer `colour_from` on: magenta (T1), and blue (T2: cyan and magenta, sweeps split by fire line) on the top layer."""
    g = ["; generated by OrcaSlicer 2.5.0", "; EXECUTABLE_BLOCK_START",
         "EXCLUDE_OBJECT_DEFINE NAME=cube CENTER=100,100", "G90", "M83"]

    def lines(ys):
        for k, y in enumerate(ys):
            a, b = (95.2, 104.8) if k % 2 == 0 else (104.8, 95.2)
            g.extend(["G1 X%.3f Y%.3f F12000" % (a, y), "G1 X%.3f Y%.3f E.5" % (b, y)])
    for n in range(layers):
        g += [";LAYER_CHANGE", ";Z:%g" % (0.2 * (n + 1),), ";HEIGHT:0.2", "G1 Z%g F600" % (0.2 * (n + 1),),
              "EXCLUDE_OBJECT_START NAME=cube", "T0", ";TYPE:Sparse infill", ";WIDTH:0.42"]
        lines([97.0 + 0.4 * k for k in range(20)])
        g += ["T%d" % (0 if n < colour_from else 2 if n == layers - 1 else 1,), ";TYPE:Outer wall", ";WIDTH:0.42"]
        lines([95.2 + 0.4 * k for k in range(4)])
        g.append("EXCLUDE_OBJECT_END NAME=cube")
    g += ["; EXECUTABLE_BLOCK_END", "", "; CONFIG_BLOCK_START", "; filament_colour = #FFFFFF;#FF00FF;#0000FF",
          "; enable_prime_tower = 0", "; change_filament_gcode = ", "; nozzle_temperature = 210,210,210",
          "; CONFIG_BLOCK_END"]
    return [line + "\n" for line in g]


def make_job(addon, tmp):
    """A colour print for the test: colour_gcode() through the add-on's polydye_post.py (at this test's dpi of 600),
    with the extrusion taken out (kinematics: none has no extruder). Returns the G-code's path, the board passes its
    job prints ((layer, pass number, columns), in order: a job pass split by fire line is two), the nozzle data each
    should go up with (no colour registration or skew), and its bursts, warm-ups (None: an add-on from before them)
    and primes; None (and why) without the post-processor or numpy. Its warm-ups are 0.5 s, like the test's automatic
    one."""
    sys.modules.setdefault("mcu", types.ModuleType("mcu"))
    for sub in ("scripts", "klipper"):
        sys.path.insert(0, os.path.join(addon, sub))
    try:
        import polydye
        import polydye_post
    except ImportError as e:
        return None, str(e)
    if not hasattr(polydye, "job_load"):
        return None, "the add-on has no ink jobs"
    if polydye_post.np is None:
        return None, "polydye_post.py needs numpy"
    opts = polydye_post.options(["--dpi", "600", "--dry", "0.5", "--retract", "0", "--edge-margin", "0", "--prewarm",
                                 "0.5", "x.gcode"])
    out, summary = polydye_post.process(colour_gcode(), opts)
    lines = []
    for line in out:
        if line.startswith("G1 "):
            words = [w for w in line.split(";", 1)[0].split() if not w.upper().startswith("E")]
            if not any(w[0].upper() in "XYZ" for w in words[1:]):
                continue
            line = " ".join(words) + "\n"
        lines.append(line)
    os.makedirs(os.path.join(tmp, "gcodes"))
    path = os.path.join(tmp, "gcodes", "colour.gcode")
    with open(path, "w") as f:
        f.writelines(lines)
    header, records = polydye.job_load(path)
    passes, data = [], []
    with open(path, "rb") as f:
        for rec in records:
            planes = polydye.job_record_data(f, rec)
            if hasattr(polydye, "job_pass_parts"):
                parts = polydye.job_pass_parts(planes, rec['colours'], rec['columns'], rec['dir'])
            else:
                parts = [(0,) + polydye.job_pass_data(planes, rec['colours'], rec['columns'], rec['dir'])]
            for offset, built, columns, _ in parts:
                passes.append((rec['layer'], rec['pass'] | offset, columns))
                data.append(built)
    return {'path': path, 'passes': passes, 'data': data, 'prewarms': header['prewarms'], 'primes': header['primes'],
            'warms': header.get('warms'), 'summary': summary}, None


def closed_within(k, timeout):
    """True if klippy closes this API connection within timeout seconds."""
    k.sock.settimeout(timeout)
    try:
        while k.sock.recv(65536):
            pass
        return True
    except OSError:
        return False


def addon_mcu_options(addon):
    """The [mcu polydye] options the add-on's polydye-toggle.sh writes into polydye-active.cfg besides serial:, so the
    test runs the section an install gets."""
    text = read(os.path.join(addon, "scripts", "polydye-toggle.sh"))
    m = re.search(r"^\[mcu polydye\]\n(.*?)\n\n", text, re.M | re.S)
    lines = m.group(1).splitlines() if m else []
    return "".join(ln + "\n" for ln in lines if ln and not ln.startswith(("#", "serial:")))


def noise_test(k, klippy_log, sim_log, permille):
    """--noise: the board's link drops or damages bytes both ways. klippy got through identify and configuration over it
    (it is ready); now every query must still be answered, without an MCU shutdown, while klippy retransmits what the
    board NAKs or never acknowledges and discards the board's damaged blocks."""
    answered = sum("error" not in k.gcode("POLYDYE_STATUS") for _ in range(100))
    check(answered == 100, "100 POLYDYE_STATUS over a link losing or damaging %d bytes in 1000: %d answered"
          % (permille, answered))
    for script in ("POLYDYE_ENABLE LIVE=0", "POLYDYE_DISABLE", "POLYDYE_CARTRIDGE PULSE=7"):
        r = k.gcode(script)
        check("error" not in r, "%s over the noisy link: %s" % (script, r.get("error")))
    time.sleep(6.)  # the MCU's stats (last_stats) update every 5 s
    stats = k.call("objects/query", {"objects": {"mcu polydye": ["last_stats"]}})["result"]["status"]
    stats = stats["mcu polydye"]["last_stats"]
    retransmit, invalid = stats.get("bytes_retransmit", 0), stats.get("bytes_invalid", 0)
    noise = re.findall(r"NOISE in drop=(\d+) flip=(\d+) out drop=(\d+) flip=(\d+)", read(sim_log))
    hits = [int(v) for v in noise[-1]] if noise else [0, 0, 0, 0]
    check(min(hits) > 0, "the simulator dropped and damaged bytes both ways (in drop/flip, out drop/flip: %s)" % hits)
    check(retransmit > 0 and invalid > 0, "klippy retransmitted (%d bytes) and discarded damaged blocks (%d bytes)"
          % (retransmit, invalid))
    check(k.state() == "ready" and "MCU 'polydye' shutdown" not in read(klippy_log),
          "no MCU shutdown and klippy still ready (%s)" % (k.state(),))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--klipper", required=True)
    ap.add_argument("--python", required=True, help="python with klippy's requirements")
    ap.add_argument("--sim", required=True, help="path to the kl_sim binary")
    ap.add_argument("--addon", default=DEFAULT_ADDON, help="polydye-klipper checkout (default: next to this repo)")
    ap.add_argument("--keep", action="store_true", help="keep the temp directory")
    ap.add_argument("--sync-wait", type=float, default=10., help="seconds to let clock sync settle")
    ap.add_argument("--require-job", action="store_true",
                    help="fail if the colour print (POLYDYE_JOB) can't run: no post-processor in the add-on, or numpy")
    ap.add_argument("--noise", type=int, default=0, metavar="PERMILLE",
                    help="only the noisy-link test: the polydye board's simulator drops or damages that many bytes in "
                         "a thousand, both ways (kl_sim --noise), and klippy must keep the link")
    ap.add_argument("--max-error-us", type=float, default=1000.,
                    help="allowed scheduling error vs the true clock (WSL/CI scheduling noise dominates)")
    args = ap.parse_args()
    addon = os.path.abspath(args.addon)
    if not os.path.isfile(os.path.join(addon, "klipper", "polydye.py")):
        ap.error("polydye-klipper not found at %s (use --addon)" % addon)
    addon_src = read(os.path.join(addon, "klipper", "polydye.py"))
    if "POLYDYE_STOCK_ONLY" not in addon_src:
        ap.error("this board firmware is stock-only (POLYDYE_STOCK_ONLY): test it with the polydye-klipper add-on from "
                 "the same cleanup, not the older one at %s" % addon)
    # The board powers up with the stock firmware's setup (color_b_late, 6 words, the stock clock). A 7-word pulse shows
    # that the configuration reaches it; bus_clock: stock is the only clock left and changes nothing. The automatic
    # warm-up is shortened to 0.5 s (1969 columns of 1 word every 254 us) and the head goes cold after 5 s, so the
    # test sees it without waiting minutes.
    polydye_extra = "pulse_words: 7\nbus_clock: stock\n"
    auto_warm = "warm_idle_time" in addon_src
    if auto_warm:
        polydye_extra += "warm_seconds: 0.5\nwarm_idle_time: 5\n"
    mcu_options = addon_mcu_options(addon)

    tmp = tempfile.mkdtemp(prefix="pd-klippy-")
    # A colour print sliced and post-processed like OrcaSlicer's: its passes go on the simulated board from the start
    # (it has no data port), the fake data port gets the uploads.
    job, why = make_job(addon, tmp)
    if job is None:
        check(not args.require_job, "the colour print (POLYDYE_JOB) can run: %s" % (why,))
        print("SKIP  the colour print (POLYDYE_JOB): %s" % (why,))
    fakes = []
    # Klipper loads the add-on from klippy/extras. Move any existing entry (an installed add-on or local work)
    # aside for the test and put it back afterwards. Setup runs under the cleanup guard, which undoes only the
    # steps that completed.
    extra = os.path.join(args.klipper, "klippy", "extras", "polydye.py")
    saved = os.path.join(tmp, "extras-polydye.py.saved")
    linked = False
    procs = []
    try:
        if os.path.lexists(extra):
            shutil.move(extra, saved)
        os.symlink(os.path.join(addon, "klipper", "polydye.py"), extra)
        linked = True

        cfg = os.path.join(tmp, "printer.cfg")
        with open(cfg, "w") as f:
            f.write(PRINTER_CFG.format(tmp=tmp, addon=addon, axis="y", offset_x=-0.2, offset_y=-77.7,
                                       mcu_options=mcu_options, extra=polydye_extra))
        sim_log = os.path.join(tmp, "polydye-sim.log")
        fault_file = os.path.join(tmp, "spit-fault")  # makes the simulated board's next spit test fault
        clock_fault_file = os.path.join(tmp, "clock-fault")  # its next spit test measures a wrong bus clock
        procs.append(subprocess.Popen([args.sim, os.path.join(tmp, "main"),
                                       "--log", os.path.join(tmp, "main-sim.log")]))
        # A 3 s signal-check hold stands in for the board's 5 minutes.
        procs.append(subprocess.Popen([args.sim, os.path.join(tmp, "polydye"), "--log", sim_log, "--level-timeout", "3",
                                       "--fault-file", fault_file, "--clock-fault-file", clock_fault_file,
                                       "--pass", "0:0:600:0", "--pass", "0:1:300:0", "--pass", "1:0:20:0"]
                                      + (["--noise", str(args.noise)] if args.noise else [])
                                      + [a for p in (job['passes'] if job else ())
                                         for a in ("--pass", "%d:%d:%d:0" % p)]))
        time.sleep(0.5)
        api = os.path.join(tmp, "klippy.sock")
        klippy_log = os.path.join(tmp, "klippy.log")
        procs.append(subprocess.Popen([args.python, os.path.join(args.klipper, "klippy", "klippy.py"), cfg,
                                       "-a", api, "-l", klippy_log]))

        k = connect(api)
        if not wait_for(lambda: k.state() == "ready", 60., "klippy reaches ready with [mcu polydye]"):
            return 1
        log = read(klippy_log)
        check("Loaded MCU 'polydye'" in log and "esp32s3-polydye" in log, "klippy identified the polydye MCU")
        check("Configured MCU 'polydye'" in log, "klippy configured the polydye MCU")
        if args.noise:
            noise_test(k, klippy_log, sim_log, args.noise)
            return 1 if failures else 0

        r = k.gcode("POLYDYE_STATUS")
        check("error" not in r, "POLYDYE_STATUS answers")
        if "def _report_boot" in addon_src:
            # On connect the add-on logs why the board last reset (polydye_query_boot): the simulator's power-on, seconds
            # ago (its uptime counts from its own start, not the host's).
            wait_for(lambda: re.search(r"polydye: PolyDye board: up \d{1,2} s since a power-on reset \(boot 1 since "
                                       r"power-on\); since then USB dropped 0 times", read(klippy_log)), 5.,
                     "the add-on logs the board's reset reason and uptime on connect")
        r = k.gcode("PD_STATUS")
        check("error" not in r, "PD_STATUS macro from polydye_macros.cfg runs: %s" % r.get("error"))
        check(pd_status(k).get("board_soft_reset") is True, "the add-on sees that the board resets in place")
        wait_for(lambda: "PULSE 7" in read(sim_log), 5., "pulse_words: 7 sent to the board")
        wait_for(lambda: pd_status(k).get("pulse_words") == 7 and pd_status(k).get("pulse_us") == 2.45
                 and pd_status(k).get("cartridge_template") == "color_b_late"
                 and pd_status(k).get("bus_clock") == "stock", 5.,
                 "status reports color_b_late, the 7-word (2.45 us) pulse and the stock clock")
        check("TEMPLATE" not in read(sim_log) and "CLOCK_REMOVED" not in read(sim_log),
              "the board keeps its stock template, and only the stock clock is asked for")
        r = k.gcode("POLYDYE_CARTRIDGE PULSE=13")
        check("error" in r and k.state() == "ready", "PULSE=13 is out of range: a G-code error")

        r = k.gcode("POLYDYE_ENABLE LIVE=0")
        check("error" not in r, "POLYDYE_ENABLE LIVE=0")
        wait_for(lambda: "MODE boost=1 live=0" in read(sim_log), 5., "boost on, dry run, reached the MCU")
        # The board takes settings with the boost on, but not with live ink on.
        r = k.gcode("POLYDYE_ENABLE LIVE=1")
        check("error" not in r, "POLYDYE_ENABLE LIVE=1: %s" % r.get("error"))
        r = k.gcode("POLYDYE_CARTRIDGE TEMPLATE=black_b")
        check("error" in r and "turn PolyDye off" in r["error"]["message"] and k.state() == "ready",
              "template change with live ink on is a G-code error, not a shutdown")
        r = k.gcode("POLYDYE_CARTRIDGE PULSE=8")
        check("error" in r and "turn PolyDye off" in r["error"]["message"] and k.state() == "ready",
              "pulse change with live ink on is a G-code error, not a shutdown")
        r = k.gcode("POLYDYE_ENABLE LIVE=0")
        wait_for(lambda: "error" not in r and not pd_status(k).get("live"), 5., "back to the dry run")
        r = k.gcode("POLYDYE_NUDGE TRIM=0.25")
        check("error" not in r, "POLYDYE_NUDGE TRIM=0.25: %s" % r.get("error"))

        # Klipper's clock sync starts from a few samples; give it time to settle like a real print start would.
        time.sleep(args.sync_wait)
        r = k.gcode("POLYDYE_PASS LAYER=0 PASS=0 X=100 Y=40 DIR=1\n"
                    "POLYDYE_PASS LAYER=0 PASS=1 X=104 Y=65.36 DIR=-1\n"
                    "M400")
        check("error" not in r, "two passes in opposite directions run without errors: %s" % r.get("error"))
        time.sleep(0.3)
        sim = read(sim_log)
        sched = re.findall(r"SCHEDULE layer=(\d+) pass=(\d+) start=(\d+) period=(\d+) frac=(\d+) columns=(\d+)", sim)
        starts = re.findall(r"PASS_START layer=(\d+) pass=(\d+) sched=(\d+) actual=(\d+) live=(\d)", sim)
        check(len(sched) == 2 and len(starts) == 2, "both passes scheduled and started on the MCU")
        if len(sched) == 2:
            # 600 dpi at 50 mm/s: 0.04233 mm / 50 mm/s = 846.67 us = 8466.67 ticks. Klipper slews a secondary
            # MCU's clock slightly to correct offset errors.
            for s in sched:
                period = int(s[3]) + int(s[4]) / 65536.
                ppm = (period / (25.4 / 600 / 50 * CLOCK_FREQ) - 1.) * 1e6
                check(abs(ppm) < 200., "pass %s/%s column period %.3f ticks (%+.0f ppm)" % (s[0], s[1], period, ppm))
        check("SPIT" not in sim, "dry-run passes don't warm the head")
        for s in starts:
            late_us = (int(s[3]) - int(s[2])) / (CLOCK_FREQ / 1e6)
            check(0 <= late_us < 3000, "pass %s/%s started %.0f us after its scheduled clock (sim granularity 1 ms)"
                  % (s[0], s[1], late_us))
            check(s[4] == "0", "dry run: live=0")
        log = read(klippy_log)
        plans = re.findall(PLAN_RE, log)
        check(len(plans) == 2, "klippy logged both pass plans")
        if plans:
            # mzv at 40 Hz lasts 0.75/(40*sqrt(1-0.1^2)) s; run-up = v^2/2a + v*settle + 1 mm.
            expect = 50 * 50 / 6000. + 50 * (0.75 / (40 * (1 - 0.1 ** 2) ** .5)) + 1.
            run_up = float(plans[0][8])
            check(abs(run_up - expect) < 0.01, "run-up %.3f mm includes the shaper settle time (%.3f)"
                  % (run_up, expect))
            t_first, t0 = float(plans[0][4]), float(plans[0][7])
            expect_dt = 50 / 3000. + (run_up - 50 * 50 / 6000.) / 50
            check(abs((t_first - t0) - expect_dt) < 2e-5, "first column %.5f s after the pass starts moving"
                  " (expected %.5f)" % (t_first - t0, expect_dt))
            # Bed (100, 40) with the cartridge at (-0.2, -77.7) from the nozzle -> toolhead (100.2, 117.7).
            check(plans[0][3] == "y" and abs(float(plans[0][9]) - 100.2) < 1e-3
                  and abs(float(plans[0][10]) - 117.7) < 1e-3,
                  "Y pass: toolhead at %s,%s for the first column" % (plans[0][9], plans[0][10]))
        if len(plans) == 2:
            # Reverse pass at bed (104, 65.36) -> toolhead (104.2, 143.06), moved 0.25 mm along Y by the trim.
            check(abs(float(plans[1][9]) - 104.2) < 1e-3 and abs(float(plans[1][10]) - 143.31) < 1e-3,
                  "direction trim moves the reverse pass: toolhead at %s,%s (expected 104.2,143.31)"
                  % (plans[1][9], plans[1][10]))
        if plans and len(sched) == 2:
            check(int(plans[0][5]) & 0xffffffff == int(sched[0][2]) & 0xffffffff,
                  "MCU received the clock klippy computed")
            # Both simulators run on the host's CLOCK_MONOTONIC_RAW and the main MCU defines print_time as
            # clock / CLOCK_FREQ, so the true polydye clock for print time T is exactly T * CLOCK_FREQ. This measures
            # the end-to-end scheduling error that would misplace ink (on real hardware it can't be seen directly).
            for plan, s in zip(plans, sched):
                columns, t_first = int(plan[2]), float(plan[4])
                period = int(s[3]) + int(s[4]) / 65536.
                err_first = (int(plan[5]) - t_first * CLOCK_FREQ) / (CLOCK_FREQ / 1e6)
                t_last = t_first + (columns - 1) * (25.4 / 600 / 50)
                err_last = (int(plan[5]) + (columns - 1) * period - t_last * CLOCK_FREQ) / (CLOCK_FREQ / 1e6)
                check(abs(err_first) < args.max_error_us and abs(err_last) < args.max_error_us,
                      "pass %s/%s timing error vs true clock: first column %+.1f us, last %+.1f us (%.2f / %.2f um "
                      "at 50 mm/s)" % (plan[0], plan[1], err_first, err_last, err_first * 0.05, err_last * 0.05))

        r = k.gcode("POLYDYE_STATUS")
        st = k.call("objects/query", {"objects": {"polydye": None}})["result"]["status"]["polydye"]
        check(st.get("passes") == 2 and st.get("boost") is True, "status reports 2 passes, boost on: %s" % st)
        r = k.gcode("POLYDYE_NUDGE X=0.1 Y=-0.2")
        st = pd_status(k)
        check("error" not in r and abs(st["offset_x"] + 0.3) < 1e-9 and abs(st["offset_y"] + 77.5) < 1e-9
              and abs(st["direction_trim"] - 0.25) < 1e-9,
              "moving the ink +0.1 X, -0.2 Y gives offsets %s, %s" % (st.get("offset_x"), st.get("offset_y")))
        r = k.gcode("POLYDYE_NUDGE X=6")
        check("error" in r, "a nudge over 5 mm is refused")
        r = k.gcode("POLYDYE_OFFSET X=10 Y=bad")
        check("error" in r and abs(pd_status(k)["offset_x"] + 0.3) < 1e-9,
              "POLYDYE_OFFSET with a bad value changes nothing")

        # Calibration readings: the alignment page's (POLYDYE_ALIGN) and the offset print's ticks, then storing them in
        # polydye.cfg next to printer.cfg. The prints themselves need the data port, which the simulation hasn't got.
        r = k.gcode("POLYDYE_ALIGN")
        check("error" in r and "alignment page's readings" in r["error"]["message"], "POLYDYE_ALIGN needs readings")
        r = k.gcode("POLYDYE_ALIGN CYAN=-11.3 YELLOW=9 DIRECTION=-6.75 CYAN_X=1 SAVE=0")
        st = pd_status(k)
        reg = tuple(st.get(key) for key in ("cyan_columns", "cyan_positions", "yellow_columns", "yellow_positions"))
        check("error" not in r and reg == (-34, 1, 27, 0) and abs(st["direction_trim"] + 0.3215) < 1e-9,
              "POLYDYE_ALIGN corrects the colour registration %s and the trim %s" % (reg, st.get("direction_trim")))
        # Ticks of 3 nozzle positions in X (nozzle_dpi 300) and 0.24 mm in Y in whole columns: 6 at this dpi of 600.
        r = k.gcode("POLYDYE_OFFSET X_TICK=2 Y_TICK=-1 SAVE=0")
        st = pd_status(k)
        check("error" not in r and abs(st["offset_x"] + 0.808) < 1e-9 and abs(st["offset_y"] + 77.246) < 1e-9,
              "the offset print's ticks move the ink: offsets %s, %s" % (st.get("offset_x"), st.get("offset_y")))
        with open(os.path.join(tmp, "polydye.cfg"), "w") as f:
            f.write("[polydye]\npass_axis: y\noffset_x: 1  # measured\noffset_y: 2\n")
        r = k.gcode("POLYDYE_SAVE")
        stored = read(os.path.join(tmp, "polydye.cfg"))
        check("error" not in r and stored == "[polydye]\ndirection_trim: -0.3215\ncyan_columns: -34\ncyan_positions: 1\n"
              "yellow_columns: 27\npass_axis: y\noffset_x: -0.808  # measured\noffset_y: -77.246\n",
              "POLYDYE_SAVE stores the values in polydye.cfg: %r" % (stored,))
        r = k.gcode("POLYDYE_ALIGN_PRINT")
        check("error" in r and "set data_port" in r["error"]["message"], "POLYDYE_ALIGN_PRINT needs the data port")
        r = k.gcode("POLYDYE_OFFSET_PRINT")
        check("error" in r and "no [extruder]" in r["error"]["message"], "POLYDYE_OFFSET_PRINT needs an extruder")
        if "def cmd_POLYDYE_TEST_PAGE" in addon_src:
            # Past the checks against the board's own warm-up limits and spit patterns, to the data port the page goes
            # up through.
            r = k.gcode("POLYDYE_TEST_PAGE")
            check("error" in r and "POLYDYE_TEST_PAGE: set data_port" in r["error"]["message"],
                  "POLYDYE_TEST_PAGE needs the data port: %s" % (r.get("error"),))
        if "def cmd_POLYDYE_CONTACT_CHECK" in addon_src:
            r = k.gcode("POLYDYE_CONTACT_CHECK")
            check("error" in r and "POLYDYE_CONTACT_CHECK: set data_port" in r["error"]["message"],
                  "POLYDYE_CONTACT_CHECK needs the data port: %s" % (r.get("error"),))
        check(k.state() == "ready", "the calibration commands' errors don't shut Klipper down")
        k.gcode("POLYDYE_OFFSET X=-0.3 Y=-77.5 TRIM=0.25 CYAN_COLUMNS=0 CYAN_POSITIONS=0 YELLOW_COLUMNS=0")

        r = k.gcode("POLYDYE_PASS LAYER=9 PASS=9 X=100 Y=40")
        check("error" in r and "has not been uploaded" in r["error"]["message"], "missing pass is a G-code error")
        check(k.state() == "ready", "missing pass doesn't shut Klipper down")

        # Passes along X (cartridge to the right of the nozzle): same MCU, new [polydye] settings via RESTART.
        with open(cfg, "w") as f:
            f.write(PRINTER_CFG.format(tmp=tmp, addon=addon, axis="x", offset_x=64.0, offset_y=0.0,
                                       mcu_options=mcu_options, extra=polydye_extra))
        k.gcode("RESTART")
        time.sleep(1.)
        k = connect(api)
        wait_for(lambda: k.state() == "ready", 60., "ready after RESTART with pass_axis: x")
        r = k.gcode("POLYDYE_PASS LAYER=0 PASS=0 X=100 Y=40 DIR=-1\nM400")
        check("error" not in r, "X pass runs: %s" % r.get("error"))
        plans = re.findall(PLAN_RE, read(klippy_log))
        if plans:
            p = plans[-1]
            check(p[3] == "x" and abs(float(p[9]) - 36.0) < 1e-3 and abs(float(p[10]) - 40.0) < 1e-3,
                  "X pass: toolhead at %s,%s for the first column (expected 36,40)" % (p[9], p[10]))
        wait_for(lambda: len(re.findall(r"PASS_START", read(sim_log))) == 3, 5., "X pass started on the MCU")

        r = k.gcode("POLYDYE_DISABLE")
        wait_for(lambda: "MODE boost=0 live=0" in read(sim_log), 5., "POLYDYE_DISABLE turns the boost off")
        r = k.gcode("POLYDYE_CARTRIDGE TEMPLATE=black_b")
        check("error" not in r, "POLYDYE_CARTRIDGE TEMPLATE=black_b while off: %s" % r.get("error"))
        wait_for(lambda: "TEMPLATE 3" in read(sim_log) and pd_status(k).get("cartridge_template") == "black_b",
                 5., "the board switched to black_b")
        r = k.gcode("POLYDYE_CARTRIDGE TEMPLATE=color_b_late PULSE=8")
        check("error" not in r, "POLYDYE_CARTRIDGE TEMPLATE=color_b_late PULSE=8 while off: %s" % r.get("error"))
        wait_for(lambda: "TEMPLATE 4" in read(sim_log) and "PULSE 8" in read(sim_log)
                 and pd_status(k).get("pulse_words") == 8 and pd_status(k).get("cartridge_template") == "color_b_late",
                 5., "the board switched back to color_b_late, 8 words")
        k.gcode("POLYDYE_CARTRIDGE PULSE=7")
        wait_for(lambda: pd_status(k).get("pulse_words") == 7, 5., "back to 7 words")
        if "def cmd_POLYDYE_FIRE_GAP_TEST" in addon_src:
            # The fire gap, in whole bus words: passes run with it, and it can't change with live ink on.
            r = k.gcode("POLYDYE_CARTRIDGE GAP=7")
            check("error" not in r, "POLYDYE_CARTRIDGE GAP=7 while off: %s" % r.get("error"))
            wait_for(lambda: "FIRE_GAP 20" in read(sim_log) and pd_status(k).get("fire_gap_words") == 20
                     and pd_status(k).get("fire_gap_us") == 7.0 and pd_status(k).get("fire_gap_max") == 48, 5.,
                     "the board took a 20-word (7 us) fire gap, in status with its longest")
            r = k.gcode("POLYDYE_CARTRIDGE GAP=17")
            check("error" in r and "at most 16.80 us" in r["error"]["message"] and k.state() == "ready",
                  "GAP=17 is over the board's longest: a G-code error")
            k.gcode("POLYDYE_ENABLE LIVE=1")
            r = k.gcode("POLYDYE_CARTRIDGE GAP=0")
            check("error" in r and "turn PolyDye off" in r["error"]["message"] and k.state() == "ready"
                  and "FIRE_GAP 0" not in read(sim_log), "a gap change with live ink on is a G-code error")
            k.gcode("POLYDYE_ENABLE LIVE=0")
            mark = len(read(sim_log))
            r = k.gcode("POLYDYE_PASS LAYER=0 PASS=0 X=100 Y=40 DIR=-1\nM400")
            check("error" not in r, "a dry-run pass at the fire gap: %s" % r.get("error"))
            wait_for(lambda: re.search(r"PASS_START layer=0 pass=0 .* live=0 template=4 pulse=7 clock=1 gap=20\n",
                                       read(sim_log)[mark:]), 5., "the pass ran at the fire gap")
            k.gcode("POLYDYE_DISABLE")
            r = k.gcode("POLYDYE_CARTRIDGE GAP=0")
            wait_for(lambda: "error" not in r and "FIRE_GAP 0" in read(sim_log)
                     and pd_status(k).get("fire_gap_words") == 0, 5., "back to the stock timing")
        # Settings removed in the stock-only cleanup: the add-on refuses them before anything reaches the board.
        mark = len(read(sim_log))
        for cmd in ("POLYDYE_CARTRIDGE TEMPLATE=color_a", "POLYDYE_CARTRIDGE TEMPLATE=color_b",
                    "POLYDYE_CARTRIDGE TEMPLATE=deskjet", "POLYDYE_CARTRIDGE CLOCK=ours",
                    "POLYDYE_CARTRIDGE CLOCK=half"):
            r = k.gcode(cmd)
            msg = r.get("error", {}).get("message", "")
            check("removed" in msg and k.state() == "ready", "%s is refused as removed: %s" % (cmd, msg))
        check("TEMPLATE" not in read(sim_log)[mark:] and "CLOCK" not in read(sim_log)[mark:],
              "nothing removed reached the board")
        r = k.gcode("POLYDYE_CARTRIDGE CLOCK=stock")
        check("error" not in r and pd_status(k).get("bus_clock") == "stock",
              "CLOCK=stock, the only clock, is accepted: %s" % r.get("error"))

        r = k.gcode("POLYDYE_LEVEL LINE=S1")
        check("error" in r and "boost on first" in r["error"]["message"] and k.state() == "ready",
              "signal check with the boost off is a G-code error, not a shutdown")
        r = k.gcode("POLYDYE_LEVEL LINE=PWRA")
        check("error" in r and "never driven" in r["error"]["message"], "the fire lines are refused")
        k.gcode("POLYDYE_ENABLE LIVE=0")
        r = k.gcode("POLYDYE_LEVEL LINE=S1 STATE=high")
        check("error" not in r, "POLYDYE_LEVEL LINE=S1 STATE=high: %s" % r.get("error"))
        wait_for(lambda: "LEVEL line=6 state=1" in read(sim_log)
                 and (pd_status(k).get("level") or {}).get("line") == "S1", 5., "S1 (bus bit 6) held, in status")
        wait_for(lambda: "LEVEL off (timeout)" in read(sim_log) and pd_status(k).get("level") is None, 10.,
                 "the hold ends by itself")
        k.gcode("POLYDYE_LEVEL LINE=D2 STATE=low")
        wait_for(lambda: "LEVEL line=1 state=2" in read(sim_log), 5., "D2 (bus bit 1) held low")
        k.gcode("POLYDYE_DISABLE")
        wait_for(lambda: "LEVEL off (mode)" in read(sim_log) and pd_status(k).get("level") is None, 5.,
                 "turning PolyDye off ends the signal check")
        # 9 words are 3.15 us at the stock clock (2.857 MHz).
        r = k.gcode("POLYDYE_CARTRIDGE PULSE=9")
        check("error" in r and "2.9 us" in r["error"]["message"] and k.state() == "ready"
              and "PULSE 9" not in read(sim_log), "a pulse over 2.9 us is a G-code error")

        # Fire test: two stripes, each with its own pulse; :stock is the only clock suffix left.
        n0, mark = read(sim_log).count("SCHEDULE"), len(read(sim_log))
        r = k.gcode("POLYDYE_FIRE_TEST UPLOAD=0 LAYER=0 PASS=0 X=100 Y=40 SPACING=4 "
                    "STRIPES=color_b_late:6,color_b_late:8:stock")
        check("error" not in r, "POLYDYE_FIRE_TEST with two stripes: %s" % r.get("error"))
        sim = read(sim_log)
        check(sim.count("SCHEDULE") - n0 == 2 and "live=1 template=4 pulse=6 clock=1" in sim
              and "live=1 template=4 pulse=8 clock=1" in sim and "MODE boost=1 live=1" in sim,
              "two live stripes, each with its own pulse, at the stock clock")
        wait_for(lambda: test_off(k) and pd_status(k).get("cartridge_template") == "color_b_late"
                 and pd_status(k).get("pulse_words") == 7, 5., "fire test ends off, with 7 words back")
        if auto_warm:
            # The first live pass since Klipper started warms the head first, in its own board run, with live ink on;
            # the second stripe follows within seconds, so its head is still warm.
            warm_run = "SPIT columns=0 pattern=0 template=4 pulse=6 clock=1 warm=1969/1/254"
            new = sim[mark:]
            check(new.count("SPIT columns=0 ") == 1 and new.count(warm_run) == 1
                  and new.find(warm_run) < new.find("live=1 template=4 pulse=6 clock=1")
                  < new.find("live=1 template=4 pulse=8 clock=1"),
                  "the first stripe's pass warms the cold head first; the second stripe's doesn't")
            idle = pd_status(k).get("head_idle_s")
            check(idle is not None and idle < 5 and pd_status(k).get("auto_warm", {}).get("seconds") == 0.5,
                  "status has the warm-up settings and the head's idle time (%s s)" % (idle,))
            # Idle longer than warm_idle_time: cold again, so the next live pass warms it again; WARM=0 opts out.
            # Only what each command adds to the log counts: its own warm-up (or none) and its own live pass.
            live_pass = "live=1 template=4 pulse=6 clock=1"
            time.sleep(5.5)
            mark = len(read(sim_log))
            r = k.gcode("POLYDYE_FIRE_TEST UPLOAD=0 LAYER=0 PASS=0 X=100 Y=40 STRIPES=color_b_late:6")
            new = read(sim_log)[mark:]
            check("error" not in r and new.count("SPIT columns=0 ") == 1 and new.count(live_pass) == 1
                  and -1 < new.find(warm_run) < new.find("PASS_START") < new.find(live_pass),
                  "after %g s idle the head is warmed again before the pass: %s" % (5.5, r.get("error")))
            time.sleep(5.5)
            mark = len(read(sim_log))
            r = k.gcode("POLYDYE_FIRE_TEST UPLOAD=0 LAYER=0 PASS=0 X=100 Y=40 STRIPES=color_b_late:6 WARM=0")
            new = read(sim_log)[mark:]
            check("error" not in r and "SPIT" not in new and new.count(live_pass) == 1,
                  "WARM=0 prints the stripe (one live pass) on a cold head, unwarmed: %s" % (r.get("error"),))
            # An optional stock-pattern pre-spit right after the warm-up, in the same board run, before the pass.
            mark = len(read(sim_log))
            r = k.gcode("POLYDYE_FIRE_TEST UPLOAD=0 LAYER=0 PASS=0 X=100 Y=40 STRIPES=color_b_late:6 WARM=0.5 PRESPIT=0.1")
            new = read(sim_log)[mark:]
            prespit = "SPIT columns=197 pattern=3 template=4 pulse=6 clock=1 period=508 warm=1969/1/254"
            check("error" not in r and new.count("SPIT columns=") == 1 and -1 < new.find(prespit) < new.find(live_pass),
                  "WARM=0.5 PRESPIT=0.1: the warm-up and 197 stock columns in one run, then the pass: %s"
                  % (r.get("error"),))
            wait_for(lambda: test_off(k) and pd_status(k).get("pulse_words") == 7, 5., "those fire tests end off")
            if "WARM_X" in addon_src:
                # A warm-up over the part (polydye_post.py's, for an ink layer's first pass): the cartridge straight to
                # the bed spot WARM_X, WARM_Y at the current height (no hop), standing still for the board run, then
                # the pass travels on from there.
                settings = k.call("objects/query", {"objects": {"configfile": ["settings"]}})[
                    "result"]["status"]["configfile"]["settings"]["polydye"]
                start = k.call("objects/query", {"objects": {"toolhead": ["position"]}})[
                    "result"]["status"]["toolhead"]["position"][:3]
                spot = (110. - settings["offset_x"], 60. - settings["offset_y"], start[2])
                mark = len(read(sim_log))
                r, moves = toolhead_moves(api, lambda: k.gcode(
                    "POLYDYE_ENABLE LIVE=1\nPOLYDYE_PASS LAYER=0 PASS=0 X=100 Y=40 DIR=1 WARM=0.5 WARM_X=110 WARM_Y=60"
                    "\nM400"))
                new = read(sim_log)[mark:]
                warm = re.search(r"SPIT columns=0 pattern=0 template=\d+ pulse=\d+ clock=1 warm=1969/1/254\n", new)
                at = [n for n, m in enumerate(moves) if all(abs(a - b) < 1e-3 for a, b in zip(m[3], spot))]
                still = moves[at[0] + 1][0] - moves[at[0]][1] if at and at[0] + 1 < len(moves) else 0.
                check("error" not in r and warm is not None and new.count("SPIT columns=") == 1
                      and -1 < warm.start() < new.find("SPIT_END") < new.find("PASS_START layer=0 pass=0")
                      and len(at) == 1 and still >= 0.5
                      and all(abs(m[2][2] - start[2]) < 1e-6 and abs(m[3][2] - start[2]) < 1e-6 for m in moves),
                      "POLYDYE_PASS WARM=0.5 WARM_X=110 WARM_Y=60: the toolhead straight to %s at its height, still "
                      "there %.2f s for the warm-up run, then the pass: %s, %s"
                      % ([round(v, 2) for v in spot], still, [[round(v, 2) for v in m[3]] for m in moves],
                         r.get("error")))
                k.gcode("POLYDYE_ENABLE LIVE=0")
                wait_for(lambda: test_off(k), 5., "live ink off after the warm-up over the part")
        if "def cmd_POLYDYE_PREWARM" in addon_src:
            # A prewarm burst: live ink on without pausing the moves, then the board fires 1-word pulses every 254 us in
            # the background, from where the moves before it end, and isn't reported as running.
            time.sleep(5.5)  # the head cold again
            mark = len(read(sim_log))
            r = k.gcode("POLYDYE_PREWARM SECONDS=0.5")
            wait_for(lambda: "PREWARM_END done columns=1969" in read(sim_log)[mark:], 5.,
                     "a 0.5 s burst: 1969 columns of 1 word every 254 us, queued, fired, done")
            new = read(sim_log)[mark:]
            check("error" not in r and -1 < new.find("MODE boost=1 live=1") < new.find("PREWARM_QUEUED")
                  < new.find("PREWARM_START") and "columns=1969 period=254 words=1" in new and "SPIT" not in new,
                  "live ink on, then the burst queued and fired by the board on its own: %s" % (r.get("error"),))
            # The status poll (every 2 s) asks the board about the last burst.
            wait_for(lambda: pd_status(k).get("prewarm") == {"available": True, "state": "done", "seconds": 0.5}, 5.,
                     "status has the burst")
            idle = pd_status(k).get("head_idle_s")
            check(idle is not None and idle < 5, "the head counts as warmed by the burst (%s s ago)" % (idle,))
            # A pass during a burst: the burst makes way, and the pass needs no warm-up of its own.
            time.sleep(5.5)
            mark = len(read(sim_log))
            r = k.gcode("POLYDYE_PREWARM SECONDS=10\nG4 P1000\nPOLYDYE_PASS LAYER=0 PASS=1 X=104 Y=40 DIR=1\nM400")
            new = read(sim_log)[mark:]
            cut, started = new.find("PREWARM_END cut"), new.find("PASS_START layer=0 pass=1")
            check("error" not in r and "SPIT" not in new and -1 < new.find("PREWARM_START") < cut < started,
                  "a pass 1 s into a 10 s burst cuts it short and needs no warm-up of its own: %s" % (r.get("error"),))
            # Live ink going off ends a burst at once; while it fires nothing is reported running or queued.
            mark = len(read(sim_log))
            r = k.gcode("POLYDYE_PREWARM SECONDS=10\nG4 P500\nM400")
            st = pd_status(k)
            check("error" not in r and "PREWARM_START" in read(sim_log)[mark:] and not st.get("running")
                  and st.get("queued") == 0, "a firing burst isn't reported as running or queued")
            wait_for(lambda: pd_status(k).get("prewarm", {}).get("state") == "firing"
                     and (pd_status(k)["prewarm"].get("seconds") or 0) > 0, 5.,
                     "a firing burst reports the columns it has fired so far")
            k.gcode("POLYDYE_ENABLE LIVE=0")
            wait_for(lambda: "MODE boost=1 live=0" in read(sim_log)[mark:], 5., "live ink off reached the board")
            new = read(sim_log)[mark:]
            check(-1 < new.find("PREWARM_END cut") < new.find("MODE boost=1 live=0"),
                  "live ink off ends a burst at once")
            wait_for(lambda: pd_status(k).get("prewarm", {}).get("state") == "made way", 5., "status: it made way")
        if "def cmd_POLYDYE_PRIME" in addon_src:
            # A prime before an ink layer: from PolyDye off, live ink on, over the wipe sponge, 0.3 s (591 columns) of
            # the stock pattern every 508 us in one board run without a warm-up, and back; the pass right after it
            # counts the head as just fired, so it doesn't warm first.
            k.gcode("POLYDYE_DISABLE")
            time.sleep(5.5)  # the head cold again
            pos = lambda: k.call("objects/query", {"objects": {"gcode_move": ["gcode_position"]}})[
                "result"]["status"]["gcode_move"]["gcode_position"]
            mark = len(read(sim_log))
            r = k.gcode("POLYDYE_PRIME\nPOLYDYE_PASS LAYER=0 PASS=1 X=104 Y=40 DIR=1\nM400")
            new = read(sim_log)[mark:]
            prime = "SPIT columns=591 pattern=3 template=4 pulse=7 clock=1 period=508\n"
            check("error" not in r and new.count("SPIT columns=") == 1 and -1 < new.find("MODE boost=1 live=1")
                  < new.find(prime) < new.find("SPIT_END") < new.find("PASS_START layer=0 pass=1"),
                  "POLYDYE_PRIME: live ink on, 591 stock-pattern columns, then the pass with no warm-up: %s"
                  % (r.get("error"),))
            wait_for(lambda: pd_status(k).get("live") and pd_status(k).get("auto_warm", {}).get("prime_seconds") == 0.3,
                     5., "live ink stays on after a prime; status has prime_seconds")
            before = pos()
            r = k.gcode("POLYDYE_PRIME SECONDS=0.1\nM400")
            after = pos()
            # The way back is G-code to 3 decimals.
            check("error" not in r and read(sim_log)[mark:].count("SPIT columns=197 pattern=3 ") == 1
                  and all(abs(a - b) < 1e-3 for a, b in zip(after[:3], before[:3])),
                  "SECONDS=0.1 primes 197 columns, and the toolhead comes back from the sponge: %s, %s"
                  % (after, r.get("error")))
            k.gcode("POLYDYE_ENABLE LIVE=0")
            wait_for(lambda: test_off(k), 5., "live ink off after the primes")
        if "def cmd_POLYDYE_CLEAN" in addon_src:
            # A head clean through its macro, from live ink off: live ink on, over the wipe sponge (POLYDYE_WIPE's X,
            # 245) a 1 s warm-up (3937 columns every 254 us) and 0.5 s (984 columns) of the stock pattern in one board
            # run, then its 3 wipe strokes of 25 mm there, back, and live ink off again as it was.
            where = lambda: k.call("objects/query", {"objects": {"toolhead": ["position"], "gcode_move": [
                "gcode_position"]}})["result"]["status"]
            st, mark = where(), len(read(sim_log))
            start = st["toolhead"]["position"][:3]
            sponge = 245. + start[0] - st["gcode_move"]["gcode_position"][0]  # in toolhead coordinates
            r, moves = toolhead_moves(api, lambda: k.gcode("PD_CLEAN WARM=1 SECONDS=0.5\nM400"))
            new = read(sim_log)[mark:]
            spit = re.search(r"SPIT columns=984 pattern=3 template=\d+ pulse=\d+ clock=1 period=508 warm=3937/1/254\n",
                             new)
            check("error" not in r and new.count("SPIT columns=") == 1 and spit is not None
                  and -1 < new.find("MODE boost=1 live=1") < spit.start() < new.find("SPIT_END"),
                  "PD_CLEAN: a 1 s warm-up and 984 stock-pattern columns in one board run: %s" % (r.get("error"),))
            strokes = [n for n, m in enumerate(moves) if m[3][0] < m[2][0] and abs(m[3][0] - (sponge - 25.)) < 0.01]
            ends = [(round(m[0] - moves[n - 1][1], 2), [round(v, 2) for v in moves[n - 1][3]]) if n else None
                    for n, m in enumerate(moves)]
            check(len(strokes) == 3 and abs(moves[strokes[0] - 1][3][0] - sponge) < 0.01
                  and ends[strokes[0]][0] >= 1.4 and all(abs(a - b) < 1e-3 for a, b in zip(moves[-1][3], start)),
                  "PD_CLEAN's moves: over the sponge, still there for the board run, then 3 strokes back to X=%.1f, "
                  "then back to %s: %s" % (sponge - 25., [round(v, 2) for v in start],
                                           [([round(v, 2) for v in m[3]], e) for m, e in zip(moves, ends)]))
            wait_for(lambda: test_off(k), 5., "live ink off again after the clean, as it was before")
        for stripes in ("color_b_late:6:ours", "deskjet:6", "color_b:6"):
            n0 = read(sim_log).count("SCHEDULE")
            r = k.gcode("POLYDYE_FIRE_TEST UPLOAD=0 LAYER=0 PASS=0 X=100 Y=40 STRIPES=" + stripes)
            msg = r.get("error", {}).get("message", "")
            check("removed" in msg and read(sim_log).count("SCHEDULE") == n0 and k.state() == "ready",
                  "fire test stripe %s is refused as removed: %s" % (stripes, msg))

        # Spit test.
        n0 = read(sim_log).count("SPIT columns")
        r = k.gcode("POLYDYE_SPIT SECONDS=1")
        check("error" in r and "CONFIRM=1" in r["error"]["message"] and read(sim_log).count("SPIT columns") == n0,
              "spit test without CONFIRM=1 is refused")
        r = k.gcode("POLYDYE_SPIT SECONDS=1.5 PULSE=8 PATTERN=all CONFIRM=1")
        check("error" not in r, "an all-nozzle spit test: %s" % r.get("error"))
        sim = read(sim_log)
        check("SPIT columns=1500 pattern=0 template=4 pulse=8 clock=1" in sim and "SPIT_END" in sim,
              "1500 columns as asked, done before the command returns")
        wait_for(lambda: test_off(k) and pd_status(k).get("pulse_words") == 7, 5.,
                 "spit test ends off, with 7 words back")
        # The stock firmware's firing and timing by default: color_b_late, 6 words, the stock clock, every 508 us.
        r = k.gcode("POLYDYE_SPIT SECONDS=0.5 CONFIRM=1")
        check("error" not in r and "SPIT columns=984 pattern=3 template=4 pulse=6 clock=1 period=508" in read(sim_log),
              "the default spit test is the stock one: %s" % r.get("error"))
        wait_for(lambda: test_off(k) and pd_status(k).get("pulse_words") == 7, 5., "stock spit test ends, settings back")
        mark = read(sim_log).count("SPIT columns")
        for opts in ("PATTERN=mid", "PATTERN=sparse", "EXTENDED=1", "CLOCK=ours", "CLOCK=half", "TEMPLATE=deskjet",
                     "TEMPLATE=color_a"):
            r = k.gcode("POLYDYE_SPIT SECONDS=0.5 %s CONFIRM=1" % opts)
            msg = r.get("error", {}).get("message", "")
            check("removed" in msg and k.state() == "ready", "a spit test with %s is refused as removed: %s"
                  % (opts, msg))
        check(read(sim_log).count("SPIT columns") == mark, "no removed spit test reached the board")
        r = k.gcode("POLYDYE_SPIT SECONDS=0.5 CLOCK=stock CONFIRM=1")
        check("error" not in r, "CLOCK=stock on a spit test is accepted: %s" % r.get("error"))
        wait_for(lambda: test_off(k), 5., "that spit test ends off")
        # The shortest period is the column (172 us at the stock clock) plus 20 us; the add-on and the board agree.
        n0 = read(sim_log).count("SPIT columns")
        r = k.gcode("POLYDYE_SPIT SECONDS=0.2 PATTERN=stock PERIOD_US=191 CONFIRM=1")
        check("error" in r and "at least 192 us" in r["error"]["message"] and k.state() == "ready"
              and read(sim_log).count("SPIT columns") == n0, "a 191 us period is refused before the board")
        r = k.gcode("POLYDYE_SPIT SECONDS=0.2 PATTERN=stock PERIOD_US=192 CONFIRM=1")
        check("error" not in r and "pattern=3 template=4 pulse=6 clock=1 period=192" in read(sim_log),
              "192 us is accepted by the board too: %s" % r.get("error"))
        r = k.gcode("POLYDYE_SPIT SECONDS=3 PATTERN=stock PERIOD_US=254 CONFIRM=1")
        check("error" in r and "at most 2.54 s" in r["error"]["message"] and k.state() == "ready",
              "at 254 us a spit test is at most 10000 columns")
        wait_for(lambda: test_off(k), 5., "spit tests end off")

        # The hardware's warm-up in the same run: every nozzle, 8 words (2.8 us) every 508 us, then the stock pattern.
        r = k.gcode("POLYDYE_SPIT SECONDS=0.5 WARM=2 WARM_PULSE=8 WARM_PERIOD_US=508 CONFIRM=1")
        check("error" not in r and "SPIT columns=984 pattern=3 template=4 pulse=6 clock=1 period=508 "
              "warm=3937/8/508" in read(sim_log), "a 2.8 us warm-up, then the stock pattern: %s" % r.get("error"))
        wait_for(lambda: test_off(k) and pd_status(k).get("pulse_words") == 7, 5.,
                 "warm-up and stock spit end, settings back")
        # On its own: by default 2-word pulses (0.70 us, too short to boil ink), as fast as the column allows.
        r = k.gcode("POLYDYE_WARM SECONDS=0.5 CONFIRM=1")
        check("error" not in r and "SPIT columns=0 pattern=0 template=4 pulse=7 clock=1 warm=2604/2/192"
              in read(sim_log), "a warm-up on its own: %s" % r.get("error"))
        wait_for(lambda: test_off(k) and not pd_status(k).get("running"), 5., "warm-up on its own ends off")
        r = k.gcode("POLYDYE_SPIT SECONDS=0.5 PATTERN=all WARM=1 WARM_PERIOD_US=100 CONFIRM=1")
        check("error" in r and "at least 192 us" in r["error"]["message"] and k.state() == "ready",
              "a warm-up period shorter than the column is refused before the board")
        # The stock pattern's knobs: one random heater per fire pulse, cyan and magenta, each column twice.
        r = k.gcode("POLYDYE_SPIT SECONDS=0.5 PERIOD_US=508 PER_PULSE=1 COLORS=cm CONFIRM=1")
        check("error" not in r and "SPIT columns=984 pattern=4 template=4 pulse=6 clock=1 period=508 "
              "random=255/2/3/14-85/1" in read(sim_log), "a spit test with the knobs: %s" % r.get("error"))
        wait_for(lambda: test_off(k), 5., "knobs spit test ends off")
        r = k.gcode("POLYDYE_SPIT SECONDS=0.5 PATTERN=all DENSITY=10 CONFIRM=1")
        check("error" in r and "go with PATTERN=stock" in r["error"]["message"] and k.state() == "ready",
              "knobs with another pattern are refused")
        if "def cmd_POLYDYE_BANKTEST" in addon_src:
            # The bank test: cyan positions 30 and 86 in turns of 2 columns at the stock template, pulse (6 words, not
            # the configured 7) and 508 us; then bank B alone, magenta. Normal limits, and the settings go back.
            r = k.gcode("POLYDYE_BANKTEST SECONDS=1 CONFIRM=1")
            check("error" not in r and "SPIT columns=1969 pattern=5 template=4 pulse=6 clock=1 period=508 "
                  "bank=30/86/1/2\n" in read(sim_log), "a bank test, both banks in turn: %s" % r.get("error"))
            wait_for(lambda: test_off(k) and pd_status(k).get("pulse_words") == 7, 5., "that bank test ends off")
            r = k.gcode("POLYDYE_BANKTEST BANK=B COLOR=m SECONDS=0.5 CONFIRM=1")
            check("error" not in r and "SPIT columns=984 pattern=5 template=4 pulse=6 clock=1 period=508 "
                  "bank=86/86/2/2\n" in read(sim_log), "a bank test, bank B alone: %s" % r.get("error"))
            wait_for(lambda: test_off(k) and pd_status(k).get("pulse_words") == 7, 5., "that bank test ends off too")
            check("polydye: PolyDye bank test: magenta position 86 (packet 7 of 0-13, D2 bit 6, bank B: F5 = PWRB"
                  in read(klippy_log), "the bank test logs what it fires with")
        # A warm-up right before the stripe: a warm-up run, then the pass, with the stripe's settings.
        n0, p0 = read(sim_log).count("SPIT columns=0 "), read(sim_log).count("PASS_START")
        r = k.gcode("POLYDYE_FIRE_TEST UPLOAD=0 LAYER=1 PASS=0 X=100 Y=40 STRIPES=color_b_late:6 WARM=0.5 "
                    "WARM_PULSE=8 WARM_PERIOD_US=508")
        sim = read(sim_log)
        check("error" not in r and sim.count("SPIT columns=0 ") == n0 + 1 and sim.count("PASS_START") == p0 + 1
              and sim.rfind("warm=984/8/508") < sim.rfind("PASS_START"),
              "the fire test warms the head, then prints the stripe: %s" % r.get("error"))
        wait_for(lambda: test_off(k) and pd_status(k).get("pulse_words") == 7, 5.,
                 "warmed fire test ends off, settings back")

        # Too fast for the cartridge: 300 mm/s at 600 dpi is a column every 141 us, and a 7-word column takes 182 us at
        # the stock clock. The MCU refuses the schedule and Klipper shuts down with its reason.
        r = k.gcode("POLYDYE_PASS LAYER=1 PASS=0 X=100 Y=40 SPEED=300")
        wait_for(lambda: k.state() == "shutdown", 10., "MCU-side refusal shuts Klipper down (%s)" % r.get("error"))
        log = read(klippy_log)
        check("column period too short for the cartridge" in log, "Klipper shows the MCU's shutdown reason")

        k.gcode("FIRMWARE_RESTART")
        time.sleep(1.)
        k = connect(api)
        ok = wait_for(lambda: k.state() == "ready", 60., "ready again after FIRMWARE_RESTART")
        check(ok and "REBOOT" in read(sim_log), "FIRMWARE_RESTART resets the polydye MCU")
        # The reboot forgot the pulse (back to 6 words); only lines after it count.
        def since_reboot():
            return read(sim_log).rsplit("REBOOT", 1)[-1]
        wait_for(lambda: "PULSE 7" in since_reboot() and pd_status(k).get("pulse_words") == 7
                 and pd_status(k).get("cartridge_template") == "color_b_late", 5., "pulse_words re-sent after the reboot")
        # The fire and spit tests above sent columns; a restarted board hasn't measured anything yet.
        wait_for(lambda: "bus_hz" in pd_status(k) and pd_status(k).get("bus_hz_measured") is None, 5.,
                 "no measured bus rate right after a board restart")

        # A cartridge driver fault during a warm-up: Klipper shuts down with the board's reason, and the add-on
        # asks the shut-down board what happened and says it in the command's error.
        open(fault_file, "w").close()
        r = k.gcode("POLYDYE_SPIT SECONDS=0.5 PATTERN=all WARM=1 CONFIRM=1")
        msg = r.get("error", {}).get("message", "")
        check("Klipper shut down during the warm-up: cartridge driver fault: a column wasn't ready at its time" in msg
              and "after 17 columns sent (5191 warm-up columns not sent), 1 column time missed" in msg
              and "slowest column preparation 12.3 us" in msg,
              "a fault in the warm-up is reported with the board's account of the run: %s" % (msg,))
        wait_for(lambda: k.state() == "shutdown", 10., "the fault shuts Klipper down")
        check("MCU 'polydye' shutdown: polydye: cartridge driver fault: a column wasn't ready at its time"
              in read(klippy_log), "Klipper shows which driver fault it was")
        k.gcode("FIRMWARE_RESTART")
        time.sleep(1.)
        k = connect(api)
        wait_for(lambda: k.state() == "ready", 60., "ready again after the driver fault")

        # A bus clock off its setting (the stock clock measured 18.491 MHz on 2026-11-25): the board fires nothing
        # and shuts Klipper down; the add-on says what it measured.
        open(clock_fault_file, "w").close()
        r = k.gcode("POLYDYE_SPIT SECONDS=0.5 PATTERN=stock PERIOD_US=508 CONFIRM=1")
        msg = r.get("error", {}).get("message", "")
        check("Klipper shut down during the spit test; bus clock measured 18.491 MHz (stock clock 2.857 MHz, "
              "+547.2 %): WRONG, outside the board's +5/-8 % clock check, so it fires nothing at it" in msg,
              "a wrong bus clock is refused and reported with the measurement: %s" % (msg,))
        wait_for(lambda: k.state() == "shutdown", 10., "the wrong clock shuts Klipper down")
        check("MCU 'polydye' shutdown: polydye: the cartridge bus clock measured more than 5 % off its setting; "
              "nothing fired" in read(klippy_log), "Klipper shows the clock refusal")
        check("SPIT_REFUSED bus clock measured 18491000 Hz" in read(sim_log), "the board refused the spit")
        k.gcode("FIRMWARE_RESTART")
        time.sleep(1.)
        k = connect(api)
        wait_for(lambda: k.state() == "ready", 60., "ready again after the clock refusal")
        wait_for(lambda: pd_status(k).get("bus_hz_measured") is None, 5., "the restart forgets the bad measurement")

        if job is not None:
            # The colour print: RESTART with a data port and virtual_sdcard, then print the post-processed G-code.
            # POLYDYE_JOB uploads every pass in order; each ink layer's prewarm burst goes to the board, the first ink
            # layer primes at the sponge, and every pass prints live, in the job's order.
            port = FakeDataPort()
            port.start()
            fakes.append(port)
            job_cfg = (polydye_extra + "data_port: %s\n\n[virtual_sdcard]\npath: %s\n\n[exclude_object]\n"
                       % (port.path, os.path.dirname(job['path'])))
            with open(cfg, "w") as f:
                f.write(PRINTER_CFG.format(tmp=tmp, addon=addon, axis="y", offset_x=-0.2, offset_y=-77.7,
                                           mcu_options=mcu_options, extra=job_cfg))
            k.gcode("RESTART")
            time.sleep(1.)
            k = connect(api)
            wait_for(lambda: k.state() == "ready", 60., "ready after RESTART with a data port and virtual_sdcard")
            def limits():
                th = k.call("objects/query", {"objects": {"toolhead": ["max_accel", "square_corner_velocity"]}})[
                    "result"]["status"]["toolhead"]
                return th["max_accel"], th["square_corner_velocity"]
            before = limits()
            mark = len(read(sim_log))
            r = k.gcode("SDCARD_PRINT_FILE FILENAME=colour.gcode")
            check("error" not in r, "the colour print starts (%s): %s" % (job['summary'], r.get("error")))

            def print_stats():
                return k.call("objects/query", {"objects": {"print_stats": ["state", "message"]}})[
                    "result"]["status"]["print_stats"]
            wait_for(lambda: print_stats()["state"] in ("complete", "error", "cancelled"), 180.,
                     "the colour print runs to its end")
            st, new = print_stats(), read(sim_log)[mark:]
            check(st["state"] == "complete", "the colour print completes: %s %s" % (st["state"], st["message"]))
            order = [(layer, n) for layer, n, _ in job['passes']]
            printed = [(int(a), int(b)) for a, b in re.findall(r"PASS_START layer=(\d+) pass=(\d+) [^\n]* live=1", new)]
            check(printed == order, "every job pass printed live, in order: %s (job %s)" % (printed, order))
            uploads = [payload for ftype, payload in port.frames if ftype == 0x10]
            puts = [struct.unpack("<HH", payload[:4]) for payload in uploads]
            check(port.frames and port.frames[0][0] == 0x01 and puts == order,
                  "POLYDYE_JOB greeted the data port and uploaded every pass in order: %s" % (puts,))
            check([(struct.unpack("<H", p[6:8])[0], p[8:]) for p in uploads]
                  == [(columns, data) for (_, _, columns), data in zip(job['passes'], job['data'])],
                  "each pass went up with its own nozzle data, as long as the board was told")
            check(uploads and all(p[4] == 0 and p[5] == 1 for p in uploads),
                  "each pass went up for the colour cartridge (0), printed once (flag 1): %s"
                  % (sorted(set((p[4], p[5]) for p in uploads)),))
            if "def job_pass_parts" in addon_src:
                top = max(layer for layer, _, _ in job['passes'])
                base = sorted(n for layer, n, _ in job['passes'] if layer == top and not n & 0x8000)
                high = sorted(n & 0x7fff for layer, n, _ in job['passes'] if layer == top and n & 0x8000)
                check(base and high == base,
                      "the blue layer's sweeps (cyan and magenta) printed as two board passes each, one per fire "
                      "line: %s and %s | 0x8000" % (base, high))
                single = [(layer, n) for layer, n, _ in job['passes'] if layer != top and n & 0x8000]
                check(not single, "the magenta layers' sweeps (one ink) printed as one board pass each: %s" % (single,))
            if "def cmd_POLYDYE_INK_MOTION" in addon_src:
                check(limits() == before, "the ink blocks' gentler motion limits are put back: %s (before %s)"
                      % (limits(), before))
            bursts = new.count("PREWARM_REQUEST")
            primes = re.findall(r"SPIT columns=591 pattern=3 [^\n]*", new)
            if job['warms'] is not None:
                # No burst during the plastic (it fired wherever the cartridge was, over the glass bed too): the first
                # ink layer warms the cold head at the sponge with its prime, one board run; the later layers come
                # within seconds, so their passes don't warm again (WARM=0).
                check(job['prewarms'] == 0 and bursts == 0, "no prewarm bursts in the print (%d)" % (bursts,))
                check(job['primes'] == 1 and len(primes) == 1 and primes[0].endswith(" warm=1969/1/254")
                      and new.find("SPIT columns=591") < new.find("PASS_START"),
                      "the first ink layer warms the head (0.5 s) and primes at the sponge in one board run, before "
                      "its passes: %s" % (primes,))
                check("SPIT columns=0 " not in new, "no pass warmed the head again: it was still hot (WARM=0)")
            else:
                check(job['prewarms'] == 3 and bursts == 3 and "PREWARM_START" in new,
                      "each ink layer's prewarm burst reached the board (%d of %d)" % (bursts, job['prewarms']))
                check(job['primes'] == 1 and len(primes) == 1 and new.find("SPIT columns=591") < new.find("PASS_START"),
                      "the first ink layer primes at the sponge before its passes (%d)" % (len(primes),))
                check("SPIT columns=0 " not in new, "no pass needed a warm-up of its own")
            wait_for(lambda: not pd_status(k).get("live") and pd_status(k).get("job") is None, 5.,
                     "live ink off and the job unloaded after the print")
            if "def cmd_POLYDYE_TEST_PAGE" in addon_src:
                # The page's macro, with the data port set: G28 does nothing with kinematics: none, so the page stops
                # at its homing check, before anything moves or goes up.
                n0 = len(port.frames)
                r = k.gcode("PD_TEST_PAGE")
                check("error" in r and "POLYDYE_TEST_PAGE: home XYZ first" in r["error"]["message"]
                      and len(port.frames) == n0,
                      "PD_TEST_PAGE runs POLYDYE_TEST_PAGE, refused unhomed before anything goes up: %s"
                      % (r.get("error"),))
            if "def cmd_POLYDYE_CONTACT_CHECK" in addon_src:
                n0 = len(port.frames)
                r = k.gcode("PD_CONTACT_CHECK Z=6")
                check("error" in r and "Z must be 0.2-5 mm" in r["error"]["message"] and len(port.frames) == n0,
                      "PD_CONTACT_CHECK refuses Z over 5 mm: %s" % (r.get("error"),))
                r = k.gcode("PD_CONTACT_CHECK")
                check("error" in r and "POLYDYE_CONTACT_CHECK: home XYZ first" in r["error"]["message"]
                      and len(port.frames) == n0,
                      "PD_CONTACT_CHECK runs POLYDYE_CONTACT_CHECK, refused unhomed before anything goes up: %s"
                      % (r.get("error"),))
            if "def cmd_POLYDYE_FIRE_GAP_TEST" in addon_src:
                n0, mark = len(port.frames), len(read(sim_log))
                r = k.gcode("PD_FIRE_GAP_TEST GAPS=7,15")
                check("error" in r and "POLYDYE_FIRE_GAP_TEST: home XYZ first" in r["error"]["message"]
                      and len(port.frames) == n0 and "FIRE_GAP" not in read(sim_log)[mark:],
                      "PD_FIRE_GAP_TEST runs POLYDYE_FIRE_GAP_TEST, refused unhomed before anything goes up: %s"
                      % (r.get("error"),))

        k.gcode("POLYDYE_ENABLE LIVE=1")
        wait_for(lambda: "MODE boost=1 live=1" in read(sim_log), 5., "live mode enabled")
        k.call("emergency_stop")
        wait_for(lambda: k.state() == "shutdown", 10., "M112 shuts Klipper down")
        time.sleep(0.3)
        check("SHUTDOWN reason=Command request" in read(sim_log), "M112 reaches the polydye MCU, which powers off")

        # Unplugging the board (its simulator exits, so the serial port goes away while Klipper is ready).
        k.gcode("FIRMWARE_RESTART")
        time.sleep(1.)
        k = connect(api)
        wait_for(lambda: k.state() == "ready", 60., "ready again before unplugging the board")
        mark = len(read(klippy_log))
        procs[1].kill()
        procs[1].wait()
        wait_for(lambda: k.state() == "shutdown", 20., "unplugging the board shuts Klipper down")
        time.sleep(7.)                                      # a few status-poll intervals
        tail = read(klippy_log)[mark:]
        check("Lost communication with MCU 'polydye'" in tail, "Klipper reports the lost board")
        check("status query failed" not in tail and "Traceback" not in tail,
              "the status poll stops quietly (%d failed queries and %d tracebacks logged)"
              % (tail.count("status query failed"), tail.count("Traceback")))
        # FIRMWARE_RESTART with the board still unplugged, twice: the second runs in an instance that never saw the
        # board, where Klipper hasn't learned the board restarts on command. That reset must not fail either, or
        # klippy skips klippy:disconnect and leaves API clients such as Moonraker connected to a dead instance.
        for n in ("first", "second"):
            m = len(read(klippy_log))
            k.sock.settimeout(10.)
            try:
                k.call("gcode/firmware_restart")
            except (OSError, RuntimeError):
                pass
            check(closed_within(k, 10.), "%s FIRMWARE_RESTART with the board unplugged closes the API connection"
                  % (n,))
            k = connect(api)
            wait_for(lambda: "mcu 'polydye': Unable to open serial port" in read(klippy_log)[m:], 30.,
                     "the new instance answers and waits for the board (%s)" % (k.state(),))
        check("Unhandled exception during post run" not in read(klippy_log)[mark:],
              "FIRMWARE_RESTART doesn't fail on the missing board")
        procs[1] = subprocess.Popen([args.sim, os.path.join(tmp, "polydye"),
                                     "--log", os.path.join(tmp, "polydye-sim-2.log")])
        wait_for(lambda: k.state() == "ready", 60., "ready again once the board is plugged back in")
        r = k.gcode("POLYDYE_STATUS")
        check("error" not in r, "POLYDYE_STATUS answers after reconnecting: %s" % r.get("error"))
    except BaseException as e:
        # Recorded so the logs are kept and printed below.
        check(False, "the test runs to the end (%s: %s)" % (type(e).__name__, e))
        raise
    finally:
        for port in fakes:
            port.close()
        for p in procs:
            p.terminate()
        for p in procs:
            try:
                p.wait(5)
            except subprocess.TimeoutExpired:
                p.kill()
        if linked:
            os.unlink(extra)
        if os.path.lexists(saved):
            shutil.move(saved, extra)
            print("restored the original", extra)
        if failures:
            # CI keeps only this output, not the temp directory.
            for name, size in (("klippy.log", 6000), ("polydye-sim.log", 2000), ("polydye-sim-2.log", 2000)):
                path = os.path.join(tmp, name)
                if os.path.exists(path):
                    print("---- end of %s ----" % name)
                    print(read(path)[-size:])
        if failures or args.keep:
            print("logs kept in", tmp)
        else:
            shutil.rmtree(tmp)
        print("%d failure(s)" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
