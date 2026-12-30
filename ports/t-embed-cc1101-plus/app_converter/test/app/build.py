#!/usr/bin/env python3
"""Build test_app.c for the Flipper Zero, without its SDK

    test/app/build.py test_app.fap

Needs clang, lld and pyelftools. The result is a file as fbt makes it, for the converter.
"""

import pathlib
import struct
import subprocess
import sys
import tempfile

from elftools.elf.elffile import ELFFile

HERE = pathlib.Path(__file__).resolve().parent
FLAGS = (
    "--target=arm-none-eabi -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard "
    "-mlong-calls -mno-movt -fshort-enums -ffreestanding -fno-builtin -fno-common "
    "-std=gnu2x -Os -Wall -Wextra -Werror"
).split()


def main():
    output = pathlib.Path(sys.argv[1])
    api = (87, 1)
    name = b"Converter test"
    manifest = struct.pack("<IIHHHHI32sB32sB", 0x52474448, 1, api[1], api[0], 7, 2048, 1, name, 0, b"", 0)
    with tempfile.TemporaryDirectory() as directory:
        work = pathlib.Path(directory)
        (work / "manifest").write_bytes(manifest)
        subprocess.run(
            ["clang", *FLAGS, "-c", HERE / "test_app.c", "-o", work / "test_app.o"], check=True
        )
        subprocess.run(
            ["llvm-objcopy", f"--add-section=.fapmeta={work / 'manifest'}", work / "test_app.o", output],
            check=True,
        )
    data = bytearray(output.read_bytes())
    with output.open("rb") as file:
        symbol = ELFFile(file).get_section_by_name(".symtab").get_symbol_by_name("test_app")[0]
    struct.pack_into("<I", data, 24, symbol["st_value"])
    output.write_bytes(data)


if __name__ == "__main__":
    main()
