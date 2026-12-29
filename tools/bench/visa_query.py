#!/usr/bin/env python3
"""Sends one command to an instrument through the bridge and prints the answer.

  tools/bench/visa_query.py <bridge> <gpib address> "*IDN?"
  tools/bench/visa_query.py <bridge> 5 "VDC" --no-read
  tools/bench/visa_query.py <bridge> 5 --stb         serial poll
  tools/bench/visa_query.py <bridge> 5 --clear       selected device clear
  tools/bench/visa_query.py /dev/ttyACM0 5 "*IDN?"   over USB

Needs pyvisa and pyvisa-py, for USB also pyserial.
"""
import argparse
import sys
import time

import pyvisa


def open_device(rm, bridge, address, timeout):
    """Returns the resource and what ends a message for pyvisa-py, which does not send it."""
    if not bridge.startswith(("/dev/", "COM")):
        dev = rm.open_resource(f"TCPIP0::{bridge}::gpib0,{address}::INSTR")
        dev.timeout = timeout
        return dev, b""
    port = rm.open_resource(f"PRLGX-ASRL::{bridge.removeprefix('COM')}::INTFC")
    port.timeout = timeout + 1000
    # pyvisa-py sets 50 ms, too short for most instruments
    port.write_raw(b"++read_tmo_ms %d\n" % timeout)
    dev = rm.open_resource(f"GPIB0::{address.replace(',', '::')}::INSTR")
    dev.port = port     # keeps it open
    return dev, b"\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("bridge", help="IP address or host name, or USB port (/dev/... or COM...)")
    ap.add_argument("address", help="primary address, or primary,secondary")
    ap.add_argument("command", nargs="?")
    ap.add_argument("--no-read", action="store_true", help="only send")
    ap.add_argument("--clear", action="store_true", help="clear the device first")
    ap.add_argument("--stb", action="store_true", help="read the status byte at the end")
    ap.add_argument("--end", default="\n", help=r"appended to the command (default: LF), '' for none")
    ap.add_argument("--timeout", type=int, default=5000, help="ms (default: 5000)")
    args = ap.parse_args()

    rm = pyvisa.ResourceManager("@py")
    try:
        dev, line_end = open_device(rm, args.bridge, args.address, args.timeout)
        if args.clear:
            dev.clear()
            print("cleared")
        if args.command is not None:
            start = time.monotonic()
            dev.write_raw((args.command + args.end).encode("latin-1") + line_end)
            print(f"sent {args.command!r}")
            if not args.no_read:
                answer = dev.read_raw()
                print(f"received {answer!r} after {(time.monotonic() - start) * 1000:.0f} ms")
        if args.stb:
            print(f"status byte 0x{dev.read_stb():02X}")
        dev.close()
    except Exception as e:      # pyvisa-py also raises plain exceptions
        print(f"error: {e}", file=sys.stderr)
        return 1
    finally:
        rm.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
