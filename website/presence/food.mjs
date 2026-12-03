// The ochre seed pile and carried grain are the same marks wherever ants forage.
export const GRAIN_INK = 'rgb(184, 134, 46)';

export function drawFoodPile(context, x, y, { id, left, time = 0, shake = 0 }) {
  const radius = 60 * left + 14;
  const gradient = context.createRadialGradient(x, y, 0, x, y, radius);
  gradient.addColorStop(0, 'rgba(216, 166, 78, 0.16)');
  gradient.addColorStop(1, 'rgba(216, 166, 78, 0)');
  context.fillStyle = gradient;
  context.beginPath();
  context.arc(x, y, radius, 0, Math.PI * 2);
  context.fill();
  context.fillStyle = 'rgba(184, 134, 46, 0.6)';
  const seeds = Math.max(1, Math.ceil(left * 9));
  for (let i = 0; i < seeds; i++) {
    const angle = i * 2.4 + id, r = 2.2 * Math.sqrt(i);
    const jitter = shake * Math.sin(time / 30 + i);
    context.beginPath();
    context.ellipse(x + Math.cos(angle) * r + jitter, y + Math.sin(angle) * r, 1.6, 1.1, angle, 0, Math.PI * 2);
    context.fill();
  }
}
