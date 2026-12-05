// ArrayBuffer over the byte stores typed arrays view: construction, the getters, slice, isView,
// a typed array's buffer shared by every view of its bytes, and a typed array made from a buffer.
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
  return 0;
}
