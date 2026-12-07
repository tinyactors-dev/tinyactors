// %TypedArray%.prototype.subarray and ArrayBuffer.prototype.slice with a species of the program's, as
// a packet decoder does: a frame class whose views stay frames, a header read through a guest
// valueOf, a payload buffer subclass, and the refusals of a species that answers the wrong thing.
// Returns 0, or the number of the first check that failed.
class Frame extends Uint8Array {}
class Payload extends ArrayBuffer {}

export function main() {
  const frame = new Frame([7, 1, 2, 3, 9]);
  const body = frame.subarray(1, 4);
  if (!(body instanceof Frame) || body.join() !== "1,2,3" || body.byteOffset !== 1 || body.buffer !== frame.buffer) return 1;

  // The start converts before the constructor is read; the species gets «buffer, byteOffset, length».
  const order = [];
  let received;
  const packet = new Uint16Array([1, 2, 3, 4]);
  Object.defineProperty(packet, "constructor", { get() { order.push("constructor"); return { [Symbol.species]: function (buffer, offset, length) { received = [offset, length]; return new Uint16Array(buffer, offset, length); } }; } });
  const tail = packet.subarray({ valueOf() { order.push("start"); return 1; } });
  if (order.join() !== "start,constructor" || received.join() !== "2,3" || tail.join() !== "2,3,4") return 2;

  const raw = new Payload(6);
  new Uint8Array(raw).set([1, 2, 3, 4, 5, 6]);
  const piece = raw.slice(2, -1);
  if (!(piece instanceof Payload) || piece.byteLength !== 3 || new Uint8Array(piece).join() !== "3,4,5") return 3;

  // A species answering the sliced buffer, a short buffer, a non-buffer, or a typed array of the other content type.
  const refusals = [
    () => { const b = new ArrayBuffer(4); b.constructor = { [Symbol.species]: function () { return b; } }; b.slice(); },
    () => { const b = new ArrayBuffer(4); b.constructor = { [Symbol.species]: function () { return new ArrayBuffer(1); } }; b.slice(); },
    () => { const b = new ArrayBuffer(4); b.constructor = { [Symbol.species]: function () { return {}; } }; b.slice(); },
    () => { const t = new BigInt64Array(2); t.constructor = { [Symbol.species]: function (b) { return new Uint8Array(b); } }; t.subarray(); },
    () => { const t = new Uint8Array(2); t.constructor = 1; t.subarray(); },
  ];
  for (let i = 0; i < refusals.length; i++) {
    let failed = "";
    try { refusals[i](); } catch (error) { failed = error.name; }
    if (failed !== "TypeError") return 4 + i;
  }
  return 0;
}
