#!/usr/bin/env python3
"""ESPIB bench: drives the bus from the USB terminal and checks the result
with a Kingst LA2016 via sigrok-cli and the ieee488 decoder.

  tools/bench/bench.py                  run all tests
  tools/bench/bench.py deadbeef walk    run selected tests
  tools/bench/bench.py --list           list tests
  tools/bench/bench.py --flash          flash the firmware first (idf.py)

  tools/bench/bench.py readback         without logic analyzer

Needs firmware with CONFIG_GPIB_LINE_TEST (menuconfig, GPIB). The tests drive
single lines, which can disturb instruments on the bus.

Flow per test: arm the LA (wait until libsigrok reports "sampling"), send the
firmware commands, wait for the capture, decode, compare with the expectation.
LA channel mapping comes from the PulseView session in tools/sigrok/.
Captures are kept in tools/bench/captures/<test>.sr for PulseView.
"""
import argparse
import collections
import configparser
import os
import re
import subprocess
import sys
import threading
import time
from pathlib import Path

import serial

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
SESSION = ROOT / "tools/sigrok/gpib_dummy_la2016_setup"
FW_DIR = ROOT / "Software/ESPIB"
CAPTURES = HERE / "captures"
IDF_ACTIVATE = os.environ.get("IDF_ACTIVATE",
                              str(Path.home() / ".espressif/tools/activate_idf_v6.1.sh"))
LA_DRIVER = "kingst-la2016"
ARM_TIMEOUT = 15.0      # first open after plugging in uploads the FPGA bitstream
CAPTURE_TIMEOUT = 5.0   # after the last command; longer means: no trigger

# Bit order of ++lines
LINES = ["DIO1", "DIO2", "DIO3", "DIO4", "DIO5", "DIO6", "DIO7", "DIO8",
         "DAV", "NRFD", "NDAC", "ATN", "EOI", "SRQ", "IFC", "REN"]


class BenchError(Exception):
    pass


def load_channel_map(path):
    """GPIB line name -> LA channel, read from the PulseView session file."""
    cp = configparser.RawConfigParser(strict=False)
    cp.optionxform = str
    cp.read(path)
    sec = cp["decode_signal0"]
    chmap = {}
    for key, name in sec.items():
        m = re.fullmatch(r"channel(\d+)\\name", key)
        ch = m and sec.get(f"channel{m.group(1)}\\assigned_signal_name")
        if ch:
            chmap[name.split("/")[0].upper()] = ch
    return chmap


def run(args):
    return subprocess.run(args, check=True, capture_output=True, text=True).stdout


# --------------------------------------------------------------------------- ESP

class Esp:
    """The terminal of the bridge"""

    def __init__(self, port, verbose):
        self.ser = serial.Serial(port, 115200, timeout=2)
        self.verbose = verbose
        self.ser.reset_input_buffer()
        self.send("")       # ends an incomplete line
        self.send("++verbose 0")
        for query in ("++ver", "++lines 0"):
            self.send(query)
            if not (reply := self._readline()) or "Unrecognized" in reply:
                raise BenchError(f"ESP: no answer to {query}, firmware without CONFIG_GPIB_LINE_TEST?")

    def _readline(self):
        line = self.ser.readline().decode(errors="replace").strip()
        if self.verbose and line:
            print(f"    esp: {line}")
        return line

    def send(self, text):
        if self.verbose and text:
            print(f"    esp> {text!r}")
        self.ser.write(text.encode() + b"\n")

    def lines(self, *names):
        """Assert exactly these lines, return the set of all asserted lines."""
        self.send(f"++lines {sum(1 << LINES.index(n) for n in names):x}")
        try:
            state = int(self._readline(), 16)
        except ValueError:
            raise BenchError("ESP: no answer to ++lines")
        return {n for i, n in enumerate(LINES) if state >> i & 1}


# --------------------------------------------------------------------------- LA

