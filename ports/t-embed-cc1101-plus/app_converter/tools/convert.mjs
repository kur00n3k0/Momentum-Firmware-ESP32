#!/usr/bin/env node
// The converter of web/ for the command line
//
//   tools/convert.mjs input.fap output.fap
//   tools/convert.mjs folder output_folder     all .fap and .fal files, keeps the subfolders
import { mkdirSync, readFileSync, readdirSync, statSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { ConversionError, Firmware, convertApplication } from "../web/converter.js";
import data from "../web/data.js";

const [input, output] = process.argv.slice(2);
if (!input || !output) {
  console.error("usage: convert.mjs input.fap output.fap, or two folders");
  process.exit(2);
}
const firmware = new Firmware(data);
const isFolder = statSync(input).isDirectory();
const files = isFolder
  ? readdirSync(input, { recursive: true }).filter((name) => /\.fa[pl]$/.test(name)).sort()
  : [""];

let failed = 0;
for (const name of files) {
  try {
    const result = convertApplication(new Uint8Array(readFileSync(join(input, name))), firmware);
    const target = isFolder ? join(output, name) : output;
    mkdirSync(dirname(target), { recursive: true });
    writeFileSync(target, result.bytes);
    console.log(`${name || input}: ok, ${result.bytes.length} bytes`);
    for (const warning of result.warnings) console.log(`  note: ${warning}`);
  } catch (error) {
    if (!(error instanceof ConversionError)) throw error;
    failed++;
    console.log(`${name || input}: ${error.message}`);
    for (const { reason, names } of error.problems ?? []) console.log(`  ${reason}: ${names.join(" ")}`);
  }
}
if (isFolder) console.log(`${files.length - failed} of ${files.length} converted`);
process.exit(failed && !isFolder ? 1 : 0);
