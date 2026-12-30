import { ConversionError, Firmware, convertApplication, readApplication } from "./converter.js";
import data from "./data.js";
import { Screen } from "./screen.js";
import { createZip } from "./zip.js";

const LIGHTS = 8;
const DOWNLOAD_NAME = "t-embed-apps.zip";

const $ = (id) => document.getElementById(id);
const firmware = new Firmware(data);
const board = $("board");
const screen = new Screen($("display"));

/** @type {{path: string, bytes: Uint8Array}[]} */
let converted = [];
let refused = 0;
let queue = [];
let working = false;

function element(name, properties = {}, ...children) {
  const result = Object.assign(document.createElement(name), properties);
  result.append(...children);
  return result;
}

const count = (number, one, many) => `${number} ${number === 1 ? one : many}`;

function sizeText(bytes) {
  return bytes < 1024 ? `${bytes} bytes` : `${Math.round(bytes / 1024)} KB`;
}

// The board

function light(part) {
  const lit = Math.round(part * LIGHTS);
  [...$("ring").children].forEach((circle, i) => circle.classList.toggle("on", i < lit));
}

function showIdle() {
  board.dataset.state = "idle";
  light(1);
  screen.clear();
  screen.frame(38, 6, 52, 27);
  screen.centered(16, ".fap");
  const isTouch = matchMedia("(hover: none)").matches;
  screen.centered(42, isTouch ? "Tap to choose" : "Drop files here");
  screen.centered(53, isTouch ? "files" : "or press the dial");
}

function showWorking(file, application, done, total) {
  board.dataset.state = "working";
  light(done / total);
  screen.clear();
  screen.icon(49, 4, application?.icon, 3);
  screen.centered(39, application?.name || file.name);
  screen.bar(4, 52, 120, 9, done / total);
}

function showResult() {
  board.dataset.state = !refused ? "done" : converted.length ? "mixed" : "refused";
  light(1);
  screen.clear();
  screen.centered(12, `${converted.length} converted`);
  screen.centered(28, `${refused} not possible`);
  screen.centered(50, matchMedia("(hover: none)").matches ? "Tap for more" : "Drop more files");
}

// The list

function save(blob, name) {
  const link = element("a", { href: URL.createObjectURL(blob), download: name });
  link.click();
  setTimeout(() => URL.revokeObjectURL(link.href), 60000);
}

function iconOf(application) {
  const canvas = element("canvas", { className: "app-icon", width: 10, height: 10 });
  canvas.setAttribute("aria-hidden", "true");
  new Screen(canvas).icon(0, 0, application?.icon);
  return canvas;
}

function describe(file, application) {
  const size = sizeText(file.size);
  const parts = application ? [file.path, `version ${application.version}`, size] : [file.path, size];
  return element("div", { className: "file", textContent: parts.join(", ") });
}

function details(problems) {
  const list = element("dl");
  for (const { reason, names } of problems) {
    list.append(element("dt", { textContent: reason }), element("dd", {}, element("code", { textContent: names.join(", ") })));
  }
  return element("details", {}, element("summary", { textContent: "Show the functions" }), list);
}

function addConverted(file, result) {
  const button = element("button", { type: "button", textContent: "Download" });
  const name = file.path.split("/").at(-1);
  button.setAttribute("aria-label", `Download ${name}`);
  button.addEventListener("click", () => save(new Blob([result.bytes]), name));
  const text = element("div", {}, element("div", { className: "app-name", textContent: result.application.name || name }));
  text.append(describe(file, result.application));
  for (const warning of result.warnings) text.append(element("div", { className: "warning", textContent: warning }));
  $("converted").querySelector("ul").append(element("li", {}, iconOf(result.application), text, button));
  converted.push({ path: file.path, bytes: result.bytes });
}

function addRefused(file, application, error) {
  const problems = error.problems ?? [];
  const reason = problems.length ? `Needs ${problems.map(({ reason }) => reason).join("; ")}.` : error.message;
  const text = element("div", {}, element("div", { className: "app-name", textContent: application?.name || file.name }));
  text.append(describe(file, application), element("div", { className: "reason", textContent: reason }));
  if (problems.length) text.append(details(problems));
  $("refused").querySelector("ul").append(element("li", {}, iconOf(application), text));
  refused++;
}

function updateHeadings() {
  $("results").hidden = !converted.length && !refused;
  $("converted").hidden = !converted.length;
  $("refused").hidden = !refused;
  $("converted").querySelector("h2").textContent = `${count(converted.length, "file", "files")} converted`;
  $("refused").querySelector("h2").textContent = `${count(refused, "file", "files")} can not be converted`;
  $("download-all").hidden = converted.length < 2;
}