class Capture:
    """One sigrok-cli acquisition. Construction returns once the LA is armed."""

    def __init__(self, path, chmap, trigger, samplerate, samples, ratio):
        channels = sorted(set(chmap.values()), key=lambda c: int(c[2:]))
        args = ["sigrok-cli", "-l", "5", "-d", LA_DRIVER, "-C", ",".join(channels),
                "-c", f"samplerate={samplerate}:captureratio={ratio}",
                "--samples", str(samples), "-o", str(path)]
        if trigger:
            args += ["--triggers", f"{chmap[trigger]}=f"]
        path.unlink(missing_ok=True)
        self.path = path
        self.log = collections.deque(maxlen=15)
        self.armed = threading.Event()
        self.proc = subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                                     text=True, errors="replace")
        threading.Thread(target=self._pump, daemon=True).start()
        t0 = time.monotonic()
        if not self.armed.wait(ARM_TIMEOUT):
            self.kill()
            raise BenchError("LA: not armed\n      " + "\n      ".join(self.log))
        self.arm_s = time.monotonic() - t0

    def _pump(self):
        for line in self.proc.stderr:
            # libsigrok kingst-la2016 at loglevel 5: "Run state: 0x85ea (sampling, ...)"
            if "Run state" in line and "sampling" in line:
                self.armed.set()
            self.log.append(line.rstrip())

    def finish(self):
        try:
            self.proc.wait(CAPTURE_TIMEOUT)
        except subprocess.TimeoutExpired:
            self.kill()
            raise BenchError("LA: no trigger, bus stayed idle")
        if self.proc.returncode != 0 or not self.path.exists():
            raise BenchError("LA: sigrok-cli failed\n      " + "\n      ".join(self.log))

    def kill(self):
        self.proc.terminate()
        try:
            self.proc.wait(2)
        except subprocess.TimeoutExpired:
            self.proc.kill()


def decode(path, chmap):
    """ieee488 decoder output as tokens, one per byte plus EOI / warnings:
    commands by name ('Unlisten', 'Listen 5'), unnamed ATN bytes as '/xx',
    data bytes as hex ('de')."""
    opts = "ieee488:" + ":".join(f"{n.lower()}={c}" for n, c in chmap.items())
    out = run(["sigrok-cli", "-i", str(path), "-P", opts,
               "-A", "ieee488=raw:cmd:laddr:taddr:saddr:eoi:warning",
               "--protocol-decoder-ann-class", "--protocol-decoder-samplenum"])
    raw, named, extra = {}, {}, []
    for line in out.splitlines():
        m = re.match(r"(\d+)-(\d+) \S+: (\w+): (.*)", line)
        if not m:
            continue
        span, cls, text = (int(m[1]), int(m[2])), m[3], m[4]
        if cls == "raw":
            raw[span] = text
        elif cls == "eoi":
            extra.append((span, "EOI"))
        elif cls == "warning":
            extra.append((span, "WARN " + text))
        else:
            named[span] = text
    events = [(span, named.get(span, text)) for span, text in raw.items()] + extra
    # sort by end sample: EOI starts before its byte but ends after it
    return [text for (start, end), text in sorted(events, key=lambda e: (e[0][1], e[0][0]))]


def states(path, chmap):
    """[(t_us, frozenset of asserted lines)] at every edge, from a VCD export."""
    ch2name = {c: n for n, c in chmap.items()}
    units = {"s": 1e6, "ms": 1e3, "us": 1.0, "ns": 1e-3, "ps": 1e-6}
    ids, scale, low, t, result = {}, 1.0, set(), None, []
    for line in run(["sigrok-cli", "-i", str(path), "-O", "vcd"]).splitlines():
        tok = line.split()
        if not tok:
            continue
        if tok[0] == "$timescale":
            scale = float(tok[1]) * units[tok[2]]
        elif tok[0] == "$var":
            ids[tok[3]] = ch2name.get(tok[4])
        elif tok[0][0] in "#01":
            for x in tok:
                if x[0] == "#":
                    if t is not None:
                        result.append((t, frozenset(low)))
                    t = int(x[1:]) * scale
                elif ids.get(x[1:]):
                    (low.add if x[0] == "0" else low.discard)(ids[x[1:]])
    if t is not None:
        result.append((t, frozenset(low)))
    return result


def segments(st):
    """(duration_us, asserted lines) for every state with a known end."""
    return [(t1 - t0, s) for (t0, s), (t1, _) in zip(st, st[1:])]


# --------------------------------------------------------------------------- bench

class Bench:
    def __init__(self, esp, chmap, address):
        self.esp, self.chmap, self.address = esp, chmap, address
        self.cap = None

    def capture(self, name, trigger, samplerate="10MHz", samples=20_000, ratio=10):
        bench = self

        class _Ctx:
            def __enter__(self):
                CAPTURES.mkdir(exist_ok=True)
                bench.cap = Capture(CAPTURES / f"{name}.sr", bench.chmap, trigger,
                                    samplerate, samples, ratio)
                return bench.cap

            def __exit__(self, exc_type, exc, tb):
                if exc_type:
                    bench.cap.kill()
                else:
                    bench.cap.finish()

        return _Ctx()

    def expect_decoded(self, expect):
        got = decode(self.cap.path, self.chmap)
        return got == expect, " ".join(got) if got == expect else \
            f"expected: {' '.join(expect)}\n      got:      {' '.join(got) or '(nothing)'}"

    def expect_walk(self, min_us):
        seq = []
        for dur, s in segments(states(self.cap.path, self.chmap)):
            if s and dur >= min_us and (not seq or seq[-1] != s):
                seq.append(s)
        got = ["+".join(sorted(s)) for s in seq]
        if got == LINES:
            return True, " ".join(got)
        return False, f"expected: {' '.join(LINES)}\n      got:      {' '.join(got)}"

    def expect_pulse(self, line, min_us):
        longest = current = 0
        for dur, s in segments(states(self.cap.path, self.chmap)):
            current = current + dur if line in s else 0
            longest = max(longest, current)
        return longest >= min_us, f"{line} low {longest:.1f} us"


