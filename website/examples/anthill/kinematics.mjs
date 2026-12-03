// The same stride law as the Presence gait. Trip phase is in strides;
// two strides make a full cycle of the rig's slower antenna sweep.
export const STRIDE_BASE = .4;
export const STRIDE_PER_SPEED = .06;
export const STRIDE_LIMIT = 2;

export function bodyLength(population) {
  return Math.max(2.5, 16 * (1000 / Math.max(1000, population)) ** .25);
}

export function strides(distance, span, length) {
  const speed = span > 0 ? distance / (span * length) : 0;
  return distance / (length * Math.min(STRIDE_LIMIT, STRIDE_BASE + STRIDE_PER_SPEED * speed));
}
