#!/usr/bin/env python3
"""Put the web site together: the web flasher with a firmware, and the app converter in apps/.

    npm ci --ignore-scripts                     # once, fetches ESP Web Tools
    ninja -C ../build/board resources           # the files for the microSD card
    ../tools/faps.py                            # and the external apps
    ./build.py ../build/site --firmware ../build/board --apps ../build/faps/sdcard
    python3 -m http.server -d ../build/site     # http://localhost:8000

The firmware is a build of the variant "board", or the artifact of it from GitHub Actions. Without one the web flasher
does not work, but that is enough to work on the app converter.
"""

import argparse
import json
import re
import shutil
import struct
import sys
import zipfile
from datetime import datetime
from pathlib import Path

HERE = Path(__file__).resolve().parent
CONVERTER = HERE.parent / "app_converter" / "web"
ESP_WEB_TOOLS = HERE / "node_modules" / "esp-web-tools"

PROJECT = "momentum_tembed"
IMAGE_MAGIC = 0xE9
CHIP_ESP32S3 = 9
APP_DESCRIPTION_OFFSET = 0x20  # behind the headers of the image and of its first segment
APP_DESCRIPTION_MAGIC = 0xABCD5432
SD_CARD_ZIP = "t-embed-sd-card.zip"


def read_parts(build: Path) -> list[tuple[int, Path]]:
    """Offsets and files as ESP-IDF would flash them"""
    parts = []
    for line in (build / "flash_args").read_text().splitlines():
        if match := re.fullmatch(r"(0x[0-9a-fA-F]+)\s+(\S+)", line.strip()):
            parts.append((int(match[1], 16), build / match[2]))
    if not parts:
        sys.exit(f"{build / 'flash_args'} names no files")
    return sorted(parts)


def check_image(path: Path) -> bytes:
    data = path.read_bytes()
    if data[0] != IMAGE_MAGIC or struct.unpack_from("<H", data, 12)[0] != CHIP_ESP32S3:
        sys.exit(f"{path} is not an image for the ESP32-S3")
    return data


def read_description(path: Path) -> dict:
    """What esp_app_desc_t says about the firmware"""
    data = check_image(path)
    magic, _, _, version, project, time, date = struct.unpack_from(
        "<II8s32s32s16s16s", data, APP_DESCRIPTION_OFFSET
    )
    text = lambda field: field.split(b"\0")[0].decode()
    if magic != APP_DESCRIPTION_MAGIC or text(project) != PROJECT:
        sys.exit(f"{path} is not the firmware of the port")
    built = datetime.strptime(f"{text(date)} {text(time)}", "%b %d %Y %H:%M:%S")
    return {"version": text(version), "built": built.date().isoformat()}


def write_zip(folders: list[Path], target: Path) -> None:
    """One archive with the contents of all folders"""
    files = {}
    for folder in folders:
        for path in folder.rglob("*"):
            name = path.relative_to(folder).as_posix()
            if path.is_file() and files.setdefault(name, path) != path:
                sys.exit(f"{name} is in {files[name]} and in {path}")
    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED) as archive:
        for name, path in sorted(files.items()):
            # A fixed time, so that the same files give the same archive
            info = zipfile.ZipInfo(name, (2026, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            archive.writestr(info, path.read_bytes())


def write_firmware(build: Path, apps: Path, target: Path) -> str:
    parts = read_parts(build)
    by_name = {path.name: path for _, path in parts}
    check_image(by_name["bootloader.bin"])
    description = read_description(by_name[f"{PROJECT}.bin"])
    version = description["version"]

    # A folder per version: a cached manifest can never mix files of two builds
    folder = re.sub(r"[^\w.-]", "_", version)
    (target / folder).mkdir(parents=True)
    for _, path in parts:
        shutil.copyfile(path, target / folder / path.name)

    manifest = {
        "name": "Momentum for T-Embed",
        "version": version,
        "new_install_prompt_erase": True,
        # The firmware has no Improv, and the question for it would end up in its command line
        "new_install_improv_wait_time": 0,
        "builds": [
            {
                "chipFamily": "ESP32-S3",
                "parts": [
                    {"path": f"{folder}/{path.name}", "offset": offset} for offset, path in parts
                ],
            }
        ],
    }
    (target / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")

    resources = build / "resources"
    if not resources.is_dir():
        sys.exit(f"{resources} is missing, build the target 'resources' first")
    # The desktop looks for this file, and says that there are no databases without it
    if not (resources / "Manifest").is_file():
        sys.exit(f"{resources / 'Manifest'} is missing, build the target 'resources' again")
    if not any(apps.glob("apps/**/*.fap")):
        sys.exit(f"{apps} has no apps, run tools/faps.py first")
    write_zip([resources, apps], target / folder / SD_CARD_ZIP)

    commit = re.search(r"(?:^|-g)([0-9a-f]{7,40})(?:-dirty)?$", version)
    info = {
        **description,
        "commit": commit[1] if commit else None,
        "size": sum(path.stat().st_size for _, path in parts),
        "sdCard": f"{folder}/{SD_CARD_ZIP}",
        "sdCardSize": (target / folder / SD_CARD_ZIP).stat().st_size,
    }
    (target / "info.json").write_text(json.dumps(info, indent=2) + "\n")
    return version


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("site", type=Path, help="folder to create, an earlier site gets replaced")
    parser.add_argument("--firmware", type=Path, metavar="BUILD", help="build folder of the firmware")
    parser.add_argument(
        "--apps", type=Path, metavar="FOLDER", help="external apps built for it, by tools/faps.py"
    )
    args = parser.parse_args()

    if args.firmware and not args.apps:
        sys.exit("--firmware needs --apps, the external apps for the microSD card")
    if args.firmware and not ESP_WEB_TOOLS.is_dir():
        sys.exit("ESP Web Tools is missing, run 'npm ci --ignore-scripts' in web_flasher")
    if args.site.exists():
        if any(args.site.iterdir()) and not (args.site / "apps" / "converter.js").is_file():
            sys.exit(f"{args.site} is not empty and not an earlier site")
        shutil.rmtree(args.site)

    shutil.copytree(HERE / "web", args.site)
    shutil.copytree(CONVERTER, args.site / "apps")
    if not args.firmware:
        print(f"{args.site}: without firmware")
        return
    shutil.copytree(ESP_WEB_TOOLS / "dist" / "web", args.site / "esp-web-tools")
    shutil.copyfile(ESP_WEB_TOOLS / "LICENSE", args.site / "esp-web-tools" / "LICENSE")
    version = write_firmware(args.firmware, args.apps, args.site / "firmware")
    print(f"{args.site}: firmware {version}")


if __name__ == "__main__":
    main()
