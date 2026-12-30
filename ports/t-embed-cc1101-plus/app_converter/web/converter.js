/**
 * Converts applications of the Flipper Zero (.fap and .fal) for Momentum on the T-Embed CC1101 Plus
 *
 * The code stays what it is, Thumb-2 instructions. The new file consists of:
 *
 *   .text    the runtime, which executes that code (runtime/arm.c, runtime/bridge.c), and a stub for each
 *            function of the application. A stub is an ordinary function for the firmware.
 *   .rodata  tables for the runtime
 *   .data    settings of the runtime, and the sections of the application, linked together
 *   .bss     memory of both
 *
 * All that depends on addresses are 32-bit words, which the loader of the firmware adjusts.
 * No dependencies, runs in browsers and in Node.js.
 */

const SHT = { PROGBITS: 1, SYMTAB: 2, NOBITS: 8, REL: 9, INIT_ARRAY: 14, FINI_ARRAY: 15 };
const SHF = { WRITE: 1, ALLOC: 2, EXEC: 4 };
const EM_ARM = 40;
const EM_XTENSA = 94;
const R_XTENSA_32 = 1;
const ARM = {
  ABS32: 2,
  REL32: 3,
  THM_CALL: 10,
  CALL: 28,
  JUMP24: 29,
  THM_JUMP24: 30,
  TARGET1: 38,
  V4BX: 40,
  PREL31: 42,
  MOVW: 47,
  MOVT: 48,
};
const FAST_REL_VERSION = 1;
const MANIFEST_MAGIC = 0x52474448;
const ASSETS_MAGIC = 0x4f4c5a44;
const PIN_SIZE = 12; // GpioPin of runtime/bridge.h
const GPIO_PORT = 0x48000000;
const NATIVE_STACK_MIN = 2048;
const NATIVE_STACK_MAX = 4096;

/** What the user can do something about, everything else is a bug */
export class ConversionError extends Error {}

const textDecoder = new TextDecoder();
const textEncoder = new TextEncoder();

const align = (value, alignment) => Math.ceil(value / alignment) * alignment;

/** The hash the loader finds functions by, like scripts/fbt/sdk/hashes.py */
export function symbolHash(name) {
  let hash = 5381;
  for (const byte of textEncoder.encode(name)) hash = (Math.imul(hash, 33) + byte) >>> 0;
  return hash;
}

function decodeBase64(text) {
  return Uint8Array.from(atob(text), (c) => c.charCodeAt(0));
}

function decodeHex(text) {
  return Uint8Array.from(text.match(/../g) ?? [], (byte) => parseInt(byte, 16));
}

const viewOf = (bytes) => new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);

/** Bytes that grow */
class Buffer {
  constructor(bytes = new Uint8Array(0)) {
    this.length = 0;
    this.storage = new Uint8Array(1024);
    this.append(bytes);
  }

  reserve(size) {
    if (size <= this.storage.length) return;
    const storage = new Uint8Array(Math.max(size, this.storage.length * 2));
    storage.set(this.storage);
    this.storage = storage;
  }

  /** @returns where it is */
  append(bytes, alignment = 1) {
    const offset = align(this.length, alignment);
    this.reserve(offset + bytes.length);
    this.storage.set(bytes, offset);
    this.length = offset + bytes.length;
    return offset;
  }

  words(values, alignment = 4) {
    return this.append(new Uint8Array(Uint32Array.from(values).buffer), alignment);
  }

  halves(values, alignment = 4) {
    return this.append(new Uint8Array(Uint16Array.from(values).buffer), alignment);
  }

  get32(offset) {
    return viewOf(this.storage).getUint32(offset, true);
  }

  set32(offset, value) {
    viewOf(this.storage).setUint32(offset, value >>> 0, true);
  }

  bytes() {
    return this.storage.slice(0, this.length);
  }
}

// Reading

