#!/usr/bin/env python3
"""Tests the bridge with a Fluke 45: writes, reads and an unused address.

  tools/fluke45/fluke45.py <bridge>                over the network
  tools/fluke45/fluke45.py /dev/ttyACM0            over USB
  tools/fluke45/fluke45.py <bridge> --queries 500  longer run

Switches the meter through VDC, VAC and OHMS, reads each setting back, and
restores the function it found. Needs pyvisa and pyvisa-py, for USB also pyserial.
"""
import argparse
import sys
import time
from pathlib import Path

import pyvisa

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "bench"))
from visa_query import open_device  # noqa: E402

FUNCTIONS = ["VDC", "VAC", "OHMS"]
OVERLOAD = 1e9


class Meter:
    def __init__(self, dev, line_end):
        self.dev = dev
        self.line_end = line_end

    def write(self, command):
        self.dev.write_raw(command.encode("ascii") + b"\n" + self.line_end)

    def query(self, command):
        self.write(command)
        return self.dev.read_raw().decode("ascii").strip()


def check(name, ok, detail):
    print(f"{'ok  ' if ok else 'FAIL'} {name}: {detail}")
    return ok


def test_functions(meter):
    ok = True
    before = meter.query("FUNC1?")
    try:
        for function in FUNCTIONS:
            meter.write(function)
            got = meter.query("FUNC1?")
            value = float(meter.query("MEAS1?"))
            reading = "overload" if abs(value) >= OVERLOAD else f"{value:g}"
            ok &= check(function, got == function, f"meter reports {got}, reading {reading}")
    finally:
        meter.write(before)
    return ok


def test_queries(meter, count):
    slowest = 0
    for _ in range(count):
        start = time.monotonic()
        float(meter.query("VAL1?"))
        slowest = max(slowest, time.monotonic() - start)
    return check("queries", True, f"{count} readings, slowest {slowest * 1000:.0f} ms")


def test_unused_address(rm, dev, bridge, address):
    """Nobody listens there, so a query must fail instead of returning something."""
    if hasattr(dev, "port"):
        other, line_end = rm.open_resource(f"GPIB0::{address}::INSTR"), b"\n"
    else:
        other, line_end = open_device(rm, bridge, str(address), 2000)
    try:
        answer = Meter(other, line_end).query("*IDN?")
    except Exception as e:      # pyvisa-py also raises plain exceptions
        return check(f"unused address {address}", True, f"error as expected ({type(e).__name__})")
    finally:
        other.close()
    return check(f"unused address {address}", answer == "", f"answered {answer!r}")


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("bridge", help="IP address or host name, or USB port (/dev/... or COM...)")
    ap.add_argument("-a", "--address", type=int, default=5, help="of the meter (default: 5)")
    ap.add_argument("--unused", type=int, default=6, help="address without a device (default: 6)")
    ap.add_argument("--queries", type=int, default=25, help="readings in a row (default: 25)")
    args = ap.parse_args()

    rm = pyvisa.ResourceManager("@py")
    try:
        dev, line_end = open_device(rm, args.bridge, str(args.address), 5000)
        meter = Meter(dev, line_end)
        dev.clear()             # drops what an aborted run left in the meter
        identity = meter.query("*IDN?")
        ok = check("identity", identity.replace(" ", "").startswith("FLUKE,45,"), identity)
        if ok:
            ok &= test_functions(meter)
            ok &= test_queries(meter, args.queries)
            ok &= test_unused_address(rm, dev, args.bridge, args.unused)
        dev.close()
    except Exception as e:      # pyvisa-py also raises plain exceptions
        print(f"error: {type(e).__name__}: {e}", file=sys.stderr)
        return 1
    finally:
        rm.close()
    print("PASSED" if ok else "FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
