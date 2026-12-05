// TextEncoder and TextDecoder (the Encoding standard). Returns 0, or the number of the first check
// that failed.
function same(bytes, expected) {
  if (bytes.length !== expected.length) return false;
  for (let i = 0; i < expected.length; i++) if (bytes[i] !== expected[i]) return false;
  return true;
}

function throws(kind, run) {
  try { run(); } catch (error) { return error instanceof kind; }
  return false;
}

export function main() {
  const encoder = new TextEncoder();
  if (encoder.encoding !== "utf-8" || Object.prototype.toString.call(encoder) !== "[object TextEncoder]") return 1;
  if (!same(encoder.encode("aé€\u{1F600}"), [0x61, 0xC3, 0xA9, 0xE2, 0x82, 0xAC, 0xF0, 0x9F, 0x98, 0x80])) return 2;
  if (encoder.encode().length !== 0 || !(encoder.encode("x") instanceof Uint8Array)) return 3;
  if (!same(encoder.encode("\ud800x\udc00"), [0xEF, 0xBF, 0xBD, 0x78, 0xEF, 0xBF, 0xBD])) return 4;
  const room = new Uint8Array(5);
  const into = encoder.encodeInto("a€\u{1F600}", room);
  if (into.read !== 2 || into.written !== 4 || !same(room, [0x61, 0xE2, 0x82, 0xAC, 0])) return 5;
  if (!throws(TypeError, () => encoder.encodeInto("a", [])) || !throws(TypeError, () => TextEncoder())) return 6;
  const decoder = new TextDecoder();
  if (decoder.encoding !== "utf-8" || decoder.fatal !== false || decoder.ignoreBOM !== false) return 7;
  if (decoder.decode(new Uint8Array([0xEF, 0xBB, 0xBF, 0x61, 0xC3, 0xA9])) !== "aé" || decoder.decode() !== "") return 8;
  if (new TextDecoder("utf-8", { ignoreBOM: true }).decode(new Uint8Array([0xEF, 0xBB, 0xBF])) !== "﻿") return 9;
  // Maximal subparts: each ill-formed sequence is one U+FFFD (Encoding 9.1.1).
  if (decoder.decode(new Uint8Array([0xF0, 0x9F, 0x41, 0xC0, 0xED, 0xA0, 0x80, 0xE2, 0x82])) !== "�A�����") return 10;
  const stream = new TextDecoder();
  if (stream.decode(new Uint8Array([0xF0, 0x9F]), { stream: true }) !== "" ||
      stream.decode(new Uint8Array([0x98, 0x80]), { stream: true }) !== "\u{1F600}" ||
      stream.decode(new Uint8Array([0xE2])) !== "�") return 11;
  const fatal = new TextDecoder("UTF8", { fatal: true });
  if (!fatal.fatal || !throws(TypeError, () => fatal.decode(new Uint8Array([0xFF]))) || fatal.decode(new Uint8Array([0x61])) !== "a") return 12;
  const le = new TextDecoder(" utf-16 ");
  if (le.encoding !== "utf-16le" || le.decode(new Uint8Array([0xFF, 0xFE, 0x61, 0x00, 0x3D, 0xD8, 0x00, 0xDE])) !== "a\u{1F600}") return 13;
  const be = new TextDecoder("UnicodeFFFE");
  if (be.encoding !== "utf-16be" || be.decode(new Uint8Array([0x00, 0x61, 0xD8, 0x00, 0x00, 0x62, 0x00])) !== "a�b�") return 14;
  if (!throws(RangeError, () => new TextDecoder("nonsense")) || !throws(RangeError, () => new TextDecoder("replacement"))) return 15;
  if (!throws(TypeError, () => decoder.decode("text")) || !throws(TypeError, () => new TextDecoder("utf-8", 1))) return 16;
  class Lines extends TextDecoder {}
  if (!(new Lines() instanceof Lines) || new Lines().decode(new Uint8Array([0x62])) !== "b") return 17;
  return 0;
}
