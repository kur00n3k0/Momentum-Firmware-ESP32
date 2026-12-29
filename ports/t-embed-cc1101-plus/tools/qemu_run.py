#!/usr/bin/env python3
"""Boot a qemu build in Espressif's QEMU and wait for its verdict.

    tools/qemu_run.py build/qemu+quick --expect "SMOKE PASS"

Exits with 0 once the expected line shows up, with 1 on a failure line, an unexpected
crash or a timeout. Requires an activated ESP-IDF environment with qemu-xtensa.
"""

import argparse
import pathlib
import subprocess
import sys
import threading

FLASH_SIZE = "16MB"
FAILURES = ("SMOKE FAIL", "Guru Meditation", "[CRASH]", "abort() was called", "Task watchdog got")


def find_qemu() -> str:
    # A distribution QEMU without ESP32 support may shadow the right one
    tools = pathlib.Path.home() / ".espressif" / "tools" / "qemu-xtensa"
    candidates = sorted(tools.glob("*/qemu/bin/qemu-system-xtensa"))
    return str(candidates[-1]) if candidates else "qemu-system-xtensa"


def prepare(build: pathlib.Path) -> tuple[pathlib.Path, pathlib.Path]:
    flash = build / "qemu_flash.bin"
    subprocess.run(
        [
            sys.executable,
            "-m",
            "esptool",
            "--chip=esp32s3",
            "merge_bin",
            f"--output={flash.name}",
            f"--fill-flash-size={FLASH_SIZE}",
            "@flash_args",
        ],
        cwd=build,
        check=True,
        stdout=subprocess.DEVNULL,
    )
    # Same as the default of idf.py qemu: everything blank but the chip revision, 0.3
    efuse = build / "qemu_efuse.bin"
    efuse.write_bytes(bytes(38) + b"\x0c\x00" + bytes(1024 - 40))
    return flash, efuse


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("build", type=pathlib.Path)
    parser.add_argument("--expect", default="SMOKE PASS")
    parser.add_argument("--allow-crash", action="store_true", help="only the timeout is a failure")
    parser.add_argument("--timeout", type=float, default=120, help="seconds")
    parser.add_argument("--qemu", default=find_qemu())
    args = parser.parse_args()

    flash, efuse = prepare(args.build)
    # Unlike idf.py qemu this leaves the timer group watchdogs on: ESP-IDF runs its
    # interrupt and task watchdogs on them, and those are part of what is tested.
    command = [
        args.qemu,
        *("-M", "esp32s3", "-m", "8M", "-nographic", "-nic", "none"),
        *("-drive", f"file={flash},if=mtd,format=raw"),
        *("-drive", f"file={efuse},if=none,format=raw,id=efuse"),
        *("-global", "driver=nvram.esp32s3.efuse,property=drive,value=efuse"),
        *("-serial", "mon:stdio"),
    ]
    qemu = subprocess.Popen(
        command,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        errors="replace",
    )

    timed_out = threading.Event()

    def on_timeout() -> None:
        timed_out.set()
        qemu.kill()

    timer = threading.Timer(args.timeout, on_timeout)
    timer.start()
    result = 1
    try:
        for line in qemu.stdout:
            print(line.rstrip(), flush=True)
            if args.expect in line:
                result = 0
                break
            if not args.allow_crash and any(failure in line for failure in FAILURES):
                break
        else:
            reason = "timeout" if timed_out.is_set() else "QEMU exited"
            print(f"No verdict: {reason}", file=sys.stderr)
    finally:
        timer.cancel()
        qemu.kill()
        qemu.wait()
    return result


if __name__ == "__main__":
    sys.exit(main())
