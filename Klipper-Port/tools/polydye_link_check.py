#!/usr/bin/env python3
"""Bench check of the PolyDye board's Klipper link, without Klipper or a printer.

Speaks Klipper's MCU protocol to the board's first USB serial port (the -if00 port, or the first of the two COM
ports on Windows) using msgproto.py from a Klipper checkout, which is plain Python. It checks:
  identify and the data dictionary, the board clock rate, configuration, a dry-run pass scheduled on the board
  clock (boost off, fire lines held LOW), and the board's report of it.

Create the pass first on the board console (`passes make 0 0 checker 600`), or pass --data-port to upload one
(this uses scripts/polydye_upload.py from a polydye-klipper checkout, see --addon).

  polydye_link_check.py --port COM9 --data-port COM10 --klipper C:\\path\\to\\klipper [--pass 0:0] [--reset]

This file is part of polydye-firmware. SPDX-License-Identifier: GPL-3.0-only (see NOTICE.md).
"""
import argparse
import os
import sys
import time

results = []


def check(ok, what):
    print(("PASS  " if ok else "FAIL  ") + what)
    results.append(ok)
    return ok


class Link:
    def __init__(self, port, msgproto):
        import serial
        self.mp = msgproto
        self.ser = serial.Serial(port, 250000, timeout=0.02)  # opening raises DTR, which the board needs
        self.parser = msgproto.MessageParser()
        self.seq = 0
        self.buf = b""
        self._sync()

    def _sync(self):
        # An empty block runs nothing; the board acks or naks it with the sequence number it expects next, which
        # may be left over from an earlier session. Without this, a nak carrying seq+1 would pass for an ack.
        for _ in range(3):
            self.ser.write(self._frame([]))
            ack = self._wait_ack()
            if ack is not None:
                self.seq = ack
                return
        raise RuntimeError("no reply from the board (is this the Klipper port, -if00?)")

    def close(self):
        self.ser.close()

    def _frame(self, cmd):
        out = [self.mp.MESSAGE_MIN + len(cmd), self.mp.MESSAGE_DEST | self.seq] + cmd
        out += self.mp.crc16_ccitt(out)
        out.append(self.mp.MESSAGE_SYNC)
        return bytes(out)

    def send(self, msg):
        cmd = self.parser.create_command(msg)
        for attempt in range(3):
            self.ser.write(self._frame(cmd))
            ack = self._wait_ack()
            if ack is None:
                continue
            if ack == ((self.seq + 1) & 0x0f):
                self.seq = ack
                return
            self.seq = ack  # the board expects another sequence number (left over from an earlier session)
        raise RuntimeError("no ack from the board for %r" % msg)

    def _blocks(self, timeout):
        end = time.time() + timeout
        while time.time() < end:
            self.buf += self.ser.read(256)
            while self.buf:
                n = self.parser.check_packet(self.buf)
                if n == 0:
                    break
                if n < 0:
                    self.buf = self.buf[1:]
                    continue
                block, self.buf = self.buf[:n], self.buf[n:]
                yield block

    def _wait_ack(self):
        self.pending = getattr(self, "pending", [])
        for block in self._blocks(0.5):
            if len(block) == self.mp.MESSAGE_MIN:
                return block[1] & 0x0f
            self.pending.append(self.parser.parse(block))
        return None

    def responses(self, timeout):
        pending, self.pending = getattr(self, "pending", []), []
        for p in pending:
            yield p
        for block in self._blocks(timeout):
            if len(block) > self.mp.MESSAGE_MIN:
                yield self.parser.parse(block)

    def query(self, msg, name, timeout=1.0):
        self.send(msg)
        for p in self.responses(timeout):
            if p["#name"] == name:
                return p
        raise RuntimeError("no %s response to %r" % (name, msg))


