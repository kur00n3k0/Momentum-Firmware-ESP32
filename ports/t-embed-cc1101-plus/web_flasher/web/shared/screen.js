// Draws like the display of the board: 128x64 pixels in one color

// 5x7 letters from space to ~, five columns each, the lowest bit is at the top
const FONT =
  "0000000000" + "00005f0000" + "0007000700" + "147f147f14" + "242a7f2a12" + "2313086462" + "3649552250" +
  "0005030000" + "001c224100" + "0041221c00" + "14083e0814" + "08083e0808" + "0050300000" + "0808080808" +
  "0060600000" + "2010080402" + "3e5149453e" + "00427f4000" + "4261514946" + "2141454b31" + "1814127f10" +
  "2745454539" + "3c4a494930" + "0171090503" + "3649494936" + "064949291e" + "0036360000" + "0056360000" +
  "0814224100" + "1414141414" + "0041221408" + "0201510906" + "324979413e" + "7e1111117e" + "7f49494936" +
  "3e41414122" + "7f4141221c" + "7f49494941" + "7f09090901" + "3e4149497a" + "7f0808087f" + "00417f4100" +
  "2040413f01" + "7f08142241" + "7f40404040" + "7f020c027f" + "7f0408107f" + "3e4141413e" + "7f09090906" +
  "3e4151215e" + "7f09192946" + "4649494931" + "01017f0101" + "3f4040403f" + "1f2040201f" + "3f4038403f" +
  "6314081463" + "0708700807" + "6151494543" + "007f414100" + "0204081020" + "0041417f00" + "0402010204" +
  "4040404040" + "0001020400" + "2054545478" + "7f48444438" + "3844444420" + "384444487f" + "3854545418" +
  "087e090102" + "0c5252523e" + "7f08040478" + "00447d4000" + "2040443d00" + "7f10284400" + "00417f4000" +
  "7c04180478" + "7c08040478" + "3844444438" + "7c14141408" + "081414187c" + "7c08040408" + "4854545420" +
  "043f444020" + "3c4040207c" + "1c2040201c" + "3c4030403c" + "4428102844" + "0c5050503c" + "4464544c44" +
  "0008364100" + "00007f0000" + "0041360800" + "1008081008";

const LETTER = 6;
const INK = "#1a0b00";

/** Pixels of an icon as in the manifest, the format of scripts/flipper/assets/icon.py: a byte that says
 * whether they are compressed with heatshrink (window of 8 bits, lengths of 4 bits) */
export function decodeIcon(data) {
  if (!data[0]) return data.subarray(1);
  const input = data.subarray(4, 4 + data[2] + data[3] * 256);
  let position = 0;
  const take = (count) => {
    let value = 0;
    for (; count; count--, position++) value = value * 2 + ((input[position >> 3] >> (7 - (position & 7))) & 1);
    return value;
  };
  const output = [];
  while (position + 9 <= input.length * 8) {
    if (take(1)) {
      output.push(take(8));
    } else {
      if (position + 12 > input.length * 8) break;
      const distance = take(8) + 1;
      for (let length = take(4) + 1; length; length--) output.push(output[output.length - distance] ?? 0);
    }
  }
  return output;
}

export class Screen {
  constructor(canvas) {
    this.canvas = canvas;
    this.context = canvas.getContext("2d");
  }

  clear() {
    this.context.clearRect(0, 0, this.canvas.width, this.canvas.height);
    this.context.fillStyle = INK;
  }

  text(x, y, text) {
    for (const letter of text) {
      const code = letter.charCodeAt(0);
      const index = (code >= 32 && code < 127 ? code : 63) - 32;
      for (let column = 0; column < 5; column++) {
        const bits = parseInt(FONT.substr(index * 10 + column * 2, 2), 16);
        for (let row = 0; row < 7; row++) if ((bits >> row) & 1) this.context.fillRect(x + column, y + row, 1, 1);
      }
      x += LETTER;
    }
  }

  centered(y, text) {
    const most = Math.floor(this.canvas.width / LETTER);
    const shown = text.length > most ? `${text.slice(0, most - 2)}..` : text;
    this.text(Math.round((this.canvas.width - shown.length * LETTER + 1) / 2), y, shown);
  }

  /** An icon of an application, 10x10 pixels */
  icon(x, y, data, scale = 1) {
    if (!data) return;
    const bitmap = decodeIcon(data);
    for (let row = 0; row < 10; row++) {
      for (let column = 0; column < 10; column++) {
        if ((bitmap[row * 2 + (column >> 3)] >> (column & 7)) & 1) {
          this.context.fillRect(x + column * scale, y + row * scale, scale, scale);
        }
      }
    }
  }

  frame(x, y, width, height) {
    this.context.fillRect(x + 1, y, width - 2, 1);
    this.context.fillRect(x + 1, y + height - 1, width - 2, 1);
    this.context.fillRect(x, y + 1, 1, height - 2);
    this.context.fillRect(x + width - 1, y + 1, 1, height - 2);
  }

  bar(x, y, width, height, part) {
    this.frame(x, y, width, height);
    this.context.fillRect(x + 2, y + 2, Math.round((width - 4) * part), height - 4);
  }
}
