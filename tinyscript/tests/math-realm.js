function replaceDuringCall(realm) {
  realm.abs = () => -100;
  return -5;
}

function largest(left, right) {
  return Math.max(left, right);
}

function sum(a, b) { return a + b; }

/* A call before the first Math call: no kernel, so Math.abs is read after the call replaced it. */
function replacedFirst(value) {
  const replaced = replaceDuringCall(Math);
  return Math.abs(value) + replaced + Number("1");
}

export function main() {
  const maths = globalThis.Math;
  if (typeof maths !== "object" || Object.keys(maths).length !== 0 ||
      maths.PI !== 3.141592653589793 || maths["abs"](-3) !== 3 ||
      maths[Symbol.toStringTag] !== "Math" || maths.toString() !== "[object Math]") return 1;
  try { maths.PI = 0; return 2; } catch (e) { if (e.name !== "TypeError") return 3; }
  const guest = Object.create(maths);
  try { guest.PI = 0; return 4; } catch (e) { if (e.name !== "TypeError") return 5; }
  const abs = maths.abs;
  maths.abs = () => 27;
  if (abs(-3) !== 3 || maths.abs(-4) !== 27) return 6;
  if (Math !== maths || Math.abs(7) !== 27 || Math["abs"]() !== 27) return 7;
  Math.abs = abs;
  if (Math.abs(replaceDuringCall(maths)) !== 5 || Math.abs(-2) !== -100) return 8;
  Math.min = Math.max;
  if (Math.min(3, 5) !== 5) return 9;
  Math = { marker: "changed", abs() { return this.marker; } };
  if (Math.abs(12) !== "changed" || Math !== globalThis.Math || typeof Math.sqrt !== "undefined") return 10;
  Math.max = () => ({ value: "guest result" });
  if (largest(2, 4).value !== "guest result") return 11;
  Math.min = () => { throw 123; };
  if ([2,3,5].reduce(sum, 0) !== 10) return 14;
  Math = 42;
  if (typeof Math !== "number" || Math !== 42) return 11;
  Math = maths;
  if (largest(-2, 5) !== 5) return 12;
  maths.max = () => "replaced";
  if (largest(2, 5) !== "replaced") return 13;
  maths.abs = abs;
  if (replacedFirst(3) !== -104) return 15;
  return 0;
}