# --------------------------------------------------------------------------- tests
# Each test returns (ok, detail). Trigger = GPIB line whose falling edge starts the capture.

def test_readback(b):
    """No LA: assert each line, read all lines back (shorts, dead inputs)."""
    bad = []
    idle = b.esp.lines()
    for line in LINES:
        got = b.esp.lines(line) - idle
        if line == "ATN":
            got -= {"NRFD", "NDAC"}     # every instrument answers with these
        if got != {line} - idle:
            bad.append(f"{line}: {' '.join(sorted(got)) or 'none'}")
        if b.esp.lines() != idle:
            bad.append(f"{line}: not released")
    detail = f" ({' '.join(sorted(idle))} asserted by others)" if idle else ""
    return not bad, ("; ".join(bad) or "all lines read back") + detail


def test_walk(b):
    """Each line low once: checks GPIO -> bus -> LA wiring."""
    with b.capture("walk", trigger=LINES[0], samplerate="1MHz", samples=500_000, ratio=2):
        for line in LINES:
            b.esp.lines(line)
        b.esp.lines()
    return b.expect_walk(min_us=100)


def test_ifc(b):
    """IFC pulse, must be >= 100 us (IEEE 488.1)."""
    with b.capture("ifc", trigger="IFC", samplerate="1MHz", samples=5_000, ratio=20):
        b.esp.send("++ifc")
    return b.expect_pulse("IFC", min_us=100)


def test_send(b):
    """Addresses the instrument given with --address and sends LF with EOI."""
    if b.address is None:
        raise BenchError("needs --address")
    with b.capture("send", trigger="ATN", samplerate="5MHz", samples=500_000):
        for text in (f"++addr {b.address}", "++eos 3", "++eoi 1", "\x1b\n"):
            b.esp.send(text)
    return b.expect_decoded(["Talk 0", "Unlisten", f"Listen {b.address}", "0a", "EOI"])


TESTS = {name[5:]: fn for name, fn in globals().items() if name.startswith("test_")}


# --------------------------------------------------------------------------- main

def flash(port):
    print(f"flashing {FW_DIR.relative_to(ROOT)} ...")
    subprocess.run(["bash", "-c", f'. "{IDF_ACTIVATE}" >/dev/null && '
                    f'idf.py -C "{FW_DIR}" -p "{port}" flash'],
                   check=True, stdout=subprocess.DEVNULL)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("tests", nargs="*", help="tests to run (default: all)")
    ap.add_argument("-p", "--port", default="/dev/ttyACM0")
    ap.add_argument("-a", "--address", type=int, help="instrument for the test 'send'")
    ap.add_argument("-l", "--list", action="store_true", help="list tests")
    ap.add_argument("-v", "--verbose", action="store_true", help="show ESP traffic")
    ap.add_argument("--flash", action="store_true", help="flash firmware before testing")
    args = ap.parse_args()

    if args.list:
        for name, fn in TESTS.items():
            print(f"{name:10s} {(fn.__doc__ or '').strip()}")
        return 0
    unknown = [t for t in args.tests if t not in TESTS]
    if unknown:
        ap.error(f"unknown test(s): {' '.join(unknown)}")

    if args.flash:
        flash(args.port)

    chmap = load_channel_map(SESSION)
    esp = Esp(args.port, args.verbose)
    missing = [n for n in LINES if n not in chmap]
    if missing:
        raise BenchError(f"no LA channel for {' '.join(missing)} in {SESSION.name}")
    bench = Bench(esp, chmap, args.address)

    failed = 0
    for name in args.tests or TESTS:
        esp.lines()
        try:
            ok, detail = TESTS[name](bench)
        except BenchError as e:
            ok, detail = False, str(e)
        if args.verbose and bench.cap and bench.cap.path.stem == name:
            detail += f"  [armed after {bench.cap.arm_s:.2f} s]"
        print(f"{name:10s} {'PASS' if ok else 'FAIL'}  {detail}")
        failed += not ok
    esp.send("++rst")       # back to normal operation
    print(f"\n{len(args.tests or TESTS) - failed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except BenchError as e:
        sys.exit(f"error: {e}")
    except KeyboardInterrupt:
        sys.exit(130)