function parseElf(bytes) {
  if (bytes.length < 52 || viewOf(bytes).getUint32(0, false) !== 0x7f454c46) {
    throw new ConversionError("This is not an application for the Flipper Zero.");
  }
  const view = viewOf(bytes);
  if (bytes[4] !== 1 || bytes[5] !== 1 || view.getUint16(16, true) !== 1) {
    throw new ConversionError("This is a program, but not an application for the Flipper Zero.");
  }
  const elf = {
    machine: view.getUint16(18, true),
    entry: view.getUint32(24, true),
    sections: [],
  };
  const table = view.getUint32(32, true);
  const count = view.getUint16(48, true);
  if (table + count * 40 > bytes.length) throw new ConversionError("The file is incomplete.");
  for (let i = 0; i < count; i++) {
    const field = (n) => view.getUint32(table + i * 40 + n * 4, true);
    const section = {
      index: i,
      nameOffset: field(0),
      type: field(1),
      flags: field(2),
      size: field(5),
      link: field(6),
      info: field(7),
      alignment: Math.max(1, field(8)),
    };
    const start = field(4);
    if (section.type !== SHT.NOBITS && start + section.size > bytes.length) {
      throw new ConversionError("The file is incomplete.");
    }
    section.data = section.type === SHT.NOBITS ? null : bytes.subarray(start, start + section.size);
    elf.sections.push(section);
  }
  const names = elf.sections[view.getUint16(50, true)]?.data;
  for (const section of elf.sections) section.name = names ? readString(names, section.nameOffset) : "";
  elf.find = (name) => elf.sections.find((section) => section.name === name);
  return elf;
}

function readString(bytes, offset) {
  const end = bytes.indexOf(0, offset);
  return textDecoder.decode(bytes.subarray(offset, end < 0 ? bytes.length : end));
}

function parseSymbols(elf) {
  const table = elf.sections.find((section) => section.type === SHT.SYMTAB);
  if (!table) throw new ConversionError("The file has no symbol table.");
  const strings = elf.sections[table.link].data;
  const view = viewOf(table.data);
  const symbols = [];
  for (let offset = 0; offset + 16 <= table.size; offset += 16) {
    symbols.push({
      name: readString(strings, view.getUint32(offset, true)),
      value: view.getUint32(offset + 4, true),
      type: table.data[offset + 12] & 15,
      weak: table.data[offset + 12] >> 4 === 2,
      section: view.getUint16(offset + 14, true),
    });
  }
  return symbols;
}

function parseManifest(elf) {
  const data = elf.find(".fapmeta")?.data;
  if (!data || data.length < 53 || viewOf(data).getUint32(0, true) !== MANIFEST_MAGIC) {
    throw new ConversionError("The file has no manifest, it is not an application for the Flipper Zero.");
  }
  const view = viewOf(data);
  return {
    api: [view.getUint16(10, true), view.getUint16(8, true)],
    target: view.getUint16(12, true),
    stackSize: view.getUint16(14, true),
    version: `${view.getUint16(18, true)}.${view.getUint16(16, true)}`,
    name: readString(data.subarray(20, 52), 0),
    icon: data[52] ? data.slice(53, 85) : null,
    data,
  };
}

/** Name, version, icon and so on of an application, without converting it */
export function readApplication(bytes) {
  const elf = parseElf(bytes);
  const { data, ...manifest } = parseManifest(elf);
  return { ...manifest, isPlugin: manifest.stackSize === 0, machine: elf.machine };
}

// The functions of the firmware

export class Firmware {
  constructor(data) {
    this.data = data;
    this.known = new Set([...data.plain, ...Object.keys(data.described)]);
    this.reasons = new Map();
    for (const list of [data.missing, data.unsupported]) {
      for (const [reason, names] of Object.entries(list)) {
        for (const name of names) this.reasons.set(name, reason);
      }
    }
    const { sections, symbols, relocations } = data.runtime;
    this.runtime = {
      text: decodeBase64(sections.text),
      rodata: decodeBase64(sections.rodata),
      data: decodeBase64(sections.data),
      bss: sections.bss,
      symbols,
      relocations,
    };
  }

