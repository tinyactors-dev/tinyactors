function observe(value) {
  console.log(value);
  return value;
}

export function main() {
  if (Math.fround(16777217) !== 16777216 || 1 / Math.fround(-0) !== -Infinity ||
      Math.fround("3.5") !== 3.5 || Math.fround(1e40) !== Infinity || !Number.isNaN(Math.fround())) return 1;
  if (Math.sqrt(2) !== Math.SQRT2 || Math.sqrt(Number.MIN_VALUE) !== 2.2227587494850775e-162 ||
      1 / Math.sqrt(-0) !== -Infinity || !Number.isNaN(Math.sqrt(-1)) || Math.sqrt(Infinity) !== Infinity) return 1;
  console.log(Math.max(Math.floor(-0.75), Math.ceil(-1.5), false));
  console.log(1 / Math.trunc(-0.75));
  console.log(1 / Math.max(-0, -0));
  console.log(1 / Math.max(-0, 0));
  console.log(1 / Math.min(0, -0));
  console.log(Math.abs(-Math.min()));
  console.log(Math.max());
  const missing = Math.min(Math.abs(), 7);
  if (missing !== missing) { console.log(1); }
  console.log(Math.trunc(-12.875));
  console.log(Math.floor(4503599627370496 - 0.5));
  console.log(Math.abs(observe(-3), observe(8), 4n));
  console.log(Math.min(observe(4), observe(1), observe(7)));
  console.log(Math.floor(Math.PI) + Math.ceil(Math.SQRT2) + Math.trunc(Math.E));
}
