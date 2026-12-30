// Tests of the converter without a board: node --test test/
//
// Whether converted applications work shows test/app/test_app.fap on the board.
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { existsSync, readFileSync, readdirSync } from "node:fs";
import { test } from "node:test";
import { fileURLToPath } from "node:url";
import { ConversionError, Firmware, convertApplication, readApplication, symbolHash } from "../web/converter.js";
import data from "../web/data.js";
import { decodeIcon } from "../../web_flasher/web/shared/screen.js";
import { createZip } from "../web/zip.js";

const path = (name) => fileURLToPath(new URL(name, import.meta.url));
const firmware = new Firmware(data);
const original = new Uint8Array(readFileSync(path("app/test_app.fap")));
const viewOf = (bytes) => new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);

/** The names of the interface of the firmware, and its version */
function readApi() {
  const rows = readFileSync(path("../../../../targets/f7/api_symbols.csv"), "utf8").split("\n");
  const fields = rows.map((row) => row.split(","));
  return {
    version: fields.find(([entry]) => entry === "Version")[2].split(".").map(Number),
    names: fields.filter(([entry, status]) => /^(Function|Variable)$/.test(entry) && status === "+").map((row) => row[2]),
  };
}

function sectionsOf(bytes) {
  const view = viewOf(bytes);
  const table = view.getUint32(32, true);
  const sections = [];
  for (let i = 0; i < view.getUint16(48, true); i++) {
    const field = (n) => view.getUint32(table + i * 40 + n * 4, true);
    sections.push({ nameOffset: field(0), type: field(1), offset: field(4), size: field(5) });
  }
  const names = sections[view.getUint16(50, true)];
  for (const section of sections) {
    const start = names.offset + section.nameOffset;
    section.name = Buffer.from(bytes.subarray(start, bytes.indexOf(0, start))).toString();
    section.data = section.type === 8 ? null : bytes.subarray(section.offset, section.offset + section.size);
  }
  return sections;
}

test("data.js fits the runtime and the interface of the firmware, else run tools/build_data.py", () => {
  const files = readdirSync(path("../runtime")).sort();
  const content = Buffer.concat(files.map((name) => readFileSync(path(`../runtime/${name}`))));
  assert.equal(data.sources, createHash("sha256").update(content).digest("hex"));

  const api = readApi();
  assert.deepEqual(data.api, api.version);
  const lists = [data.missing, data.unsupported].flatMap((list) => Object.values(list).flat());
  const known = [...data.plain, ...Object.keys(data.described), ...lists];
  assert.deepEqual(known.sort(), [...api.names].sort());
});

test("a converted application is one the firmware can load", () => {
  const { bytes, application, warnings } = convertApplication(original, firmware);
  assert.equal(application.name, "Converter test");
  assert.equal(warnings.length, 1);
  assert.match(warnings[0], /infrared LED/);
  const converted = readApplication(bytes);
  assert.equal(converted.machine, 94);
  assert.equal(converted.target, data.target);
  assert.deepEqual(converted.api, data.api);

  const sections = sectionsOf(bytes);
  const hashes = new Set([...data.plain, ...Object.keys(data.described), ...data.runtime.relocations.map((r) => r.name ?? "")].map(symbolHash));
  let imports = 0;
  let inside = 0;
  for (const { name, data: table } of sections.filter(({ name }) => name.startsWith(".fast.rel"))) {
    const target = sections.find((section) => section.name === name.slice(9));
    const view = viewOf(table);
    assert.equal(table[0], 1);
    let position = 5;
    for (let i = view.getUint32(1, true); i; i--) {
      const isSection = table[position] & 0x80;
      assert.equal(table[position++] & 0x7f, 1);
      const value = view.getUint32(position, true);
      position += isSection ? 8 : 4;
      if (isSection) {
        inside++;
        assert.ok(value > 0 && value < sections.length);
      } else {
        imports++;
        assert.ok(hashes.has(value), "a function the firmware does not have");
      }
      const count = view.getUint32(position, true);
      position += 4;
      for (let j = 0; j < count; j++, position += 3) {
        const offset = table[position] | (table[position + 1] << 8) | (table[position + 2] << 16);
        assert.ok(offset + 4 <= target.size && offset % 4 === 0, `${name}: offset ${offset}`);
      }
    }
    assert.equal(position, table.length);
  }
  assert.ok(imports > 50 && inside > 5);
});

