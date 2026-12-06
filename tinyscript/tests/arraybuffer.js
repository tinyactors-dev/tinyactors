// ArrayBuffer over the byte stores typed arrays view: construction, the getters, slice, isView,
// a typed array's buffer shared by every view of its bytes, a typed array made from a buffer, and
// transfer, which detaches the buffer and every view of it.
// Returns 0, or the number of the first check that failed.
export function main() {
  const empty = new ArrayBuffer(0);
  if (empty.byteLength !== 0 || empty.maxByteLength !== 0 || empty.resizable || empty.detached) return 1;
  const buffer = new ArrayBuffer(8);
  if (buffer.byteLength !== 8 || buffer.maxByteLength !== 8 || Object.getPrototypeOf(buffer) !== ArrayBuffer.prototype ||
      !(buffer instanceof ArrayBuffer) || ArrayBuffer.length !== 1 || ArrayBuffer.name !== "ArrayBuffer" ||
      Object.prototype.toString.call(buffer) !== "[object ArrayBuffer]" || ArrayBuffer.prototype.constructor !== ArrayBuffer ||
      ArrayBuffer[Symbol.species] !== ArrayBuffer) return 2;
  if (new ArrayBuffer().byteLength !== 0 || new ArrayBuffer(2.9).byteLength !== 2 || new ArrayBuffer("3").byteLength !== 3) return 3;
  let thrown = "";
  try { new ArrayBuffer(-1); } catch (error) { thrown += error.name; }
  try { ArrayBuffer(1); } catch (error) { thrown += error.name; }
  try { buffer.resize(4); } catch (error) { thrown += error.name; }
  try { ArrayBuffer.prototype.slice.call({}, 0); } catch (error) { thrown += error.name; }
  if (thrown !== "RangeErrorTypeErrorTypeErrorTypeError") return 4;
  // A typed array over a buffer views its bytes; its buffer is the same object.
  const bytes = new Uint8Array(buffer, 2, 4);
  bytes[0] = 7;
  bytes[3] = 9;
  if (bytes.buffer !== buffer || bytes.byteOffset !== 2 || bytes.length !== 4 || bytes.byteLength !== 4) return 5;
  const whole = new Uint8Array(buffer);
  if (whole.length !== 8 || whole[2] !== 7 || whole[5] !== 9 || whole.buffer !== buffer) return 6;
  if (new Uint8Array(buffer, 8).length !== 0 || new Uint8Array(buffer, 3).length !== 5) return 7;
  thrown = "";
  try { new Uint8Array(buffer, 9); } catch (error) { thrown += error.name; }
  try { new Uint8Array(buffer, 4, 5); } catch (error) { thrown += error.name; }
  if (thrown !== "RangeErrorRangeError") return 8;
  // A typed array's own buffer: made at the first read, the same for its subarrays.
  const own = new Uint8Array([1, 2, 3, 4]);
  const tail = own.subarray(1);
  const ownBuffer = own.buffer;
  if (!(ownBuffer instanceof ArrayBuffer) || ownBuffer.byteLength !== 4 || own.buffer !== ownBuffer || tail.buffer !== ownBuffer) return 9;
  const later = own.subarray(2, 2);
  if (later.buffer !== ownBuffer || later.byteOffset !== 2 || later.length !== 0) return 10;
  const view = new Uint8Array(ownBuffer, 1, 2);
  view[0] = 50;
  if (own[1] !== 50 || tail[0] !== 50) return 11;
  if (new Uint8Array(0).buffer.byteLength !== 0) return 12;
  // slice copies.
  const copy = ownBuffer.slice(1, -1);
  if (copy.byteLength !== 2 || copy === ownBuffer || new Uint8Array(copy).join() !== "50,3") return 13;
  new Uint8Array(copy)[0] = 0;
  if (own[1] !== 50 || ownBuffer.slice(-1).byteLength !== 1 || ownBuffer.slice(3, 1).byteLength !== 0) return 14;
  // isView.
  if (!ArrayBuffer.isView(own) || ArrayBuffer.isView(buffer) || ArrayBuffer.isView([]) || ArrayBuffer.isView()) return 15;
  // A subclass.
  class Chunk extends ArrayBuffer {}
  const chunk = new Chunk(3);
  if (!(chunk instanceof Chunk) || chunk.byteLength !== 3 || Object.getPrototypeOf(chunk) !== Chunk.prototype) return 16;
  // transfer moves the bytes to a new buffer and detaches the old one, with every view of it.
  const source = new Uint8Array([1, 2, 3, 4]);
  const part = source.subarray(1, 3);
  const data = new DataView(source.buffer);
  const moved = source.buffer.transfer();
  if (moved.byteLength !== 4 || moved.detached || new Uint8Array(moved).join() !== "1,2,3,4") return 17;
  if (!source.buffer.detached || source.buffer.byteLength !== 0 || source.length !== 0 || source.byteLength !== 0 ||
      source.byteOffset !== 0 || part.length !== 0 || source[0] !== undefined || data.byteLength !== 0 || data.byteOffset !== 0) return 18;
  source[0] = 5;
  if (source[0] !== undefined || new Uint8Array(moved)[0] !== 1) return 19;
  thrown = "";
  try { source.fill(0); } catch (error) { thrown += error.name; }
  try { data.getUint8(0); } catch (error) { thrown += error.name; }
  try { for (const key of source.keys()) thrown += key; } catch (error) { thrown += error.name; }
  try { source.buffer.slice(0); } catch (error) { thrown += error.name; }
  try { source.buffer.transfer(); } catch (error) { thrown += error.name; }
  try { new Uint8Array(source.buffer); } catch (error) { thrown += error.name; }
  try { new Uint8Array(source); } catch (error) { thrown += error.name; }
  if (thrown !== "TypeError".repeat(7)) return 20;
  // A new length truncates or pads with zeros.
  const shorter = moved.transfer(2), longer = shorter.transferToFixedLength(3);
  if (shorter.byteLength !== 0 || longer.byteLength !== 3 || new Uint8Array(longer).join() !== "1,2,0") return 21;
  // A resizable buffer: a length-tracking view follows it, a fixed one goes out of bounds and back.
  const ledger = new ArrayBuffer(4, { maxByteLength: 8 });
  const entries = new Uint8Array(ledger), window = new Uint8Array(ledger, 2, 2), rest = new DataView(ledger, 1);
  entries.set([1, 2, 3, 4]);
  if (!ledger.resizable || ledger.maxByteLength !== 8 || longer.resizable || longer.maxByteLength !== 3) return 22;
  ledger.resize(8);
  if (entries.length !== 8 || window.length !== 2 || rest.byteLength !== 7 || entries.join() !== "1,2,3,4,0,0,0,0") return 23;
  entries[7] = 9;
  ledger.resize(3);
  if (entries.join() !== "1,2,3" || window.length !== 0 || window.byteOffset !== 0 || rest.byteLength !== 2) return 24;
  thrown = "";
  try { window.fill(0); } catch (error) { thrown += error.name; }
  try { ledger.resize(9); } catch (error) { thrown += error.name; }
  try { new ArrayBuffer(5, { maxByteLength: 4 }); } catch (error) { thrown += error.name; }
  try { longer.resize(1); } catch (error) { thrown += error.name; }
  if (thrown !== "TypeErrorRangeErrorRangeErrorTypeError") return 25;
  ledger.resize(6);
  if (window.join() !== "3,0" || entries.join() !== "1,2,3,0,0,0" || entries.subarray(4).length !== 2) return 26;
  const kept = ledger.transfer();
  if (!ledger.detached || entries.length !== 0 || !kept.resizable || kept.maxByteLength !== 8 || kept.transferToFixedLength().resizable) return 27;
  return 0;
}
