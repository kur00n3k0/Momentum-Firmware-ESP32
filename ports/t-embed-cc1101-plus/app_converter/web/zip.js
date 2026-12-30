// Writes a zip archive without compression

const CRC_TABLE = Uint32Array.from({ length: 256 }, (_, value) => {
  for (let i = 0; i < 8; i++) value = value & 1 ? (value >>> 1) ^ 0xedb88320 : value >>> 1;
  return value;
});

function crc32(bytes) {
  let crc = 0xffffffff;
  for (const byte of bytes) crc = CRC_TABLE[(crc ^ byte) & 0xff] ^ (crc >>> 8);
  return ~crc >>> 0;
}

/** A name that is not taken yet: "a.fap", "a (2).fap" */
function uniqueName(name, taken) {
  const dot = name.lastIndexOf(".");
  let result = name;
  // The SD card does not distinguish upper and lower case
  for (let i = 2; taken.has(result.toLowerCase()); i++) result = `${name.slice(0, dot)} (${i})${name.slice(dot)}`;
  taken.add(result.toLowerCase());
  return result;
}

/**
 * @param {{name: string, bytes: Uint8Array}[]} files
 * @param {Date} date
 * @returns {Blob}
 */
export function createZip(files, date = new Date()) {
  const time = (date.getHours() << 11) | (date.getMinutes() << 5) | (date.getSeconds() >> 1);
  const day = ((date.getFullYear() - 1980) << 9) | ((date.getMonth() + 1) << 5) | date.getDate();
  const parts = [];
  const directory = [];
  const taken = new Set();
  let offset = 0;
  for (const { name, bytes } of files) {
    const path = new TextEncoder().encode(uniqueName(name, taken));
    // What both headers have in common: version, UTF-8 names, no compression, time, checksum, sizes
    const common = new DataView(new ArrayBuffer(26));
    common.setUint16(0, 20, true);
    common.setUint16(2, 0x0800, true);
    common.setUint16(6, time, true);
    common.setUint16(8, day, true);
    common.setUint32(10, crc32(bytes), true);
    common.setUint32(14, bytes.length, true);
    common.setUint32(18, bytes.length, true);
    common.setUint16(22, path.length, true);

    const position = new DataView(new ArrayBuffer(14));
    position.setUint32(10, offset, true);
    directory.push(Uint8Array.of(0x50, 0x4b, 1, 2, 20, 0), common, position, path);
    parts.push(Uint8Array.of(0x50, 0x4b, 3, 4), common, path, bytes);
    offset += 30 + path.length + bytes.length;
  }
  const end = new DataView(new ArrayBuffer(22));
  end.setUint32(0, 0x06054b50, true);
  end.setUint16(8, files.length, true);
  end.setUint16(10, files.length, true);
  end.setUint32(12, directory.reduce((sum, part) => sum + part.byteLength, 0), true);
  end.setUint32(16, offset, true);
  return new Blob([...parts, ...directory, end], { type: "application/zip" });
}
