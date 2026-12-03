export function main() {
  let total = 0;
  let index = 0;
  while (index < 300000) {
    total += index * index;
    index += 1;
  }
  return total;
}
