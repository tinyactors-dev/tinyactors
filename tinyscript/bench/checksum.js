export function main() {
  let hash = 0;
  let index = 0;
  while (index < 12000) {
    hash = Math.imul(hash + index, 16777619);
    index += 1;
  }
  return hash;
}
