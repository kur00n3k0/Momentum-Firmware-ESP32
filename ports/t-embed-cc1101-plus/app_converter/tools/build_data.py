#!/usr/bin/env python3
"""Make web/data.js, all that the app converter knows about this firmware

    tools/build.sh board                                           # first
    app_converter/tools/build_data.py path/to/flipper/firmware.elf

Needed again when the list of functions of the firmware, the types in its headers or the files in
runtime/ change. Requires an activated ESP-IDF environment.

firmware.elf is the one of a Flipper Zero with the same API version, for its types. It is part of the
SDK, flipper-z-f7-sdk-*.zip in the releases of Momentum.

The result has two parts:

 1. runtime/, compiled. It becomes a part of every converted application.
 2. The functions of the firmware, and how to call those where the calling conventions or the types of
    ARM and Xtensa differ. Found by comparing the debug information of both firmwares.
"""

import argparse
import base64
import csv
import hashlib
import json
import pathlib
import re
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
CONVERTER = HERE.parent
PORT = CONVERTER.parent
sys.path[:0] = [str(HERE), str(PORT / "tools")]
sys.dont_write_bytecode = True

import faps  # noqa: E402
from dwarf_types import Types  # noqa: E402
from elftools.elf.elffile import ELFFile  # noqa: E402

HEADER = (CONVERTER / "runtime/bridge.h").read_text()

# From bridge.h
CONSTANTS = {
    name: int(value, 0)
    for name, value in re.findall(r"#define ((?:ARG|RESULT|MODE|STUB)_\w+) +(\w+)", HEADER)
}
SPECIALS = re.findall(r"^\s*(SPECIAL_\w+),", HEADER, re.M)
CONSTANTS.update({name: i for i, name in enumerate(SPECIALS)})

SPECIAL_FUNCTIONS = {
    "__furi_crash_implementation": "SPECIAL_CRASH",
    "__furi_halt_implementation": "SPECIAL_CRASH",
    "furi_thread_alloc_ex": "SPECIAL_THREAD_STACK",
    "furi_thread_alloc_service": "SPECIAL_THREAD_STACK",
    "furi_thread_set_stack_size": "SPECIAL_THREAD_STACK",
    "furi_record_open": "SPECIAL_RECORD_OPEN",
    "furi_pubsub_subscribe": "SPECIAL_SUBSCRIBE",
    "furi_pubsub_publish": "SPECIAL_PUBLISH",
    "notification_message": "SPECIAL_NOTIFICATION",
    "notification_message_block": "SPECIAL_NOTIFICATION",
    "notification_internal_message": "SPECIAL_NOTIFICATION",
    "notification_internal_message_block": "SPECIAL_NOTIFICATION",
    "subghz_environment_set_protocol_registry": "SPECIAL_PROTOCOLS",
    "furi_mutex_release": "SPECIAL_MUTEX_RELEASE",
    "furi_stream_buffer_alloc": "SPECIAL_BUFFER_ALLOC",
    "furi_timer_start": "SPECIAL_TIMER_START",
    "furi_timer_restart": "SPECIAL_TIMER_START",
    "free": "SPECIAL_FREE",
    "furi_mutex_free": "SPECIAL_FREE",
}

# In place of functions and variables that only the Flipper has
REPLACEMENTS = {
    "__aeabi_f2d": "bridge_f2d",
    "__aeabi_uldivmod": "bridge_uldivmod",
    "SystemCoreClock": "bridge_system_core_clock",
}
ALIASES = {"__wrap_strtod": "strtod", "__wrap_strtof": "strtof"}

# Structures with other offsets here, which are only used during the call. They get converted.
# The others belong to somebody for longer, or have parts that no conversion can make up for.
CONVERTED = {
    "InputEvent",
    "GapConfig",
    "GapExtraBeaconConfig",
    "FuriStringUTF8State",
    "CliAnsiParserResult",
    "LoaderEvent",
}

# The application only passes on pointers to these, which it got from the firmware
PASSED_ON = {
    "FuriHalI2cBusHandle",
    "FuriHalSpiBusHandle",
    "SubGhzProtocolRegistry",
    "SubGhzProtocol",
    "NotificationSequence",  # see SPECIAL_NOTIFICATION
    "NotificationMessage",
    "FILE",
    "__FILE",
    "ViewPort",
}