// Conversion

function convert(file, bytes, application) {
  try {
    addConverted(file, convertApplication(bytes, firmware));
  } catch (error) {
    if (!(error instanceof ConversionError)) {
      console.error(file.path, error);
      error = new ConversionError("The file is damaged, or it contains something the converter does not know.");
    }
    addRefused(file, application, error);
  }
}

async function work() {
  if (working) return;
  working = true;
  let done = 0;
  while (queue.length) {
    const { file, path } = queue.shift();
    const entry = { name: file.name, size: file.size, path };
    try {
      const bytes = new Uint8Array(await file.arrayBuffer());
      let application;
      try {
        application = readApplication(bytes);
      } catch {
        // convert() finds out why
      }
      showWorking(entry, application, done, done + queue.length + 1);
      await new Promise((resolve) => setTimeout(resolve)); // lets the browser draw
      convert(entry, bytes, application);
    } catch (error) {
      addRefused(entry, null, new ConversionError(`The browser can not read the file: ${error.message}`));
    }
    done++;
  }
  working = false;
  updateHeadings();
  showResult();
  $("status").textContent = `${converted.length} converted, ${refused} can not be converted.`;
}

/** @param {{file: File, path: string}[]} files */
function add(files) {
  const known = files.filter(({ path }) => /\.fa[pl]$/i.test(path));
  if (!known.length) {
    const text = files.length ? "No .fap files in there" : "Nothing in there";
    screen.clear();
    screen.centered(28, text);
    board.dataset.state = "refused";
    $("status").textContent = text;
    return;
  }
  queue.push(...known.sort((a, b) => a.path.localeCompare(b.path)));
  work();
}

function addFromInput(input) {
  add([...input.files].map((file) => ({ file, path: file.webkitRelativePath || file.name })));
  input.value = ""; // choosing the same files again has to work
}

/** Files of a dropped folder, with their path */
async function readEntry(entry) {
  if (entry.isFile) {
    const file = await new Promise((resolve, reject) => entry.file(resolve, reject));
    return [{ file, path: entry.fullPath.replace(/^\//, "") }];
  }
  const reader = entry.createReader();
  const result = [];
  for (;;) {
    const entries = await new Promise((resolve, reject) => reader.readEntries(resolve, reject));
    if (!entries.length) return result;
    for (const child of entries) result.push(...(await readEntry(child)));
  }
}

async function addFromDrop(transfer) {
  const entries = [...transfer.items].map((item) => item.webkitGetAsEntry?.()).filter(Boolean);
  const files = [...transfer.files];
  if (!entries.length) return add(files.map((file) => ({ file, path: file.name })));
  try {
    add((await Promise.all(entries.map(readEntry))).flat());
  } catch (error) {
    console.error(error);
    add(files.map((file) => ({ file, path: file.name })));
  }
}

// Controls

$("choose-files").addEventListener("click", () => $("files").click());
$("choose-folder").addEventListener("click", () => $("folder").click());
board.addEventListener("click", () => $("files").click());
for (const id of ["files", "folder"]) $(id).addEventListener("change", (event) => addFromInput(event.target));

$("download-all").addEventListener("click", () => {
  save(createZip(converted.map(({ path, bytes }) => ({ name: path, bytes }))), DOWNLOAD_NAME);
});

$("clear").addEventListener("click", () => {
  if (working) return;
  converted = [];
  refused = 0;
  for (const id of ["converted", "refused"]) $(id).querySelector("ul").replaceChildren();
  updateHeadings();
  showIdle();
  $("choose-files").focus();
});

// The whole page takes files, not only the board
let depth = 0;
addEventListener("dragenter", () => board.classList.toggle("over", ++depth > 0));
addEventListener("dragleave", () => board.classList.toggle("over", --depth > 0));
addEventListener("dragover", (event) => event.preventDefault());
addEventListener("drop", (event) => {
  event.preventDefault();
  depth = 0;
  board.classList.remove("over");
  addFromDrop(event.dataTransfer);
});

for (let i = 0; i < LIGHTS; i++) {
  const circle = document.createElementNS("http://www.w3.org/2000/svg", "circle");
  const angle = ((i - 2) / LIGHTS) * 2 * Math.PI;
  circle.setAttribute("cx", (42 * Math.cos(angle)).toFixed(2));
  circle.setAttribute("cy", (42 * Math.sin(angle)).toFixed(2));
  circle.setAttribute("r", "4.5");
  $("ring").append(circle);
}
$("api").textContent = data.api.join(".");
showIdle();
