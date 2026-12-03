// Formica rufa nests taper into the surrounding forest floor. Their cover
// is a mat of needles and small sticks with several openings.
import { drawFoodPile } from '/assets/presence/food.mjs';

export function drawFood(paint, x, y, left) {
  paint.save();
  paint.translate(x, y);
  // Presence's artwork uses screen pixels; the Anthill uses field units.
  paint.scale(.64, .64);
  drawFoodPile(paint, 0, 0, { id: (x * 13 + y * 17) % (2 * Math.PI), left });
  paint.restore();
}

const SIZE = 448;
const HALF = SIZE / 2;
const OPENINGS = [[0, 0, 13, 9], [73, 35, 7, 4], [-72, 32, 7, 5], [-35, -54, 6, 4]];
const FORMS = {
  branch: 'M-46 6 -33 0 -18-3 -5-3 9-9 25-18 39-22 46-19 41-15 26-11 13-6 28-4 45-5 50-2 49 1 36 4 25 3 12 4 0 7 -17 8 -33 12 -46 13Z',
  twig: 'M-35 8 Q-20 1-9 2 L3-3 -1-12 3-14 8-5 18-7 32-16 35-14 24-5 13-2 3 2 -12 6 -33 11Z',
  bark: 'M-26 7 -24-1 -29-7 -22-13 -6-12 6-16 11-11 24-13 30-7 28-3 32 2 24 11 10 16 6 13 -4 15 -14 11Z',
  leaf: 'M-26 1 C-17-1-16-13-5-14 C3-15 10-13 25-15 C21-10 23 0 15 7 C7 15-3 17-11 11 C-17 8-21 4-26 3Z',
};
const INKS = {
  branch: ['#82654b', '#a88a60', '#987658'],
  twig: ['#776355', '#87724e', '#aa8559'],
  bark: ['#9b795a', '#7f624e', '#b59268'],
  leaf: ['#9f9564', '#ba8b58', '#7c8760', '#ae9b69', '#917249'],
  needles: ['#9c8b5b', '#8e8f62', '#a18156'],
};
// The largest pieces give the pile its silhouette. Smaller material lies
// below them, leaving gaps where the soil and openings show through.
const ARRANGEMENT = [
  ['branch', -44, -30, -0.62, 1.17], ['branch', 38, 48, 0.53, 1.25],
  ['branch', 62, -45, -1.05, 0.84], ['branch', -62, 49, 0.44, 0.8],
  ['leaf', -34, -67, 0.19, .87], ['leaf', -63, 23, -0.41, 0.8],
  ['leaf', 49, -30, -0.72, .87], ['leaf', 52, 48, 0.36, .92],
  ['leaf', -64, 87, 0.31, .75], ['leaf', 96, 1, 0.33, .85],
  ['bark', 11, -60, 0.2, 0.88], ['bark', -25, 45, -0.09, .95],
  ['bark', -77, -40, -.63, 0.9], ['bark', 101, 31, .2, .75],
  ['twig', 70, 65, -0.72, .93], ['twig', -60, -57, 0.66, .72],
  ['twig', 19, -86, -0.5, 1.02], ['twig', -22, 65, -0.51, 0.99],
  ['needles', 50, 0, -.62, 1], ['needles', 4, 66, 0.36, 1],
  ['needles', -42, 17, -0.39, .93], ['needles', -16, -43, 0.57, .81],
  ['needles', 110, -22, 0.11, .96], ['needles', -99, 34, -.22, .82],
];

