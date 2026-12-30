#!/usr/bin/env python3
"""Regression test for the Wi-Fi Marauder protocol core, on the host

    tools/test_marauder_protocol.py

Compiles components/furi_hal_tembed/wifi_marauder_protocol.c with the host compiler and runs
the checks in tools/tests/marauder_protocol_test.c. No ESP-IDF, no board, no radio: the
parsing, the 802.11 frame layouts and the pcap record sizes are the same code the firmware
runs. Exits 0 on success, 1 with the failing checks otherwise.
"""

import pathlib
import subprocess
import sys
import tempfile

PORT = pathlib.Path(__file__).resolve().parents[1]
HAL = PORT / "components" / "furi_hal_tembed"
TEST = PORT / "tools" / "tests" / "marauder_protocol_test.c"


def main() -> int:
    with tempfile.TemporaryDirectory() as tmp:
        binary = pathlib.Path(tmp) / "marauder_protocol_test"
        command = [
            "cc",
            "-std=c17",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-fsanitize=address,undefined",
            "-fno-omit-frame-pointer",
            "-g",
            f"-I{HAL / 'include'}",
            str(HAL / "wifi_marauder_protocol.c"),
            str(TEST),
            "-o",
            str(binary),
        ]
        print("+", " ".join(command))
        build = subprocess.run(command, text=True, capture_output=True)
        if build.returncode != 0:
            print(build.stdout, build.stderr, sep="", file=sys.stderr)
            return 1
        run = subprocess.run([str(binary)], text=True)
        return run.returncode


if __name__ == "__main__":
    sys.exit(main())
