// The embedding suite's SharedArrayBuffer fixture: blocks dropped at once, one kept in a global,
// and a block the host hands in, under a record's b, read through a view.
export function drop() {
  for (let i = 0; i < 3; ++i) new SharedArrayBuffer(16);
  return 0;
}

export function keep() {
  globalThis.kept = new SharedArrayBuffer(8, { maxByteLength: 32 });
  new Int32Array(globalThis.kept)[0] = 7;
  return 0;
}

export function read(holder) {
  return new Int32Array(holder.b)[0];
}