  /** @returns null if the application can use it, or why not */
  problem(name) {
    if (this.known.has(name)) return null;
    return this.reasons.get(name) ?? "a function this firmware does not have";
  }
}

// Converting

/** Collects the words that the loader adjusts, for the sections of the new file */
class Relocations {
  constructor() {
    this.targets = new Map(); // "section" or "import name": offsets
  }

  add(target, offset) {
    if (!this.targets.has(target)) this.targets.set(target, []);
    this.targets.get(target).push(offset);
  }

  /** In the format of scripts/fastfap.py */
  serialize(sectionIndex) {
    const result = new Buffer();
    result.append([FAST_REL_VERSION]);
    result.words([this.targets.size], 1);
    for (const [target, offsets] of this.targets) {
      if (target.startsWith("import ")) {
        result.append([R_XTENSA_32]);
        result.words([symbolHash(target.slice(7))], 1);
      } else {
        result.append([0x80 | R_XTENSA_32]);
        result.words([sectionIndex.get(target), 0], 1);
      }
      result.words([offsets.length], 1);
      const packed = new Uint8Array(offsets.length * 3);
      offsets.forEach((offset, i) => {
        if (offset >= 1 << 24) throw new ConversionError("The application is too large.");
        packed.set([offset & 255, (offset >> 8) & 255, offset >> 16], i * 3);
      });
      result.append(packed);
    }
    return result.bytes();
  }
}

function branchOffset(high, low) {
  const s = (high >> 10) & 1;
  const i1 = ((low >> 13) & 1) === s ? 1 : 0;
  const i2 = ((low >> 11) & 1) === s ? 1 : 0;
  const offset = (s << 24) | (i1 << 23) | (i2 << 22) | ((high & 0x3ff) << 12) | ((low & 0x7ff) << 1);
  return (offset << 7) >> 7;
}

function encodeBranch(high, low, offset) {
  const s = offset < 0 ? 1 : 0;
  const j1 = ((offset >> 23) & 1) === s ? 1 : 0;
  const j2 = ((offset >> 22) & 1) === s ? 1 : 0;
  return [
    (high & 0xf800) | (s << 10) | ((offset >> 12) & 0x3ff),
    (low & 0xd000) | (j1 << 13) | (j2 << 11) | ((offset >> 1) & 0x7ff),
  ];
}

/** entry a1, 64; movi a8, low; addmi a8, a8, high; j common, see runtime/entry.S */
function encodeStub(index, offset, common) {
  const jump = common - (offset + 9) - 4;
  if (jump < -0x20000 || jump >= 0x20000 || index >= 0x8000) {
    throw new ConversionError("The application has too many functions.");
  }
  const j = (((jump & 0x3ffff) << 6) | 6) >>> 0;
  return [
    ...[0x36, 0x81, 0x00],
    ...[0x82, 0xa0, index & 255],
    ...[0x82, 0xd8, index >> 8],
    ...[j & 255, (j >> 8) & 255, (j >> 16) & 255],
  ];
}

class Conversion {
  constructor(elf, firmware, options) {
    this.elf = elf;
    this.firmware = firmware;
    this.options = options;
    this.symbols = parseSymbols(elf);
    this.manifest = parseManifest(elf);
    this.isPlugin = this.manifest.stackSize === 0;
    this.problems = new Map(); // reason: names
    this.warnings = [];
    this.functions = new Map(); // offset in the image: index
    this.imports = new Set();
    this.pins = [];
    this.pinsOffset = align(firmware.runtime.rodata.length, 4);
    this.veneers = new Map();
    this.relocations = { text: new Relocations(), rodata: new Relocations(), data: new Relocations() };
    this.arrays = { init: new Relocations(), fini: new Relocations() };
    this.layOut();
  }

