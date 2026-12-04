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
  return 0;
}
