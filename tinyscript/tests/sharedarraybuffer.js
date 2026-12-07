// SharedArrayBuffer over a block the host lends: construction, the getters, grow, slice, views,
// structuredClone sharing the block, and ArrayBuffer's methods refusing it.
// Returns 0, or the number of the first check that failed.
export function main() {
  const fixed = new SharedArrayBuffer(8);
  if (fixed.byteLength !== 8 || fixed.maxByteLength !== 8 || fixed.growable ||
      Object.getPrototypeOf(fixed) !== SharedArrayBuffer.prototype || !(fixed instanceof SharedArrayBuffer) ||
      fixed instanceof ArrayBuffer || SharedArrayBuffer.length !== 1 || SharedArrayBuffer.name !== "SharedArrayBuffer" ||
      Object.prototype.toString.call(fixed) !== "[object SharedArrayBuffer]" ||
      SharedArrayBuffer[Symbol.species] !== SharedArrayBuffer ||
      Object.getOwnPropertyDescriptor(SharedArrayBuffer, Symbol.species).get.call(fixed) !== fixed) return 1;
  // Views see the block's bytes, zero at first.
  const words = new Int32Array(fixed);
  const bytes = new Uint8Array(fixed, 4);
  if (words.length !== 2 || words[1] !== 0 || words.buffer !== fixed) return 2;
  words[1] = 0x01020304;
  if (bytes[0] !== 4 || bytes[3] !== 1) return 3;
  const view = new DataView(fixed);
  if (view.getInt32(4, true) !== 0x01020304 || ArrayBuffer.isView(view) !== true) return 4;
  // slice copies into a new block.
  const part = fixed.slice(4, 6);
  if (!(part instanceof SharedArrayBuffer) || part.byteLength !== 2 || new Uint8Array(part)[0] !== 4) return 5;
  new Uint8Array(part)[0] = 9;
  if (bytes[0] !== 4) return 6;
  // grow raises the length in place; a length-tracking view follows it.
  const growing = new SharedArrayBuffer(4, { maxByteLength: 16 });
  const tracking = new Uint8Array(growing);
  tracking[0] = 7;
  if (!growing.growable || growing.maxByteLength !== 16 || tracking.length !== 4) return 7;
  growing.grow(12);
  if (growing.byteLength !== 12 || tracking.length !== 12 || tracking[0] !== 7 || tracking[11] !== 0) return 8;
  // structuredClone shares the block.
  const twin = structuredClone(fixed);
  if (!(twin instanceof SharedArrayBuffer) || twin === fixed || new Int32Array(twin)[1] !== 0x01020304) return 9;
  new Uint8Array(twin)[0] = 5;
  if (new Uint8Array(fixed)[0] !== 5) return 10;
  let thrown = "";
  try { SharedArrayBuffer(1); } catch (error) { thrown += error.name; }
  try { growing.grow(8); } catch (error) { thrown += error.name; }
  try { growing.grow(17); } catch (error) { thrown += error.name; }
  try { fixed.grow(9); } catch (error) { thrown += error.name; }
  try { new SharedArrayBuffer(4, { maxByteLength: 2 }); } catch (error) { thrown += error.name; }
  if (thrown !== "TypeErrorRangeErrorRangeErrorTypeErrorRangeError") return 11;
  thrown = "";
  try { ArrayBuffer.prototype.slice.call(fixed, 0); } catch (error) { thrown += error.name; }
  try { Object.getOwnPropertyDescriptor(ArrayBuffer.prototype, "byteLength").get.call(fixed); } catch (error) { thrown += error.name; }
  try { Object.getOwnPropertyDescriptor(SharedArrayBuffer.prototype, "byteLength").get.call(new ArrayBuffer(1)); } catch (error) { thrown += error.name; }
  if (thrown !== "TypeErrorTypeErrorTypeError") return 12;
  return 0;
}