  /** Decides where the sections of the application go, code first */
  layOut() {
    const { runtime } = this.firmware;
    this.data = new Buffer(runtime.data);
    this.bssSize = align(runtime.bss, 16);
    const used = this.elf.sections.filter(
      (section) =>
        section.flags & SHF.ALLOC && section.size && !/^\.ARM\.(exidx|extab)/.test(section.name),
    );
    const isArray = (section) => section.type === SHT.INIT_ARRAY || section.type === SHT.FINI_ARRAY;
    this.places = new Map(); // index of a section: { target, offset }
    const place = (section) => {
      const offset = this.data.append(section.data, Math.max(4, section.alignment));
      this.places.set(section.index, { target: "data", offset });
    };

    this.image = align(this.data.length, 16);
    this.data.append([], 16);
    const code = used.filter((section) => section.flags & SHF.EXEC);
    if (!code.length) throw new ConversionError("The file contains no code.");
    code.forEach(place);
    // Room for calls to the firmware that are direct branches, filled in when they turn up
    const direct = new Set();
    for (const section of this.elf.sections) {
      if (section.type !== SHT.REL || !this.places.has(section.info)) continue;
      for (const { type, symbol } of this.entries(section)) {
        if ((type === ARM.THM_CALL || type === ARM.THM_JUMP24) && symbol.section === 0) {
          direct.add(symbol.name);
        }
      }
    }
    for (const name of direct) {
      // ldr.w pc, [pc, #0]; .word function
      const offset = this.data.append([0xdf, 0xf8, 0x00, 0xf0, 0, 0, 0, 0], 4);
      this.veneers.set(name, offset);
    }
    this.codeEnd = align(this.data.length, 4);
    this.data.append([], 4);

    used
      .filter((section) => !(section.flags & SHF.EXEC) && section.type !== SHT.NOBITS && !isArray(section))
      .forEach(place);
    for (const section of used.filter((section) => section.type === SHT.NOBITS)) {
      const offset = align(this.bssSize, Math.max(4, section.alignment));
      this.places.set(section.index, { target: "bss", offset });
      this.bssSize = offset + section.size;
    }
    // Usually one each, but a linker may leave those with a priority separate, like .init_array.00150
    const priority = ({ name }) => parseInt(name.split(".")[2] ?? "65536", 10);
    const arrays = (type) =>
      used.filter((section) => section.type === type).sort((a, b) => priority(a) - priority(b));
    this.initArrays = arrays(SHT.INIT_ARRAY);
    this.finiArrays = arrays(SHT.FINI_ARRAY);
  }

  *entries(section) {
    const view = viewOf(section.data);
    for (let offset = 0; offset + 8 <= section.size; offset += 8) {
      const info = view.getUint32(offset + 4, true);
      const symbol = this.symbols[info >>> 8];
      if (!symbol) throw new ConversionError("The file is damaged.");
      yield { offset: view.getUint32(offset, true), type: info & 255, symbol };
    }
  }

  addFunction(offset) {
    if (!this.functions.has(offset)) this.functions.set(offset, this.functions.size);
    return this.functions.get(offset);
  }

  /** Registers the use of something in the firmware
   * @returns {string|null} target for a relocation, null for a weak symbol that nobody defines */
  useImport(symbol) {
    const { data } = this.firmware;
    const { name } = symbol;
    if (data.replacements[name]) return `runtime ${data.replacements[name]}`;
    if (data.pins.includes(name)) {
      if (!this.pins.includes(name)) this.pins.push(name);
      return `pin ${name}`;
    }
    const actual = data.aliases[name] ?? name;
    const problem = this.firmware.problem(name);
    if (problem) {
      if (symbol.weak) return null;
      if (!this.problems.has(problem)) this.problems.set(problem, new Set());
      this.problems.get(problem).add(name);
      return null;
    }
    this.imports.add(name);
    return `import ${actual}`;
  }