/** Render each mound once; the camera then scales that plate in world units. */
export function mound(seed) {
  const canvas = new OffscreenCanvas(SIZE, SIZE);
  const ctx = canvas.getContext('2d');
  ctx.translate(HALF, HALF);
  ctx.lineCap = 'round';
  ctx.lineJoin = 'round';
  const random = randomFrom(seed);
  const paths = Object.fromEntries(Object.entries(FORMS).map(([kind, data]) => [kind, new Path2D(data)]));
  const extent = angle => 146 + 10 * Math.sin(angle * 3 + seed) + 7 * Math.cos(angle * 5 - seed);

  // Sparse soil granules break the perimeter into the field. Readable
  // silhouettes, veins, and forked branches carry the detail in close-up.
  for (let i = 0; i < 145; i++) {
    const angle = 2 * Math.PI * random();
    const progress = Math.sqrt(random()) * 1.18;
    const r = extent(angle) * progress;
    const theta = angle + random() * 2;
    const rx = 1.4 + random() ** 2 * 4.4;
    ctx.globalAlpha = progress > .94 ? .19 : .23;
    ctx.fillStyle = i % 3 ? '#8d745b' : '#e1cbaa';
    ctx.beginPath();
    ctx.ellipse(Math.cos(angle) * r, Math.sin(angle) * r * .8, rx, rx * .6, theta, 0, 2 * Math.PI);
    ctx.fill();
  }

  const mirror = seed % 2 === 0 ? 1 : -1;
  for (const [spread, size, rotation] of [[1.14, .62, -.87], [1.01, .86, 1.15], [.89, 1.03, 0]]) {
    const sine = Math.sin(rotation), cosine = Math.cos(rotation);
    for (const [kind, x, y, angle, scale] of ARRANGEMENT) {
      const px = (x * cosine - y * sine) * spread * mirror;
      const py = (x * sine + y * cosine) * spread;
      ctx.save();
      ctx.translate(px + (random() - .5) * 11, py + (random() - .5) * 9);
      ctx.rotate((angle + rotation) * mirror + (random() - .5) * .28);
      ctx.scale(scale * size, scale * size);
      const colors = INKS[kind];
      drawDebris(ctx, paths, kind, colors[Math.floor(random() * colors.length)]);
      ctx.restore();
    }
  }

  // Put the openings over the mat and touch their lower lip with a little
  // of the soil colour. The worker's nest destination is at the large one.
  for (const [x, y, w, h] of OPENINGS) {
    ctx.globalAlpha = .7;
    ctx.fillStyle = '#d1b894';
    ctx.beginPath();
    ctx.ellipse(x * mirror, y + 1.6, w + 2.4, h + 1.6, -.25 * mirror, 0, 2 * Math.PI);
    ctx.fill();
    ctx.globalAlpha = .92;
    ctx.fillStyle = '#48382b';
    ctx.beginPath();
    ctx.ellipse(x * mirror, y - .5, w, h, -.25 * mirror, 0, 2 * Math.PI);
    ctx.fill();
  }
  return canvas;
}

function drawDebris(ctx, paths, kind, ink) {
  ctx.fillStyle = ink;
  ctx.strokeStyle = ink;
  ctx.globalAlpha = .73;
  if (kind === 'needles') {
    // A sprig of long pine needles gathered by their stem.
    ctx.lineWidth = 1.65;
    ctx.beginPath();
    ctx.moveTo(-26, 6);
    ctx.quadraticCurveTo(-4, 2, 27, -4);
    for (let i = 0; i < 6; i++) {
      const x = -17 + i * 6;
      ctx.moveTo(x, 4 - i);
      ctx.quadraticCurveTo(x + 6, -6 - i, x + 23, -22 + i);
      ctx.moveTo(x, 4 - i);
      ctx.quadraticCurveTo(x + 8, 9 - i, x + 21, 14 - 2 * i);
    }
    ctx.stroke();
    return;
  }
  const path = paths[kind];
  if (kind === 'branch' || kind === 'bark') {
    ctx.save();
    ctx.translate(1, 2.5);
    ctx.globalAlpha = .17;
    ctx.fillStyle = '#493425';
    ctx.fill(path);
    ctx.restore();
  }
  ctx.fill(path);
  ctx.globalAlpha = .45;
  ctx.lineWidth = kind === 'branch' ? 1.7 : 1.15;
  ctx.strokeStyle = '#624b39';
  ctx.stroke(path);
  if (kind === 'leaf') {
    ctx.strokeStyle = '#f1ddac';
    ctx.beginPath();
    ctx.moveTo(-25, 3);
    ctx.quadraticCurveTo(-8, 3, 21, -12);
    for (let i = 0; i < 4; i++) {
      const x = -12 + 6 * i, y = 1 - i * 2.5;
      ctx.moveTo(x, y);
      ctx.lineTo(x + 3, y - 7);
      ctx.moveTo(x + 3, y - 1);
      ctx.lineTo(x + 11, y + 5);
    }
    ctx.stroke();
  } else if (kind === 'branch' || kind === 'bark') {
    ctx.strokeStyle = '#dcc597';
    ctx.beginPath();
    ctx.moveTo(kind === 'branch' ? -40 : -20, kind === 'branch' ? 7 : 3);
    ctx.quadraticCurveTo(-7, 3, kind === 'branch' ? 26 : 20, kind === 'branch' ? -11 : -4);
    ctx.moveTo(-13, 7);
    ctx.lineTo(1, 5);
    ctx.moveTo(6, 1);
    ctx.lineTo(15, 2);
    ctx.stroke();
  }
}

function randomFrom(seed) {
  return () => {
    seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0;
    return seed / 2 ** 32;
  };
}
