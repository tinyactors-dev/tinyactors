// DataView over an ArrayBuffer: construction and its errors, the getters, each element type's get
// and set in both byte orders, bounds, and views that share a buffer with typed arrays.
// Returns 0, or the number of the first check that failed.
export function main() {
  const buffer = new ArrayBuffer(16);
  const view = new DataView(buffer);
  if (view.buffer !== buffer || view.byteLength !== 16 || view.byteOffset !== 0 || DataView.length !== 1 ||
      Object.prototype.toString.call(view) !== "[object DataView]" || Object.getPrototypeOf(view) !== DataView.prototype ||
      !ArrayBuffer.isView(view) || DataView.prototype.constructor !== DataView) return 1;
  const part = new DataView(buffer, 4, 8);
  if (part.byteOffset !== 4 || part.byteLength !== 8 || new DataView(buffer, 16).byteLength !== 0 || new DataView(buffer, 10).byteLength !== 6) return 2;
  let thrown = "";
  try { new DataView({}); } catch (error) { thrown += error.name; }
  try { new DataView(buffer, 17); } catch (error) { thrown += error.name; }
  try { new DataView(buffer, 8, 9); } catch (error) { thrown += error.name; }
  try { DataView(buffer); } catch (error) { thrown += error.name; }
  try { new DataView(new Uint8Array(4)); } catch (error) { thrown += error.name; }
  if (thrown !== "TypeErrorRangeErrorRangeErrorTypeErrorTypeError") return 3;
  // Big-endian by default, little-endian on request.
  view.setUint16(0, 0x1234);
  view.setUint16(2, 0x1234, true);
  const bytes = new Uint8Array(buffer);
  if (bytes[0] !== 0x12 || bytes[1] !== 0x34 || bytes[2] !== 0x34 || bytes[3] !== 0x12) return 4;
  if (view.getUint16(0) !== 0x1234 || view.getUint16(0, true) !== 0x3412 || view.getInt8(0) !== 0x12 || view.getUint8(1) !== 0x34) return 5;
  view.setInt32(4, -2);
  if (view.getInt32(4) !== -2 || view.getUint32(4) !== 4294967294 || view.getInt16(6) !== -2 || bytes[7] !== 254 || part.getInt32(0) !== -2) return 6;
  view.setFloat64(8, Math.PI, true);
  if (view.getFloat64(8, true) !== Math.PI || new Float64Array(buffer, 8, 1)[0] !== Math.PI) return 7;
  view.setFloat32(0, 1.5);
  if (view.getFloat32(0) !== 1.5 || view.getUint32(0) !== 0x3fc00000) return 8;
  view.setInt8(0, 200);
  view.setUint8(1, -1);
  view.setInt16(2, 70000);
  if (view.getInt8(0) !== -56 || view.getUint8(1) !== 255 || view.getUint16(2) !== 4464) return 9;
  // Bounds, conversions and receivers.
  thrown = "";
  try { view.getUint32(13); } catch (error) { thrown += error.name; }
  try { part.setFloat64(1, 0); } catch (error) { thrown += error.name; }
  try { view.getInt8(-1); } catch (error) { thrown += error.name; }
  try { DataView.prototype.getInt8.call(bytes, 0); } catch (error) { thrown += error.name; }
  if (thrown !== "RangeErrorRangeErrorRangeErrorTypeError") return 10;
  if (view.getUint8("1") !== 255 || view.getUint8(1.9) !== 255 || view.getUint8() !== 200 || view.setUint8(0, 1) !== undefined) return 11;
  if (view.getInt16(2, 1) !== view.getInt16(2, true) || view.getInt16(2, "") !== view.getInt16(2)) return 12;
  view.setFloat16(14, -2.5);
  if (view.getUint16(14) !== 0xc100 || view.getFloat16(14) !== -2.5 || view.getFloat16(14, true) !== new Float16Array(buffer, 14, 1)[0]) return 14;
  // The BigInt accessors: ToBigInt, then the low 64 bits in two's complement.
  const wide = new DataView(new ArrayBuffer(16));
  wide.setBigInt64(0, -2n);
  if (wide.getBigInt64(0) !== -2n || wide.getBigUint64(0) !== 2n ** 64n - 2n || wide.getUint8(0) !== 255) return 15;
  wide.setBigUint64(8, 2n ** 64n + 5n, true);
  if (wide.getBigUint64(8, true) !== 5n || wide.getBigInt64(8) !== 5n << 56n) return 16;
  wide.setBigInt64(0, "12");
  let refused = "";
  try { wide.setBigInt64(0, 1); } catch (error) { refused += error.name; }
  try { wide.getBigInt64(9); } catch (error) { refused += error.name; }
  if (wide.getBigInt64(0) !== 12n || refused !== "TypeErrorRangeError") return 17;
  // A subclass.
  class Reader extends DataView {
    first() { return this.getUint8(0); }
  }
  const reader = new Reader(buffer, 1);
  if (!(reader instanceof Reader) || reader.first() !== 255 || reader.byteLength !== 15) return 13;
  return 0;
}