  /** Adds the address of a symbol to a word */
  relocateWord(relocations, buffer, offset, symbol) {
    if (symbol.section === 0) {
      const target = this.useImport(symbol);
      if (target?.startsWith("runtime ")) {
        const [section, value] = this.firmware.runtime.symbols[target.slice(8)];
        buffer.set32(offset, buffer.get32(offset) + value);
        relocations.add(section, offset);
      } else if (target?.startsWith("pin ")) {
        const place = this.pinsOffset + this.pins.indexOf(target.slice(4)) * PIN_SIZE;
        buffer.set32(offset, buffer.get32(offset) + place);
        relocations.add("rodata", offset);
      } else if (target) {
        relocations.add(target, offset);
      }
      return;
    }
    if (symbol.section >= 0xff00) {
      if (symbol.section !== 0xfff1) throw new ConversionError(`Unexpected symbol ${symbol.name}.`);
      buffer.set32(offset, buffer.get32(offset) + symbol.value);
      return;
    }
    const place = this.places.get(symbol.section);
    if (!place) throw new ConversionError(`${symbol.name || "A pointer"} leads to a part that is not loaded.`);
    const value = (buffer.get32(offset) + symbol.value) >>> 0;
    const target = place.offset + (value | 0);
    // Odd addresses in the code are those of functions. The firmware gets to see them, so it has to be
    // possible to call them: use the stub.
    if (value & 1 && this.elf.sections[symbol.section].flags & SHF.EXEC) {
      const index = this.addFunction(target);
      buffer.set32(offset, this.stubsOffset + index * this.firmware.data.stubSize);
      relocations.add("text", offset);
    } else {
      buffer.set32(offset, target);
      relocations.add(place.target, offset);
    }
  }

  /** Links the sections of the application */
  link() {
    this.stubsOffset = align(this.firmware.runtime.text.length, 4);
    const { data } = this;
    for (const section of this.elf.sections) {
      if (section.type !== SHT.REL) continue;
      const place = this.places.get(section.info);
      if (!place || place.target !== "data") continue;
      const limit = this.elf.sections[section.info].size;
      for (const { offset, type, symbol } of this.entries(section)) {
        if (offset + 4 > limit) throw new ConversionError("The file is damaged.");
        const at = place.offset + offset;
        switch (type) {
          case 0:
          case ARM.V4BX:
            break;
          case ARM.ABS32:
          case ARM.TARGET1:
            this.relocateWord(this.relocations.data, data, at, symbol);
            break;
          case ARM.REL32: {
            const to = this.places.get(symbol.section);
            if (to?.target !== "data") throw new ConversionError("Unexpected relative pointer.");
            data.set32(at, data.get32(at) + to.offset + symbol.value - at);
            break;
          }
          case ARM.THM_CALL:
          case ARM.THM_JUMP24:
            this.relocateBranch(at, symbol);
            break;
          default:
            throw new ConversionError(`The file has relocations of an unknown type (${type}).`);
        }
      }
    }
    for (const [name, offset] of this.veneers) {
      this.relocateWord(this.relocations.data, data, offset + 4, { name, section: 0, value: 0 });
    }

    const entry = this.elf.sections.find((section) => section.name === ".text");
    if (!entry) throw new ConversionError("The file contains no code.");
    // On the Flipper the entry point is relative to .text
    this.entry = this.addFunction(this.places.get(entry.index).offset + (this.elf.entry | 1));
  }

  relocateBranch(at, symbol) {
    const view = viewOf(this.data.storage);
    const high = view.getUint16(at, true);
    const low = view.getUint16(at + 2, true);
    let target;
    if (symbol.section === 0) {
      target = this.veneers.get(symbol.name) + 4; // the addend is -4
    } else {
      const place = this.places.get(symbol.section);
      if (place?.target !== "data") throw new ConversionError("Unexpected branch.");
      target = place.offset + (symbol.value & ~1);
    }
    const offset = symbol.section === 0 ? target - 4 - at + branchOffset(high, low) : target - at + branchOffset(high, low);
    const [newHigh, newLow] = encodeBranch(high, low, offset);
    view.setUint16(at, newHigh, true);
    view.setUint16(at + 2, newLow, true);
  }

