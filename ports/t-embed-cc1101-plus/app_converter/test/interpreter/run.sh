#!/usr/bin/env bash
# Compares runtime/arm.c with QEMU: random instructions with random registers.
# Needs clang, lld and qemu-arm (user mode).
#
#   run.sh [instructions of each kind] [seed]
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
cd "$work"
python3 "$here/generate.py" "${1:-40}" "${2:-1}" >tests.S
target="--target=thumbv7em-none-eabihf -mcpu=cortex-m4 -mfloat-abi=hard -I$here"
clang $target -c tests.S -o tests.o
clang $target -c "$here/guest.S" -o guest_s.o
clang $target -O1 -ffreestanding -c "$here/guest.c" -o guest.o
ld.lld -Ttext=0x3C020000 -Tdata=0x3D000000 --section-start=.rodata=0x3C800000 \
    --section-start=.state=0x3D010000 -e _start tests.o guest_s.o guest.o -o guest.elf
qemu-arm -cpu max guest.elf >expected.bin
gcc -O2 -g -Wall -Wextra -Wno-unused-function -fsanitize=undefined -fno-sanitize=alignment,shift,signed-integer-overflow,null,pointer-overflow \
    "$here/host.c" "$here/../../runtime/arm.c" -lm -o host
./host guest.elf expected.bin