test("the same file gives the same result", () => {
  assert.deepEqual(convertApplication(original, firmware).bytes, convertApplication(original, firmware).bytes);
});

test("refused files", () => {
  const convert = (bytes) => () => convertApplication(bytes, firmware);
  const refused = (message) => (error) => error instanceof ConversionError && message.test(error.message);
  assert.throws(convert(new Uint8Array()), refused(/not an application/));
  assert.throws(convert(new TextEncoder().encode("hello, this is not a program ".repeat(9))), refused(/not an application/));
  assert.throws(convert(original.slice(0, 5000)), refused(/incomplete/));
  assert.throws(convert(convertApplication(original, firmware).bytes), refused(/already/));
});

test("tells what an application needs", () => {
  const changed = { ...data, plain: data.plain.filter((name) => name !== "furi_delay_ms"), missing: { "a test": ["furi_delay_ms"] } };
  assert.throws(
    () => convertApplication(original, new Firmware(changed)),
    (error) => {
      assert.deepEqual(error.problems, [{ reason: "a test", names: ["furi_delay_ms"] }]);
      return true;
    },
  );
});

test("warns about another version of the interface", () => {
  const { warnings } = convertApplication(original, new Firmware({ ...data, api: [data.api[0] + 1, 0] }));
  assert.match(warnings.join(), /Built for API/);
});

test("icons", () => {
  assert.deepEqual([...decodeIcon(Uint8Array.of(0, 1, 2, 3))], [1, 2, 3]);
  // heatshrink: the byte 0xff, then 19 bytes from one byte before
  // 1 11111111  0 00000000 1111  0 00000000 0010
  const text = ["1", "11111111", "0", "00000000", "1111", "0", "00000000", "0010"].join("");
  const bits = text.padEnd(40, "0").match(/.{8}/g).map((byte) => parseInt(byte, 2));
  const icon = decodeIcon(Uint8Array.of(1, 0, bits.length, 0, ...bits));
  assert.deepEqual(icon, Array(20).fill(255));
});

test("zip archive", async () => {
  const zip = createZip([
    { name: "apps/a.fap", bytes: new TextEncoder().encode("123456789") },
    { name: "apps/A.fap", bytes: new Uint8Array() },
  ]);
  const bytes = new Uint8Array(await zip.arrayBuffer());
  const view = viewOf(bytes);
  assert.equal(view.getUint32(0, true), 0x04034b50);
  assert.equal(view.getUint32(14, true), 0xcbf43926); // checksum of "123456789"
  const end = bytes.length - 22;
  assert.equal(view.getUint32(end, true), 0x06054b50);
  assert.equal(view.getUint16(end + 10, true), 2);
  assert.equal(view.getUint32(view.getUint32(end + 16, true), true), 0x02014b50);
  assert.match(new TextDecoder().decode(bytes), /apps\/A \(2\)\.fap/);
});

test("the page only uses its own files", () => {
  const page = readFileSync(path("../web/index.html"), "utf8");
  const files = [...page.matchAll(/(?:src|href)="([^"]*)"/g)].map((match) => match[1]);
  for (const file of files.filter((file) => !/^(https:|data:)/.test(file))) {
    // On the site the page is in a folder of the web flasher, see build.py there
    const local = file.startsWith("../") ? `../../web_flasher/web/${file.slice(3)}` : `../web/${file}`;
    assert.ok(existsSync(path(local)), file);
  }
  assert.doesNotMatch(page, /<(script|link|img)[^>]*https?:/);
});