# Not a pointer to an opaque structure: applications access pins themselves, see GpioPin in bridge.h
PINS = {"GpioPin", "GpioPinRecord"}

# Why something is missing. The first match counts.
REASONS = [
    (r"furi_hal_serial|gpio_usart|LL_L?P?USART", "a serial port (UART)"),
    (r"lfrfid|furi_hal_rfid|t5577|em4305|protocol_dict", "125 kHz RFID"),
    (r"ibutton|onewire|maxim_crc8", "iButton"),
    (r"furi_hal_nfc|st25r3916|gpio_nfc", "the NFC chip of the Flipper"),
    (r"furi_hal_crypto|furi_hal_hid_u2f", "the key store of the Flipper"),
    (r"furi_hal_usb_ccid|usbd_devfs", "the USB controller of the Flipper"),
    (r"gpio_|furi_hal_resources|furi_hal_i2c_bus|furi_hal_spi", "free GPIO pins"),
    (r"furi_hal_adc|furi_hal_pwm|signal_reader|digital_s", "timers or converters on GPIO pins"),
    (r"LL_|furi_hal_|SystemCoreClock", "hardware registers of the Flipper"),
]


def reason_for(name):
    for pattern, reason in REASONS:
        if re.match(pattern, name):
            return reason
    return "a function this firmware does not have"


def number(name):
    return CONSTANTS[name]


class Unsupported(Exception):
    pass