def identify(link):
    data = b""
    while True:
        p = link.query("identify offset=%d count=40" % len(data), "identify_response")
        if p["offset"] != len(data):
            continue
        if not p["data"]:
            break
        data += bytes(p["data"])
    link.parser.process_identify(data)
    return len(data)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", required=True, help="the board's Klipper port (-if00 / first COM port)")
    ap.add_argument("--data-port", help="the board's data port (-if02 / second COM port): upload a test pass if needed")
    ap.add_argument("--klipper", required=True, help="Klipper checkout (for klippy/msgproto.py)")
    ap.add_argument("--addon", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..",
                                                    "polydye-klipper"),
                    help="polydye-klipper checkout, for its upload tool (default: next to this repository)")
    ap.add_argument("--pass", dest="pass_id", default="0:0", help="LAYER:PASS to schedule (default 0:0)")
    ap.add_argument("--speed", type=float, default=50., help="pass speed in mm/s for the column period")
    ap.add_argument("--dpi", type=float, default=600.)
    ap.add_argument("--reset", action="store_true", help="reset the board first (needed if it is configured or shut down)")
    args = ap.parse_args()
    sys.path.insert(0, os.path.join(args.klipper, "klippy"))
    import msgproto

    if args.reset:
        link = Link(args.port, msgproto)
        identify(link)
        # The board restarts at once (as for Klipper's FIRMWARE_RESTART): no ack, and the port disappears.
        link.ser.write(link._frame(link.parser.create_command("reset")))
        try:
            link.close()
        except Exception:
            pass
        print("reset sent; waiting for the board to come back")
        time.sleep(5.)
    link = Link(args.port, msgproto)
    try:
        size = identify(link)
        consts = link.parser.get_constants()
        check(consts.get("MCU") == "esp32s3-polydye", "identify: %d-byte dictionary, MCU=%s, version %s"
              % (size, consts.get("MCU"), link.parser.get_version_info()[0]))
        freq = float(consts["CLOCK_FREQ"])

        samples = []
        for _ in range(6):
            t = time.perf_counter()
            c = link.query("get_clock", "clock")["clock"]
            samples.append((t, c))
            time.sleep(0.2)
        (t0, c0), (t1, c1) = samples[0], samples[-1]
        rate = ((c1 - c0) & 0xffffffff) / (t1 - t0)
        check(abs(rate / freq - 1.) < 0.02, "board clock runs at %.4f MHz (CLOCK_FREQ %.0f)" % (rate / 1e6, freq))

        cfg = link.query("get_config", "config")
        if cfg["is_shutdown"]:
            check(False, "board is shut down; run again with --reset")
            return 1
        if cfg["is_config"]:
            check(False, "board was already configured (by Klipper or an earlier run); run again with --reset")
            return 1
        link.send("allocate_oids count=1")
        link.send("config_polydye oid=0")
        link.send("finalize_config crc=1234")
        cfg = link.query("get_config", "config")
        check(cfg["is_config"] == 1 and cfg["crc"] == 1234, "configured (move_count %d)" % cfg["move_count"])

        layer, pass_num = (int(v) for v in args.pass_id.split(":"))
        query_pass = "polydye_query_pass oid=0 layer=%d pass=%d" % (layer, pass_num)
        info = link.query(query_pass, "polydye_pass_info")
        if not info["present"] and args.data_port:
            sys.path.insert(0, os.path.join(args.addon, "scripts"))
            try:
                import polydye_upload
            except ImportError:
                check(False, "--data-port needs a polydye-klipper checkout (not found at %s; use --addon)" % args.addon)
                return 1
            data = polydye_upload.DataPort(args.data_port)
            try:
                cart = polydye_upload.CARTS[data.hello()["cart"]]
                data.put(layer, pass_num, cart, 0, polydye_upload.pattern_data("alternate", 600))
            finally:
                data.close()
            check(True, "uploaded a 600-column test pass over the data port")
            info = link.query(query_pass, "polydye_pass_info")
        if not check(info["present"], "pass %d/%d is stored: %d columns, %s cartridge"
                     % (layer, pass_num, info["columns"], "black" if info["cart"] else "color")):
            print("      create it first: `passes make %d %d checker 600` on the board console, or use --data-port"
                  % (layer, pass_num))
            return 1

        link.send("polydye_set_mode oid=0 boost=0 live=0")
        period = 25.4 / args.dpi / args.speed * freq
        whole, frac = int(period), int(round((period - int(period)) * 65536)) & 0xffff
        start = (link.query("get_clock", "clock")["clock"] + int(0.3 * freq)) & 0xffffffff
        link.send("polydye_schedule oid=0 clock=%d period=%d frac=%d layer=%d pass=%d"
                  % (start, whole, frac, layer, pass_num))
        duration = info["columns"] * period / freq
        # Keep polling the clock while the pass runs, as Klipper does every second: the board shuts down after
        # 5 s without hearing from its host.
        shutdowns = []
        end = time.time() + 0.3 + duration + 0.3
        while time.time() < end:
            link.send("get_clock")
            for p in link.responses(min(1., max(0., end - time.time()))):
                if p["#name"] == "shutdown":
                    shutdowns.append(p)
        st = link.query("polydye_query oid=0", "polydye_status")
        late_us = st["late_max"] / freq * 1e6
        check(st["passes"] >= 1 and st["faults"] == 0 and st["queued"] == 0,
              "dry-run pass printed: passes=%d faults=%d (%.2f s at %.0f mm/s)"
              % (st["passes"], st["faults"], duration, args.speed))
        check(late_us < 50., "worst column lateness %.1f us (limit a quarter period, %.0f us)"
              % (late_us, period / freq * 1e6 / 4))
        for p in shutdowns + list(link.responses(0.2)):
            if p["#name"] == "shutdown":
                check(False, "board shut down: %s" % p.get("static_string_id"))
    finally:
        link.close()
    print("%d/%d checks passed" % (sum(results), len(results)))
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
