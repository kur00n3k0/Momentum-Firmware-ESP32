// The night scene at the top of each page: the board, its reflection on the wet street, the sign and the city

import { drawCity } from "./city.js";
import { Screen } from "./screen.js";

const LIGHTS = 8;

const BOARD = `
  <svg viewBox="0 0 1000 400">
    <defs>
      <linearGradient id="shell" x1="0" y1="0" x2="0" y2="1">
        <stop offset="0" stop-color="#cfc4ff" stop-opacity=".34" />
        <stop offset=".22" stop-color="#8d7ad6" stop-opacity=".13" />
        <stop offset=".8" stop-color="#4b3a8c" stop-opacity=".16" />
        <stop offset="1" stop-color="#cfc4ff" stop-opacity=".28" />
      </linearGradient>
      <radialGradient id="spill" cx="800" cy="200" r="420" gradientUnits="userSpaceOnUse">
        <stop offset="0" class="lit" stop-opacity=".62" />
        <stop offset=".45" class="lit" stop-opacity=".2" />
        <stop offset="1" class="lit" stop-opacity="0" />
      </radialGradient>
    </defs>
    <!-- Transparent case over the circuit board -->
    <rect x="4" y="4" width="992" height="392" rx="196" fill="#120722" />
    <rect x="34" y="34" width="932" height="332" rx="166" fill="#1d1238" />
    <g class="traces">
      <path d="M60 150h34l22-22v-40l24-24h120" />
      <path d="M52 176h52l24-24v-48l22-22h96" />
      <path d="M48 224h52l28 28v44l26 26h150" />
      <path d="M60 254h30l22 22v36l32 32h210" />
      <path d="M660 74h-60l-14-14H430" />
      <path d="M672 338h-70l-12 12H470" />
      <path d="M640 96h30l22-22h60" />
      <path d="M640 306h34l24 24h64" />
    </g>
    <g class="parts">
      <rect x="66" y="188" width="26" height="26" rx="2" />
      <rect x="60" y="120" width="14" height="22" rx="2" />
      <rect x="60" y="262" width="14" height="22" rx="2" />
      <rect x="640" y="118" width="16" height="26" rx="2" />
      <rect x="640" y="256" width="16" height="26" rx="2" />
      <circle cx="152" cy="60" r="8" />
      <circle cx="152" cy="340" r="8" />
      <circle cx="650" cy="52" r="8" />
      <circle cx="650" cy="348" r="8" />
    </g>
    <rect width="1000" height="400" fill="url(#spill)" clip-path="inset(4px round 196px)" />
    <!-- Glass of the display with its ribbon -->
    <rect x="106" y="66" width="28" height="268" fill="#2c7fb8" />
    <path class="ribbon" d="M112 84h16M112 102h16M112 120h16M112 138h16M112 262h16M112 280h16M112 298h16M112 316h16" />
    <rect x="134" y="58" width="496" height="284" rx="8" fill="#07030f" />
    <!-- The dial -->
    <g transform="translate(800 200)">
      <circle r="164" class="dial-rim" />
      <g class="ring"></g>
      <circle r="116" class="dial-face" />
      <path class="dial-seams" d="M0-116V-44M0 116V44M100.5-58 38-22M100.5 58 38 22M-100.5-58-38-22M-100.5 58-38 22" />
      <circle r="44" class="dial-hub" />
      <path class="dial-cross" d="M-15 0H15M0-15V15" />
    </g>
    <!-- Reflections on the case -->
    <rect x="4" y="4" width="992" height="392" rx="196" fill="url(#shell)" class="case" />
    <path class="gloss" d="M47.6 112A176 176 0 0 1 200 24H640" />
  </svg>
  <div class="display"><canvas width="128" height="64"></canvas></div>`;

function addLights(ring) {
  for (let i = 0; i < LIGHTS; i++) {
    const angle = (i / LIGHTS) * 2 * Math.PI;
    const place = { cx: (140 * Math.sin(angle)).toFixed(1), cy: (-140 * Math.cos(angle)).toFixed(1) };
    for (const [name, r] of [["led", 13], ["led-light", 13], ["led-core", 6]]) {
      const circle = document.createElementNS("http://www.w3.org/2000/svg", "circle");
      for (const [key, value] of Object.entries({ class: name, r, ...place })) circle.setAttribute(key, value);
      ring.append(circle);
    }
  }
}

/** Draws lines of text in the middle of the display, with a bar below them if there is a progress from 0 to 1 */
export function drawLines(screen, lines, progress) {
  const top = progress === undefined ? 32 - lines.length * 7 + 4 : 13;
  lines.forEach((line, i) => screen.centered(top + i * 14, line));
  if (progress !== undefined) screen.bar(8, 43, 112, 11, progress);
}

/** Needs elements with the ids city, sign, stage and status */
export class Scene {
  #sign = document.getElementById("sign");
  #status = document.getElementById("status");
  #boards;

  constructor() {
    const board = document.createElement("div");
    board.className = "board";
    board.innerHTML = BOARD;
    addLights(board.querySelector(".ring"));
    const reflection = board.cloneNode(true);
    reflection.classList.add("reflection");
    reflection.querySelector("defs").remove(); // the ids of the original serve both
    document.getElementById("stage").append(board, reflection);
    this.board = board;
    this.#boards = [board, reflection].map((element) => ({
      screen: new Screen(element.querySelector("canvas")),
      lights: [...element.querySelectorAll(".led-light, .led-core")],
    }));

    const city = document.getElementById("city");
    let width = 0;
    new ResizeObserver(() => {
      // On phones the height changes while scrolling, that needs no new city
      if (city.clientWidth === width) return;
      width = city.clientWidth;
      drawCity(city);
    }).observe(city);
  }

  /**
   * @param {object} state
   * @param {string} state.light a color of site.css: cyan, yellow, orange, pink, green or red
   * @param {string} state.sign two characters
   * @param {(screen: Screen) => void} state.draw what is on the display
   * @param {number} [state.progress] from 0 to 1, the part of the ring that is lit
   * @param {boolean} [state.busy] the ring turns, for work of unknown length
   * @param {string} [state.spoken] for screen readers
   */
  show({ light, sign, draw, progress, busy = false, spoken = "" }) {
    const part = progress ?? (busy ? 3 / LIGHTS : 1);
    for (const { screen, lights } of this.#boards) {
      screen.clear();
      draw(screen);
      lights.forEach((circle, i) => {
        // Two circles for each light. The last one that is on may be dimmed.
        const on = Math.min(1, Math.max(0, part * LIGHTS - Math.floor(i / 2)));
        circle.style.setProperty("--on", on.toFixed(2));
      });
    }
    document.body.classList.toggle("busy", busy);
    document.body.dataset.light = light;
    if (this.#status.textContent !== spoken) this.#status.textContent = spoken;
    if (this.#sign.textContent !== sign) this.#changeSign(sign);
  }

  #changeSign(text) {
    this.#sign.replaceChildren(
      ...[...text].map((letter) => Object.assign(document.createElement("span"), { textContent: letter })),
    );
    this.#sign.classList.remove("starting");
    this.#sign.getBoundingClientRect(); // lets the animation start again
    this.#sign.classList.add("starting");
  }
}