  /** @returns the words of .init_array or .fini_array, with the function of the runtime first */
  linkArray(sections, relocations, runtimeFunction) {
    const buffer = new Buffer();
    buffer.words([this.firmware.runtime.symbols[runtimeFunction][1]]);
    relocations.add("text", 0);
    for (const section of sections) {
      const base = buffer.append(section.data, 4);
      const table = this.elf.sections.find((s) => s.type === SHT.REL && s.info === section.index);
      for (const { offset, type, symbol } of table ? this.entries(table) : []) {
        if (type !== ARM.ABS32 && type !== ARM.TARGET1) {
          throw new ConversionError("Unexpected list of constructors.");
        }
        this.relocateWord(relocations, buffer, base + offset, symbol);
      }
    }
    return buffer;
  }

  /** Tables of runtime/bridge.h */
  buildRuntime() {
    const { runtime, data: info } = this.firmware;
    for (const { section, target, name, offsets } of runtime.relocations) {
      for (const offset of offsets) this.relocations[section].add(target ?? `import ${name}`, offset);
    }

    const text = new Buffer(runtime.text);
    text.append([], 4);
    const [, common] = runtime.symbols.stub_common;
    for (const index of this.functions.values()) {
      text.append(encodeStub(index, text.length, common));
    }

    const rodata = new Buffer(runtime.rodata);
    rodata.append([], 4);
    this.pins.forEach((name, i) => {
      const entry = rodata.words([GPIO_PORT + (i >> 4) * 0x400, 1 << (i & 15), 0]);
      this.relocations.rodata.add(`import ${name}`, entry + 8);
    });
    const functions = rodata.words([...this.functions.keys()]);
    for (let i = 0; i < this.functions.size; i++) this.relocations.rodata.add("data", functions + i * 4);

    const imports = [];
    for (const name of this.imports) {
      const description = info.described[name];
      if (description) imports.push([name, rodata.append(decodeHex(description))]);
    }
    const importTable = rodata.append([], 4);
    for (const [name, description] of imports) {
      const offset = rodata.words([0, description]);
      this.relocations.rodata.add(`import ${info.aliases[name] ?? name}`, offset);
      this.relocations.rodata.add("rodata", offset + 4);
    }

    // Lists of offsets, followed by what they point to
    const list = (items, alignment) => {
      const content = new Buffer();
      const offsets = items.map((item) => align(items.length * 2, 4) + content.append(item, alignment));
      const start = rodata.halves(offsets);
      rodata.append([], 4);
      rodata.append(content.bytes());
      return start;
    };
    const layouts = list(info.layouts.map((words) => new Uint8Array(Uint16Array.from(words).buffer)), 4);
    const callbacks = list(info.callbacks.map(decodeHex), 1);

    const kinds = this.bssSize;
    this.bssSize += this.functions.size;

    const [, config] = runtime.symbols.bridge_config;
    const fields = [
      ["data", this.image],
      [null, this.codeEnd - this.image],
      ["text", this.stubsOffset],
      [null, this.functions.size],
      ["rodata", functions],
      ["bss", kinds],
      ["rodata", importTable],
      [null, imports.length],
      ["rodata", layouts],
      ["rodata", callbacks],
      [null, align(Math.max(this.manifest.stackSize, 3072) + 1024, 8)],
      [null, info.inputCallback],
      [null, info.inputLayout],
      ["rodata", this.pinsOffset],
      [null, this.pins.length],
    ];
    fields.forEach(([target, value], i) => {
      this.data.set32(config + i * 4, value);
      if (target) this.relocations.data.add(target, config + i * 4);
    });
    return { text, rodata };
  }

  buildManifest() {
    const data = this.manifest.data.slice();
    const view = viewOf(data);
    const [major, minor] = this.firmware.data.api;
    view.setUint16(8, minor, true);
    view.setUint16(10, major, true);
    view.setUint16(12, this.firmware.data.target, true);
    if (!this.isPlugin) {
      const stack = Math.min(NATIVE_STACK_MAX, Math.max(NATIVE_STACK_MIN, this.manifest.stackSize));
      view.setUint16(14, stack, true);
    }
    return data;
  }

