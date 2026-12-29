#!/usr/bin/env python3
"""Run commands on the CLI of the firmware, and take screenshots.

    tools/cli.py /dev/ttyACM0 "storage list /ext" "input send ok short" --screen desktop.png

Commands run in the given order. "sleep 0.5" waits, "screen <file.png>" saves a picture of
the display (needs Pillow). --screen is the same as a "screen" command at the end.
"""

import argparse
import re
import sys
import time

import serial

PROMPT = ">: "
WIDTH, HEIGHT, SCALE = 128, 64, 4
ANSI = re.compile(r"\x1b\[[0-9;?]*[A-Za-z]")


class Cli:
    def __init__(self, port, timeout):
        self.timeout = timeout
        # Leave DTR and RTS alone: clearing them one after the other looks like a reset
        self.port = self.open_port(port)
        self.port.reset_input_buffer()
        self.port.write(b"\x03")  # Ctrl+C: drop whatever was typed before
        self.read_until_prompt(5)

    @staticmethod
    def open_port(port):
        """Two programs on one port would each get a part of the answers, so wait for the other"""
        deadline = time.monotonic() + 5
        while True:
            try:
                return serial.Serial(port, 115200, timeout=0.01, exclusive=True)
            except serial.SerialException as error:
                if "lock" not in str(error) or time.monotonic() > deadline:
                    raise
            time.sleep(0.1)

    def read_until_prompt(self, timeout):
        """Everything up to a prompt that is followed by silence"""
        text = ""
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            data = self.port.read(4096).decode(errors="replace")
            text += data
            if not data and ANSI.sub("", text).endswith(PROMPT):
                return ANSI.sub("", text)
        raise TimeoutError(f"no prompt, got: {ANSI.sub('', text)[-300:]!r}")

    def run(self, command):
        self.port.write(command.encode() + b"\r")
        text = self.read_until_prompt(self.timeout)
        lines = text.replace("\r", "").split("\n")
        return "\n".join(lines[1:-1]).strip("\n")

    def screenshot(self, path):
        from PIL import Image

        rows = [line for line in self.run("screen").split("\n") if len(line) == WIDTH * 2]
        if len(rows) != HEIGHT // 8:
            raise RuntimeError("Incomplete screenshot")
        image = Image.new("RGB", (WIDTH, HEIGHT), (0xFF, 0x82, 0x00))
        for row, line in enumerate(rows):
            for x, tile in enumerate(bytes.fromhex(line)):
                for bit in range(8):
                    if tile & (1 << bit):
                        image.putpixel((x, row * 8 + bit), (0, 0, 0))
        image.resize((WIDTH * SCALE, HEIGHT * SCALE), Image.NEAREST).save(path)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("port")
    parser.add_argument("commands", nargs="*")
    parser.add_argument("--screen", metavar="FILE")
    parser.add_argument("--timeout", type=float, default=10, help="seconds per command")
    args = parser.parse_args()

    commands = args.commands + ([f"screen {args.screen}"] if args.screen else [])
    cli = Cli(args.port, args.timeout)
    for command in commands:
        name, _, argument = command.partition(" ")
        if name == "sleep":
            time.sleep(float(argument))
        elif name == "screen" and argument:
            cli.screenshot(argument)
        else:
            print(f"> {command}\n{cli.run(command)}", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
