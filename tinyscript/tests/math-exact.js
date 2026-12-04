function observe(n) {
  console.log(n);
  return n;
}

export function main() {
  const count = Math.clz32;
  if (count.length !== 1 || count.name !== "clz32" || count() !== 32 ||
      count("8") !== 28 || count(-1.5) !== 0 || count(Infinity) !== 32) return 1;
  const mul = Math.imul;
  if (mul.length !== 2 || mul.name !== "imul" || mul(-1, 5) !== -5 ||
      mul(4294967294, 5) !== -10 || mul(2147483648, -1) !== -2147483648 ||
      Math.imul("4", true) !== 4 || Reflect.apply(mul, null, [4, 6]) !== 24 ||
      mul(5) !== 0) return 2;
  if (Math.imul() !== 0 || Math.imul(3) !== 0 || Math.clz32() !== 32) return 11;
  const operand = [2];
  if (Math.imul(operand, 3, operand[0] = 4) !== 12 || Math.clz32(operand, operand[0] = 1) !== 31) return 12;
  if (Math.sign("-9") !== -1 || Math.sign(Infinity) !== 1 ||
      1 / Math.sign(-0) !== -Infinity || !Number.isNaN(Math.sign())) return 3;
  if (Math.round(0.49999999999999994) !== 0 || Math.round(1.5) !== 2 ||
      Math.round(-1.5) !== -1 || 1 / Math.round(-0.5) !== -Infinity ||
      Math.round(-0.5000000000000001) !== -1 || Math.round(Infinity) !== Infinity) return 4;
  if (Math.f16round(65519) !== 65504 || Math.f16round(-65520) !== -Infinity ||
      Math.f16round(1.00048828125) !== 1 || Math.f16round(1.0004882812500002) !== 1.0009765625 ||
      Math.f16round(0.000000059604644775390625) !== 0.000000059604644775390625 ||
      1 / Math.f16round(-0.0000000298023223876953125) !== -Infinity) return 5;
  try {
    Math.imul(2n, observe(41), observe(42));
    return 6;
  } catch (error) {
    if (error.name !== "TypeError") return 7;
  }
  try {
    Math.clz32(Symbol());
    return 8;
  } catch (error) {
    if (error.name !== "TypeError") return 9;
  }
  if (Math.round(2.5, observe(43)) !== 3) return 10;
  console.log(44);
  return 0;
}
