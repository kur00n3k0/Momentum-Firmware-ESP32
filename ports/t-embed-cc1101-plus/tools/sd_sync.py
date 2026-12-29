#!/usr/bin/env python3
"""Copy a folder to the SD card through the CLI of the firmware.

    tools/sd_sync.py /dev/ttyACM0 build/board/resources /ext

Files that are on the card with the same size and MD5 are skipped. The rest is sent as one
tar archive, unpacked on the device and compared again. --dry-run only lists the changes,
--backup keeps copies of the files that are going to be replaced.
Nothing else on the card is touched.
"""

import argparse
import hashlib
import io
import re
import sys
import tarfile
import time
from pathlib import Path

from cli import Cli

ARCHIVE = "sd_sync.tar"
CHUNK = 64 * 1024


def read_until(port, token, timeout=5):
    data = b""
    deadline = time.monotonic() + timeout
    while not data.endswith(token):
        data += port.read(1)
        if time.monotonic() > deadline:
            raise TimeoutError(f"no {token!r}, got: {data[-200:]!r}")
    return data


def remote_files(cli, folder):
    """Sizes of all files in a folder, by their path relative to it"""
    files = {}
    for line in cli.run(f'storage tree "{folder}"').split("\n"):
        match = re.match(r"\s*\[F\] (.*) (\d+)b$", line)
        if match:
            files[match[1].removeprefix(folder).lstrip("/")] = int(match[2])
    return files


def remote_md5(cli, path):
    match = re.search(r"\b[0-9a-f]{32}\b", cli.run(f'storage md5 "{path}"'))
    return match.group() if match else None


def read_file(cli, path):
    port, data = cli.port, b""
    port.write(f'storage read_chunks "{path}" 512\r'.encode())
    read_until(port, b"Size: ")
    size = int(read_until(port, b"\n"))
    while len(data) < size:
        read_until(port, b"Ready?\r\n")
        port.write(b"y")
        end = min(size, len(data) + 512)
        deadline = time.monotonic() + 5
        while len(data) < end:
            data += port.read(end - len(data))
            if time.monotonic() > deadline:
                raise TimeoutError(f"{path}: got {len(data)} of {size} bytes")
    cli.read_until_prompt(5)
    return data


def write_file(cli, path, data):
    cli.run(f'storage remove "{path}"')
    for start in range(0, len(data), CHUNK):
        part = data[start : start + CHUNK]
        cli.port.write(f'storage write_chunk "{path}" {len(part)}\r'.encode())
        read_until(cli.port, b"Ready\r\n")
        cli.port.write(part)
        answer = cli.read_until_prompt(60)
        if "error" in answer:
            raise RuntimeError(f"{path}: {answer.strip()[:200]}")
    if remote_md5(cli, path) != hashlib.md5(data).hexdigest():
        raise RuntimeError(f"{path} arrived damaged")


def extract(cli, archive, folder):
    """Unpack on the device. Slow cards need a second for two files, so watch the progress."""
    cli.port.write(f'storage extract "{archive}" "{folder}"\r'.encode())
    text, last = b"", time.monotonic()
    while not (b"Decompression" in text and text.endswith(b">: ")):
        data = cli.port.read(4096)
        if data:
            last = time.monotonic()
        elif time.monotonic() - last > 30:
            raise TimeoutError(f"unpacking stopped: {text[-200:]!r}")
        text += data
    if b"Decompression success" not in text:
        raise RuntimeError("Unpacking failed")


def compare(cli, source, target):
    """Names of the local files that are missing on the card, and of those that differ"""
    local = {p.relative_to(source).as_posix(): p for p in source.rglob("*") if p.is_file()}
    remote = {}
    for top in {name.split("/")[0] for name in local if "/" in name}:
        remote |= {f"{top}/{n}": s for n, s in remote_files(cli, f"{target}/{top}").items()}
    missing, different = [], []
    for name, path in sorted(local.items()):
        if "/" in name and name not in remote:
            missing.append(name)
            continue
        data = path.read_bytes()
        same = "/" not in name or remote[name] == len(data)
        md5 = remote_md5(cli, f"{target}/{name}") if same else ""
        if md5 is None:
            missing.append(name)
        elif md5 != hashlib.md5(data).hexdigest():
            different.append(name)
    return missing, different


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("port")
    parser.add_argument("source", type=Path)
    parser.add_argument("target", nargs="?", default="/ext")
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("--backup", type=Path, metavar="FOLDER")
    args = parser.parse_args()

    cli = Cli(args.port, 120)
    missing, different = compare(cli, args.source, args.target)
    print(f"{len(missing)} files to add, {len(different)} to replace")
    for name in different:
        print("  replace", name)
    if args.dry_run or not (missing or different):
        return 0

    if args.backup:
        for name in different:
            copy = args.backup / name
            copy.parent.mkdir(parents=True, exist_ok=True)
            copy.write_bytes(read_file(cli, f"{args.target}/{name}"))

    archive = io.BytesIO()
    with tarfile.open(fileobj=archive, mode="w", format=tarfile.USTAR_FORMAT) as tar:
        folders = {p.as_posix() for n in missing + different for p in Path(n).parents}
        for name in sorted(folders - {"."}):
            info = tarfile.TarInfo(name)
            info.type, info.mode = tarfile.DIRTYPE, 0o755
            tar.addfile(info)
        for name in missing + different:
            info = tarfile.TarInfo(name)
            data = (args.source / name).read_bytes()
            info.size = len(data)
            tar.addfile(info, io.BytesIO(data))

    remote = f"{args.target}/{ARCHIVE}"
    start = time.monotonic()
    print(f"Sending {len(archive.getvalue()) // 1024} KB")
    # Fails for folders that exist already
    parts = args.target.strip("/").split("/")
    for depth in range(1, len(parts)):
        cli.run(f'storage mkdir "/{"/".join(parts[: depth + 1])}"')
    write_file(cli, remote, archive.getvalue())
    print(f"Unpacking, sent in {time.monotonic() - start:.0f} s")
    extract(cli, remote, args.target)
    cli.run(f'storage remove "{remote}"')

    missing, different = compare(cli, args.source, args.target)
    if missing or different:
        print("Failed:", *(missing + different), sep="\n  ")
        return 1
    print(f"All files are on the card, {time.monotonic() - start:.0f} s")
    return 0


if __name__ == "__main__":
    sys.exit(main())