  run() {
    this.link();
    const { imports, problems } = this;
    if (imports.has("subghz_environment_set_protocol_registry") && !imports.has("subghz_protocol_registry")) {
      // Structures of functions that the radio code calls for each pulse, in an interrupt
      problems.set("Sub-GHz protocols of its own", new Set(["subghz_environment_set_protocol_registry"]));
    }
    const init = this.linkArray(this.initArrays, this.arrays.init, "bridge_init");
    const fini = this.linkArray(this.finiArrays, this.arrays.fini, "bridge_fini");
    const { text, rodata } = this.buildRuntime();
    this.checkProblems();

    const assets = this.elf.find(".fapassets");
    const loaded = [
      [".text", SHT.PROGBITS, SHF.ALLOC | SHF.EXEC, 16, text.bytes(), this.relocations.text],
      [".rodata", SHT.PROGBITS, SHF.ALLOC, 16, rodata.bytes(), this.relocations.rodata],
      [".data", SHT.PROGBITS, SHF.ALLOC | SHF.WRITE, 16, this.data.bytes(), this.relocations.data],
      [".bss", SHT.NOBITS, SHF.ALLOC | SHF.WRITE, 16, this.bssSize, null],
      [".init_array", SHT.INIT_ARRAY, SHF.ALLOC | SHF.WRITE, 4, init.bytes(), this.arrays.init],
      [".fini_array", SHT.FINI_ARRAY, SHF.ALLOC | SHF.WRITE, 4, fini.bytes(), this.arrays.fini],
    ];
    const sectionIndex = new Map(loaded.map(([name], i) => [name.slice(1), i + 1]));
    const other = loaded
      .filter(([, , , , , relocations]) => relocations)
      .map(([name, , , , , relocations]) => [
        `.fast.rel${name}`,
        SHT.PROGBITS,
        0,
        1,
        relocations.serialize(sectionIndex),
      ]);
    other.push([".fapmeta", SHT.PROGBITS, 0, 1, this.buildManifest()]);
    if (assets) {
      const { bytes, plugins } = convertAssets(assets.data, this.firmware, this.options);
      other.push([".fapassets", SHT.PROGBITS, 0, 1, bytes]);
      this.plugins = plugins;
    }
    return writeElf([...loaded, ...other], this.stubsOffset + this.entry * this.firmware.data.stubSize);
  }

  checkProblems() {
    // A plugin may use functions of its application, which only that one knows
    if (this.isPlugin) {
      const unknown = [...this.problems.values()].flatMap((names) => [...names]);
      this.pluginImports = unknown;
      const real = [...this.problems].filter(([reason]) => this.firmware.reasons.size && reason !== UNKNOWN);
      this.problems = new Map(real);
    }
    if (this.problems.size) {
      const error = new ConversionError("The application needs something this board or firmware does not have.");
      error.problems = [...this.problems].map(([reason, names]) => ({ reason, names: [...names].sort() }));
      throw error;
    }
  }
}

const UNKNOWN = "a function this firmware does not have";

function writeElf(sections, entry) {
  const all = [...sections, [".shstrtab", 3, 0, 1, null]];
  const names = new Buffer(new Uint8Array(1));
  const nameOffsets = all.map(([name]) => names.append(textEncoder.encode(`${name}\0`)));
  all.at(-1)[4] = names.bytes();

  const file = new Buffer(new Uint8Array(52));
  const headers = [new Uint32Array(10)];
  all.forEach(([, type, flags, alignment, content], i) => {
    const isEmpty = typeof content === "number";
    const offset = file.append(isEmpty ? [] : content, Math.max(4, alignment));
    const size = isEmpty ? content : content.length;
    headers.push(Uint32Array.of(nameOffsets[i], type, flags, 0, offset, size, 0, 0, alignment, 0));
  });
  const table = file.append([], 4);
  for (const header of headers) file.words(header);

  file.storage.set([0x7f, 0x45, 0x4c, 0x46, 1, 1, 1]);
  const view = viewOf(file.storage);
  const halves = [[16, 1], [18, EM_XTENSA], [40, 52], [46, 40], [48, headers.length], [50, headers.length - 1]];
  for (const [offset, value] of halves) view.setUint16(offset, value, true);
  for (const [offset, value] of [[20, 1], [24, entry], [32, table]]) view.setUint32(offset, value, true);
  return file.bytes();
}