class Bridge:
    """Compares both sides of functions and describes the differences in the format of bridge.h"""

    def __init__(self, arm, native):
        self.arm = arm
        self.native = native
        self.layouts = []
        self.callbacks = []
        self.pins = []
        self._layout_index = {}
        self._callback_index = {}
        self._active = set()  # structures whose callbacks are being looked at
        headers = set()
        with faps.API_SYMBOLS.open(newline="") as file:
            for row in csv.DictReader(file):
                if row["entry"] == "Header" and row["status"] == "+":
                    headers.add(pathlib.PurePath(row["name"]).name)
        self.headers = headers

    # Types

    def fields(self, types, kind, base=0, path=""):
        """All plain fields: path, offset, size, is an enumeration. A bit field counts as its bytes."""
        kind = types.resolve(kind)
        if kind[0] == "struct" or kind[0] == "union":
            for index, (name, offset, bits, field) in enumerate(kind[3]):
                inner = f"{path}.{name or index}"
                if bits:
                    start, width = bits
                    yield inner, base * 8 + start, width, "bits"
                else:
                    yield from self.fields(types, field, base + offset, inner)
        elif kind[0] == "array":
            size = types.size(kind[2])
            element = types.resolve(kind[2])
            if element[0] in ("base", "pointer"):
                yield path, base, size * kind[1], "array"
            else:
                for i in range(kind[1]):
                    yield from self.fields(types, kind[2], base + i * size, f"{path}[{i}]")
        else:
            yield path, base, types.size(kind), kind[0]

    def compare(self, arm_kind, native_kind):
        """same, wider (enumerations fill their gaps) or moved, and the fields of both"""
        arm = list(self.fields(self.arm, arm_kind))
        native = {f[0]: f for f in self.fields(self.native, native_kind)}
        if self.native.resolve(native_kind)[0] == "opaque":
            return "same", []
        result = "same"
        pairs = []
        for path, offset, size, kind in arm:
            other = native.pop(path, None)
            if other is None or other[3] != kind:
                return "different", []
            if kind == "bits":
                if (offset, size) != other[1:3]:
                    return "different", []
                first, last = offset // 8, (offset + size - 1) // 8
                pairs.append((first, first, last - first + 1, last - first + 1))
                continue
            if offset != other[1]:
                result = "moved"
            elif size != other[2]:
                if kind != "enum":
                    return "different", []
                result = "wider" if result == "same" else result
            pairs.append((offset, other[1], size, other[2]))
        if native:
            return "different", []
        if self.arm.size(arm_kind) != self.native.size(native_kind):
            result = "moved"
        return result, pairs

    def is_opaque(self, name):
        """Is the structure only defined within the firmware?"""
        return name is not None and self.arm.files.get(name) not in self.headers

    # Tables

    def layout(self, arm_kind, native_kind, pairs, only_gaps):
        if only_gaps:
            pairs = [p for p in pairs if p[2] != p[3]]
        merged = []
        for pair in sorted(set(pairs)):
            last = merged[-1] if merged else None
            if (
                last
                and pair[0] == last[0] + last[2]
                and pair[1] == last[1] + last[2]
                and last[2] == last[3]
                and pair[2] == pair[3]
            ):
                merged[-1] = (last[0], last[1], last[2] + pair[2], last[3] + pair[3])
            else:
                merged.append(pair)
        key = (self.arm.size(arm_kind), self.native.size(native_kind), tuple(merged))
        if key not in self._layout_index:
            self._layout_index[key] = len(self.layouts)
            words = [key[0], key[1], len(merged), 0]
            for pair in merged:
                words += pair
            self.layouts.append(words)
        return self._layout_index[key]

    def callback(self, arm_kind, native_kind):
        """Number of the description of a function pointer, 0 if there is nothing to describe"""
        arm_kind, native_kind = self.arm.resolve(arm_kind), self.native.resolve(native_kind)
        if arm_kind[0] != "function" or native_kind[0] != "function":
            return 0
        description = self.describe(arm_kind, native_kind, None, True)
        if description is None:
            return 0
        key = bytes(description)
        if key not in self._callback_index:
            self.callbacks.append(description)
            self._callback_index[key] = len(self.callbacks)
        return self._callback_index[key]

    # Functions

    def argument(self, arm_kind, native_kind, function, to_application=False):
        """[operation, parameters...] for one argument"""
        arm, native = self.arm.resolve(arm_kind), self.native.resolve(native_kind)
        word = [number("ARG_WORD")]
        if arm_kind[0] == "typedef" and "va_list" in arm_kind[1]:
            return [number("ARG_VA_LIST")]
        if arm[0] == "base":
            if arm[2] == 8:
                return [number("ARG_DOUBLE" if arm[1] == "double" else "ARG_PAIR")]
            return [number("ARG_FLOAT")] if arm[1] == "float" else word
        if arm[0] in ("struct", "union"):
            state, _ = self.compare(arm, native)
            # An application only reads the lower byte of an enumeration, so it can get a wider one
            if state != "same" and not (state == "wider" and to_application):
                raise Unsupported(f"passes the structure {arm_kind[-1]}")
            kinds = {f[3] for f in self.fields(self.arm, arm)}
            if "base" in kinds and self._has_float(arm):
                raise Unsupported("passes a structure with floats")
            return word * ((arm[2] + 3) // 4)
        if arm[0] == "enum" and (values := self.values(arm, native)):
            if to_application:
                raise Unsupported(f"passes the enumeration {arm_kind[-1]}")
            return [number("ARG_MAP"), len(values), *values]
        if arm[0] != "pointer" or native[0] != "pointer":
            return word

        target, native_target = arm[1], native[1]
        resolved = self.arm.resolve(target)
        if resolved[0] == "function":
            index = self.callback(target, native_target)
            return [number("ARG_CALLBACK"), index] if index else word
        if resolved[0] == "enum":
            size = self.native.size(native_target)
            if self.values(resolved, self.native.resolve(native_target)):
                raise Unsupported(f"passes a pointer to {arm_kind[1][-1]}")
            if size and size != resolved[2]:
                return [number("ARG_ENUM"), resolved[2]]
            return word
        if resolved[0] not in ("struct", "union"):
            return word

        names = {target[1] if target[0] in ("typedef", "named") else None, resolved[1]}
        if names & PASSED_ON or self.is_opaque(resolved[1]):
            return word
        if names & PINS:
            if "GpioPin" in names and not to_application:
                return [number("ARG_GPIO")]
            raise Unsupported("free GPIO pins")
        state, pairs = self.compare(target, native_target)
        if state == "same":
            key = resolved[1] or str(target)
            if key in self._active:
                return word
            self._active.add(key)
            try:
                return self.table(resolved, native_target) or word
            finally:
                self._active.remove(key)
        if state == "wider":
            return [number("ARG_PAD"), self.layout(target, native_target, pairs, True)]
        if state == "moved" and names & CONVERTED:
            index = self.layout(target, native_target, pairs, False)
            return [number("ARG_CONVERT"), index, number("MODE_IN") | number("MODE_OUT")]
        raise Unsupported(f"the structure {next(iter(names - {None}), 'without a name')}")

    def table(self, arm, native_kind):
        """A structure with functions, some of which need a description"""
        entries = []
        native = self.native.resolve(native_kind)
        if native[0] not in ("struct", "union"):
            return None
        fields = {f[0]: f for f in native[3]}
        for name, offset, _, kind in arm[3]:
            pointer = self.arm.resolve(kind)
            if pointer[0] != "pointer" or self.arm.resolve(pointer[1])[0] != "function":
                continue
            other = self.native.resolve(fields[name][3])
            index = self.callback(pointer[1], other[1])
            if index:
                entries += [offset, index]
        return [number("ARG_TABLE"), len(entries) // 2, *entries] if entries else None

    @staticmethod
    def values(arm, native):
        """Numbers here for those on ARM, None if they are the same"""
        if native[0] != "enum":
            return None
        here = dict(native[3])
        if all(here.get(name, value) == value for name, value in arm[3]):
            return None
        table = list(range(max(value for _, value in arm[3]) + 1))
        for name, value in arm[3]:
            table[value] = here.get(name, 255)
        return table

    def _has_float(self, kind):
        kind = self.arm.resolve(kind)
        if kind[0] == "base":
            return kind[1] in ("float", "double")
        if kind[0] == "array":
            return self._has_float(kind[2])
        return kind[0] in ("struct", "union") and any(self._has_float(f[3]) for f in kind[3])

    def result(self, arm_kind, native_kind):
        arm = self.arm.resolve(arm_kind)
        if arm[0] == "base" and arm[1] in ("float", "double"):
            return number("RESULT_FLOAT" if arm[1] == "float" else "RESULT_DOUBLE")
        if arm[0] in ("struct", "union"):
            if self.compare(arm, native_kind)[0] != "same" or self._has_float(arm):
                raise Unsupported(f"returns the structure {arm_kind[-1]}")
            if 4 < arm[2] <= 16:
                return number("RESULT_STRUCT") | arm[2] - 1
        if arm[0] == "pointer":
            target = arm[1]
            resolved = self.arm.resolve(target)
            native = self.native.resolve(native_kind)
            if resolved[0] in ("struct", "union") and native[0] == "pointer":
                names = {target[1] if target[0] in ("typedef", "named") else None, resolved[1]}
                if names & PINS:
                    raise Unsupported("free GPIO pins")
                if not names & PASSED_ON and not self.is_opaque(resolved[1]):
                    if self.compare(target, native[1])[0] in ("moved", "different"):
                        raise Unsupported(
                            f"the structure {next(iter(names - {None}), 'without a name')}"
                        )
        return number("RESULT_WORDS")

    def describe(self, arm, native, name, to_application=False):
        """None if copying words is enough"""
        special = number(SPECIAL_FUNCTIONS.get(name, "SPECIAL_NONE"))
        result = self.result(arm[1], native[1])
        arguments = []
        for arm_kind, native_kind in zip(arm[2], native[2]):
            operation = self.argument(arm_kind, native_kind, name, to_application)
            if self.arm.resolve(arm_kind)[0] in ("struct", "union") and len(operation) > 1:
                # The ESP32 does not split a structure between registers and stack
                if len(arguments) < 6 < len(arguments) + len(operation):
                    raise Unsupported("passes a structure partly on the stack")
                arguments += [[word] for word in operation]
                continue
            arguments.append(operation)
        plain = {number("ARG_WORD"), number("ARG_PAIR")}
        if not special and not result and all(a[0] in plain for a in arguments):
            return None
        return [result, special, len(arguments), *(b for a in arguments for b in a)]

    # The list of functions has its own notation for types

    def parse(self, types, text):
        text = re.sub(r"\b(const|volatile|struct|enum|union|register)\b", " ", text).strip()
        if "(*" in text or "(" in text:
            return ("pointer", ("opaque", None))  # function pointers without a typedef
        stars = text.count("*") + (1 if "[" in text else 0)
        name = re.sub(r"\[.*?\]|\*", "", text).strip()
        simple = {
            "void": ("void",),
            "float": ("base", "float", 4),
            "double": ("base", "double", 8),
            "long long": ("base", "long long", 8),
            "unsigned long long": ("base", "long long", 8),
            "uint64_t": ("base", "uint64_t", 8),
            "int64_t": ("base", "int64_t", 8),
        }
        if name in simple:
            kind = simple[name]
        elif name in types.typedefs:
            kind = ("typedef", name)
        elif name in types.records:
            kind = ("named", name)
        else:
            kind = ("base", name, 4) if not stars else ("opaque", name)
        for _ in range(stars):
            kind = ("pointer", kind)
        return kind

    def function(self, row):
        parameters, depth, current = [], 0, ""
        for c in row["params"] + ",":
            if c == "," and depth == 0:
                if current.strip() and current.strip() != "void":
                    parameters.append(current.strip())
                current = ""
                continue
            depth += (c in "([") - (c in ")]")
            current += c
        variadic = "..." in parameters
        parameters = [p for p in parameters if p != "..."]
        sides = [
            (
                "function",
                self.parse(types, row["type"]),
                tuple(self.parse(types, p) for p in parameters),
            )
            for types in (self.arm, self.native)
        ]
        if variadic:
            return [number("RESULT_WORDS"), number("SPECIAL_VARIADIC"), 0]
        return self.describe(*sides, row["name"])

    def variable(self, row):
        kind = self.parse(self.arm, row["type"].replace("[]", ""))
        native = self.parse(self.native, row["type"].replace("[]", ""))
        if kind[0] in ("typedef", "named"):
            if kind[1] == "GpioPin":
                self.pins.append(row["name"])
                return
            if kind[1] in PINS:
                raise Unsupported("free GPIO pins")
            if kind[1] in PASSED_ON:
                return
            if self.compare(kind, native)[0] not in ("same", "wider"):
                raise Unsupported(f"the internals of {row['name']}, which differ in this firmware")


# Runtime

RUNTIME_SYMBOLS = [
    "stub_common",
    "bridge_config",
    "bridge_init",
    "bridge_fini",
    *REPLACEMENTS.values(),
]
SECTIONS = {".text": "text", ".rodata": "rodata", ".data": "data", ".bss": "bss"}


def sources_hash():
    """Tells test/converter.test.mjs whether data.js is made from the current files"""
    files = sorted((CONVERTER / "runtime").iterdir())
    return hashlib.sha256(b"".join(file.read_bytes() for file in files)).hexdigest()


def compiler(build):
    commands = json.loads((build / "compile_commands.json").read_text())
    command = next(c["command"] for c in commands if c["file"].endswith("elf_file.c"))
    return command.split()[0]


def build_runtime(build, api_names):
    gcc = compiler(build)
    with tempfile.TemporaryDirectory() as directory:
        work = pathlib.Path(directory)
        (work / "link.ld").write_text(faps.LINKER_SCRIPT)
        elf_path = work / "runtime.elf"
        sources = [CONVERTER / "runtime" / name for name in ("entry.S", "bridge.c", "arm.c")]
        subprocess.run(
            [
                gcc,
                *("-O2", "-g0", "-std=gnu17", "-Wall", "-Wextra", "-Werror", "-mlongcalls"),
                *("-mtext-section-literals", "-ffunction-sections", "-fdata-sections"),
                *("-fno-common", "-fno-math-errno", "-fno-strict-aliasing", "-nostdlib"),
                *("-Wl,--emit-relocs", "-Wl,--gc-sections", "-Wl,--unresolved-symbols=ignore-all"),
                *("-Wl,--no-warn-rwx-segments", f"-Wl,-T,{work / 'link.ld'}", "-Wl,-e,stub_common"),
                *(f"-Wl,-u,{name}" for name in RUNTIME_SYMBOLS),
                *map(str, sources),
                *("-Wl,--start-group", "-lgcc", "-lm", "-Wl,--end-group", "-o", str(elf_path)),
            ],
            check=True,
        )
        with elf_path.open("rb") as file:
            elf = ELFFile(file)
            loaded = [s for s in elf.iter_sections() if s["sh_flags"] & 2 and s["sh_size"]]
            unknown = {s.name for s in loaded} - set(SECTIONS)
            if unknown:
                sys.exit(f"unexpected sections in the runtime: {unknown}")
            bases = {s["sh_addr"] >> 24: SECTIONS[s.name] for s in loaded}
            faps.api_names.update(api_names)
            result = {"sections": {}, "relocations": [], "symbols": {}}
            for section in loaded:
                name = SECTIONS[section.name]
                if section["sh_type"] == "SHT_NOBITS":
                    result["sections"][name] = section["sh_size"]
                    continue
                data = bytearray(section.data())
                relocations, missing = faps.read_relocations(elf, section, data)
                if missing:
                    sys.exit(f"the firmware lacks {', '.join(sorted(missing))}")
                for (index, target), offsets in relocations.items():
                    result["relocations"].append(
                        {
                            "section": name,
                            "target": SECTIONS[target] if index else None,
                            "name": None if index else target,
                            "offsets": offsets,
                        }
                    )
                result["sections"][name] = base64.b64encode(bytes(data)).decode()
            for symbol in elf.get_section_by_name(".symtab").iter_symbols():
                if symbol.name in RUNTIME_SYMBOLS:
                    value = symbol["st_value"]
                    result["symbols"][symbol.name] = [bases[value >> 24], value & 0xFFFFFF]
    if missing := set(RUNTIME_SYMBOLS) - set(result["symbols"]):
        sys.exit(f"missing in the runtime: {missing}")
    return result


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("flipper", type=pathlib.Path, help="firmware.elf of the Flipper SDK")
    parser.add_argument("--build", type=pathlib.Path, default=PORT / "build/board")
    parser.add_argument("--output", type=pathlib.Path, default=CONVERTER / "web/data.js")
    args = parser.parse_args()

    api_names = set((args.build / "firmware_api_names.txt").read_text().split())
    bridge = Bridge(Types(args.flipper), Types(args.build / "momentum_tembed.elf"))
    input_callback = bridge.callback(
        ("function", ("void",), (("pointer", ("typedef", "InputEvent")), ("pointer", ("void",)))),
        ("function", ("void",), (("pointer", ("typedef", "InputEvent")), ("pointer", ("void",)))),
    )
    event = bridge.argument(
        ("pointer", ("typedef", "InputEvent")), ("pointer", ("typedef", "InputEvent")), None
    )

    plain, described, unsupported, missing = [], {}, {}, {}
    with faps.API_SYMBOLS.open(newline="") as file:
        for row in csv.DictReader(file):
            name = row["name"]
            if row["entry"] not in ("Function", "Variable") or row["status"] != "+":
                continue
            if name not in api_names and name not in REPLACEMENTS and name not in ALIASES:
                missing.setdefault(reason_for(name), []).append(name)
                continue
            try:
                if row["entry"] == "Variable":
                    bridge.variable(row)
                    plain.append(name)
                    continue
                if name in REPLACEMENTS:  # has the calling convention of the library
                    plain.append(name)
                    continue
                description = bridge.function(row)
                if description is None:
                    plain.append(name)
                else:
                    described[name] = bytes(description).hex()
            except Unsupported as error:
                reason = str(error)
                if match := re.match(r"(?:the|returns the|passes the) structure (.*)", reason):
                    reason = f"the internals of {match[1]}, which differ in this firmware"
                unsupported.setdefault(reason, []).append(name)

    version = faps.api_version()
    data = {
        "sources": sources_hash(),
        "target": faps.TARGET,
        "api": [version >> 16, version & 0xFFFF],
        "stubSize": number("STUB_SIZE"),
        "runtime": build_runtime(args.build, api_names),
        "replacements": REPLACEMENTS,
        "aliases": ALIASES,
        "layouts": bridge.layouts,
        "callbacks": [bytes(c).hex() for c in bridge.callbacks],
        "inputCallback": input_callback,
        "inputLayout": event[1],
        "pins": bridge.pins,
        "described": described,
        "unsupported": {k: sorted(v) for k, v in sorted(unsupported.items())},
        "missing": {k: sorted(v) for k, v in sorted(missing.items())},
        "plain": sorted(plain),
    }
    args.output.write_text(
        "// Generated by tools/build_data.py\nexport default "
        + json.dumps(data, separators=(",", ":"))
        + ";\n"
    )
    sizes = {k: len(base64.b64decode(v)) if isinstance(v, str) else v
             for k, v in data["runtime"]["sections"].items()}  # fmt: skip
    print(f"runtime: {sizes}")
    print(
        f"{len(plain)} functions and variables as they are, {len(described)} with a description,"
        f" {sum(map(len, unsupported.values()))} not supported"
    )
    print(f"written to {args.output}, {args.output.stat().st_size} bytes")


if __name__ == "__main__":
    main()
