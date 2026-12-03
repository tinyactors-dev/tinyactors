export function* batches(remaining: number): number {
  while (remaining > 0) {
    let processed = yield remaining;
    remaining -= processed;
  }
  return remaining;
}