/** The files that an application brings along, see scripts/fbt/fapassets.py. Plugins among them are ARM
 * code as well. */
function convertAssets(data, firmware, options) {
  const plugins = [];
  const view = viewOf(data);
  if (data.length < 20 || view.getUint32(0, true) !== ASSETS_MAGIC || view.getUint32(4, true) !== 1) {
    return { bytes: data, plugins };
  }
  const directories = view.getUint32(8, true);
  const files = view.getUint32(12, true);
  let position = 20 + view.getUint32(16, true);
  const take = () => {
    const size = view.getUint32(position, true);
    const start = position + 4;
    position = start + size;
    if (position > data.length) throw new ConversionError("The files in the application are damaged.");
    return data.subarray(start, position);
  };
  for (let i = 0; i < directories; i++) take();
  const result = new Buffer(data.subarray(0, position));
  for (let i = 0; i < files; i++) {
    const name = take();
    let content = take();
    const path = readString(name, 0);
    if (path.endsWith(".fal")) {
      try {
        const plugin = convertApplication(content, firmware, options);
        plugins.push({ path, problems: [] });
        content = plugin.bytes;
      } catch (error) {
        if (!(error instanceof ConversionError)) throw error;
        plugins.push({ path, error: error.message, problems: error.problems ?? [] });
      }
    }
    result.words([name.length], 1);
    result.append(name);
    result.words([content.length], 1);
    result.append(content);
  }
  // The signature decides whether the files get unpacked again. It may be anything that differs from the
  // one of the original.
  const signature = data.slice(20, 20 + view.getUint32(16, true));
  if (plugins.length) {
    let hash = 0x811c9dc5;
    for (const byte of result.bytes()) hash = Math.imul(hash ^ byte, 0x01000193);
    for (let i = 0; i < Math.min(4, signature.length); i++) signature[i] ^= hash >>> (i * 8);
    result.storage.set(signature, 20);
  }
  return { bytes: result.bytes(), plugins };
}

/**
 * Converts an application or a plugin
 *
 * @param {Uint8Array} bytes the file for the Flipper Zero
 * @param {Firmware} firmware
 * @returns {{bytes: Uint8Array, application: object, plugins: object[], warnings: string[]}}
 * @throws {ConversionError} with a list of `problems` if the application needs what is not there
 */
export function convertApplication(bytes, firmware, options = {}) {
  const elf = parseElf(bytes);
  const manifest = parseManifest(elf);
  if (elf.machine === EM_XTENSA) {
    throw new ConversionError(
      manifest.target === firmware.data.target
        ? "This file is already one for the T-Embed."
        : "This file is for another firmware with an ESP32, only those for the Flipper Zero can be converted.",
    );
  }
  if (elf.machine !== EM_ARM) throw new ConversionError("This is not an application for the Flipper Zero.");
  const conversion = new Conversion(elf, firmware, options);
  const result = conversion.run();
  const { warnings, plugins = [], isPlugin, functions, imports } = conversion;

  if (manifest.api[0] !== firmware.data.api[0]) {
    warnings.push(
      `Built for API ${manifest.api.join(".")}, the firmware has ${firmware.data.api.join(".")}. ` +
        "Functions may have changed in between, look for a version of the application that fits.",
    );
  }
  if (conversion.pins.includes("gpio_infrared_tx")) {
    warnings.push("Switches the infrared LED by itself. Converted code is probably too slow for the right signal.");
  }
  for (const plugin of plugins.filter((plugin) => plugin.error)) {
    warnings.push(`The plugin ${plugin.path} could not be converted, parts of the application will not work.`);
  }
  const { data, ...application } = manifest;
  return {
    bytes: result,
    application: { ...application, isPlugin },
    functions: functions.size,
    imports: [...imports].sort(),
    plugins,
    warnings,
  };
}
