function square(value) {
  return value * value;
}

export function main() {
  let total = 0;
  let index = 0;
  while (index < 300000) {
    total += square(index);
    index += 1;
  }
  return total;
}
