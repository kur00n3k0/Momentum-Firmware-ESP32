import { drawLines, Scene } from "./shared/scene.js";

const REPOSITORY = "https://github.com/kur00n3k0/Momentum-Firmware-ESP32";

// Color of the light and text of the sign for each state
const STATES = {
  idle: ["cyan", "待機"],
  connected: ["yellow", "接続"],
  erasing: ["orange", "消去"],
  writing: ["pink", "書込"],
  done: ["green", "完了"],
  failed: ["red", "失敗"],
};

const $ = (id) => document.getElementById(id);
const scene = new Scene();
let shown = "";

/**
 * @param {string} state a key of STATES
 * @param {string[]} lines for the display
 * @param {{progress?: number, busy?: boolean, spoken?: string}} [options]
 */
function show(state, lines, { progress, busy, spoken = lines.join(" ") } = {}) {
  const [light, sign] = STATES[state];
  shown = state;
  scene.show({ light, sign, progress, busy, spoken, draw: (screen) => drawLines(screen, lines, progress) });
}

const showIdle = () => show("idle", ["Momentum", "Connect me by USB"], { spoken: "" });

// The dialog of ESP Web Tools. It has no events for what happens in it, so this reads its state each time it
// draws itself. The version is pinned in package.json: check this function after an update.

function follow(dialog) {
  const { _state: page, _installState: install, _error: error } = dialog;
  if (page === "ERROR" || error) return show("failed", ["No connection", "See the message"]);
  if (page === "LOGS") return show("connected", ["Console open"]);
  if (page !== "INSTALL" || !install) return show("connected", ["Connected"]);
  switch (install.state) {
    case "erasing":
      return show("erasing", ["Erasing", "Do not unplug"], { busy: true });
    case "writing": {
      const progress = install.details.percentage / 100;
      const lines = [`Writing ${install.details.percentage}%`, "Do not unplug"];
      return show("writing", lines, { progress, spoken: "Writing. Do not unplug." });
    }
    case "finished":
      return show("done", ["Installed", "Have fun"]);
    case "error":
      return show("failed", ["Not installed", "See the message"]);
    default:
      return show("connected", ["Preparing", "Do not unplug"], { busy: true });
  }
}

// On the left, so that the board stays in view. The console needs all the room it can get.
const dialogPlace = new CSSStyleSheet();
dialogPlace.replaceSync(`
  :host(:not([state="LOGS"])) ew-dialog {
    margin: var(--dialog-top) auto auto clamp(1.25rem, 5vw, 5rem);
    width: min(30rem, calc(100% - 2.5rem));
    max-height: 58svh;
  }
  @media (max-width: 40rem) {
    :host(:not([state="LOGS"])) ew-dialog { margin-inline: auto; }
  }
`);

// Its symbols are black, which can not be seen on a dark dialog where they are no color emoji
const messageColor = new CSSStyleSheet();
messageColor.replaceSync(".icon { color: var(--light); }");

function colorMessage(dialog) {
  const root = dialog.renderRoot.querySelector("ewt-page-message")?.renderRoot;
  if (root && !root.adoptedStyleSheets.includes(messageColor)) root.adoptedStyleSheets.push(messageColor);
}

function adopt(dialog) {
  scrollTo({ top: 0 });
  const { top } = document.querySelector(".words").getBoundingClientRect();
  dialog.style.setProperty("--dialog-top", `${top}px`);
  document.body.classList.add("installing");
  dialog.renderRoot.adoptedStyleSheets.push(dialogPlace);
  dialog.addController({
    hostUpdated() {
      follow(dialog);
      colorMessage(dialog);
    },
  });
  dialog.addEventListener("closed", () => {
    document.body.classList.remove("installing");
    if (shown !== "done") showIdle();
  });
}

new MutationObserver((records) => {
  for (const { addedNodes } of records) {
    for (const node of addedNodes) {
      if (node.localName !== "ewt-install-dialog") continue;
      // Its code may still be loading when a port was chosen quickly
      customElements.whenDefined(node.localName).then(() => node.updateComplete).then(() => adopt(node));
    }
  }
}).observe(document.body, { childList: true });

// What gets installed

const megabytes = (bytes) => `${(bytes / 1e6).toFixed(1)} MB`;

async function describeFirmware() {
  const response = await fetch("firmware/info.json");
  if (!response.ok) throw new Error(`firmware/info.json: ${response.status}`);
  const { version, built, commit, size, sdCard, sdCardSize } = await response.json();
  const date = new Date(`${built}T00:00`).toLocaleDateString("en", { dateStyle: "long" });
  $("version").textContent = `Version ${version}, built on ${date}, ${megabytes(size)}`;
  if (commit) $("source").href = `${REPOSITORY}/tree/${commit}`;
  $("sd-card").href = `firmware/${sdCard}`;
  $("sd-card").textContent = `Download the card files (${megabytes(sdCardSize)})`;
}

describeFirmware().catch((error) => {
  console.error(error);
  $("version").textContent = "The firmware could not be loaded. Reload the page to try again.";
});

showIdle();
