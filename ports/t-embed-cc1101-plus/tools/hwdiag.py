#!/usr/bin/env python3
"""Send keys to the hwdiag firmware and print (and optionally append to a log) the answers.

    tools/hwdiag.py /dev/ttyACM0 0 --log bringup.log
"""

import argparse
import sys
import time

import serial


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("port")
    parser.add_argument("keys", help="checks to run, one character each, 0 for all automatic ones")
    parser.add_argument("--log")
    parser.add_argument("--timeout", type=float, default=40, help="seconds per check")
    args = parser.parse_args()

    log = open(args.log, "a", encoding="utf-8") if args.log else None
    result = 0
    # Leave DTR and RTS alone: clearing them one after the other looks like a reset request
    port = serial.Serial(args.port, 115200, timeout=0.2)
    with port:
        port.reset_input_buffer()
        for key in args.keys:
            port.write(f"!{key}".encode())
            deadline = time.monotonic() + args.timeout
            while time.monotonic() < deadline:
                line = port.readline().decode(errors="replace").rstrip()
                if not line:
                    continue
                print(line, flush=True)
                if log:
                    log.write(line + "\n")
                if line.startswith(f"[{key}] end"):
                    break
            else:
                print(f"No answer to '{key}' within {args.timeout:.0f} s", file=sys.stderr)
                result = 1
    return result


if __name__ == "__main__":
    try:
        sys.exit(main())
    except serial.SerialException:
        # Expected for the deep sleep check
        print("The board disconnected")
