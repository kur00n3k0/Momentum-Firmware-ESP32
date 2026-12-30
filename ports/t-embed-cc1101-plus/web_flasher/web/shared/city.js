// The skyline behind the board, drawn once per size. The same seed gives the same city every time.

function random(seed) {
  return () => {
    seed = (seed + 0x6d2b79f5) | 0;
    let value = Math.imul(seed ^ (seed >>> 15), 1 | seed);
    value = (value + Math.imul(value ^ (value >>> 7), 61 | value)) ^ value;
    return ((value ^ (value >>> 14)) >>> 0) / 4294967296;
  };
}

// From far to near
const LAYERS = [
  { color: "#3b1660", height: [0.45, 0.8], width: [40, 90], lit: 0.1, light: 0.22 },
  { color: "#2a0e4a", height: [0.25, 0.58], width: [60, 130], lit: 0.16, light: 0.4 },
  { color: "#1a0833", height: [0.1, 0.34], width: [80, 180], lit: 0.12, light: 0.6 },
];
const WINDOWS = ["#ffd08a", "#ffd08a", "#ff7ac0", "#7ceaff"];

function drawTower(context, next, layer, x, top, width, bottom) {
  context.fillStyle = layer.color;
  context.fillRect(x, top, width, bottom - top);
  if (next() < 0.5) context.fillRect(x + width * 0.25, top - 14, width * 0.4, 14);
  if (next() < 0.35) context.fillRect(x + width * (0.3 + next() * 0.3), top - 60, 2, 60);

  // Whole floors are lit or dark, single windows look like noise
  context.globalAlpha = layer.light;
  for (let y = top + 12; y < bottom; y += 11) {
    if (next() > layer.lit * 2.2) continue;
    context.fillStyle = WINDOWS[Math.floor(next() * WINDOWS.length)];
    for (let window = x + 8; window < x + width - 9; window += 9) {
      if (next() < 0.55) context.fillRect(window, y, 5, 3);
    }
  }
  context.globalAlpha = 1;
}

export function drawCity(canvas) {
  const { clientWidth: width, clientHeight: height } = canvas;
  const scale = Math.min(devicePixelRatio, 2);
  canvas.width = width * scale;
  canvas.height = height * scale;
  const context = canvas.getContext("2d");
  context.scale(scale, scale);
  const next = random(1101);
  const between = ([from, to]) => from + next() * (to - from);

  for (const layer of LAYERS) {
    for (let x = -20; x < width; ) {
      const towerWidth = Math.round(between(layer.width));
      drawTower(context, next, layer, Math.round(x), Math.round(height * (1 - between(layer.height))), towerWidth, height);
      x += towerWidth + next() * 14;
    }
    // Smog between the layers
    const smog = context.createLinearGradient(0, height * 0.3, 0, height);
    smog.addColorStop(0, "#5a1a7000");
    smog.addColorStop(1, "#5a1a7088");
    context.fillStyle = smog;
    context.fillRect(0, 0, width, height);
  }
}
