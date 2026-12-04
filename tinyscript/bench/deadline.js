export function main() {
  let total = 0;
  for (let elapsed = 0; elapsed < 100000; elapsed++) {
    const remaining = Math.max(0, 30000 - elapsed);
    total += Math.min(1000, remaining);
  }
  return total;
}
