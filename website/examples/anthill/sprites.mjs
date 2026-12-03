// Bake the Presence rig's planted-foot gait at a few speeds. The renderers
// pick a pose by speed and distance travelled, with no skeleton per ant.
import { advance, BODY, CENTER, makeAnt } from '/assets/presence/ant.mjs';
import { pose, rig } from '/assets/presence/rig.mjs';
import { strides } from './kinematics.mjs';

export const FRAMES = 24; // two strides, including the antenna sweep
export const COLUMNS = FRAMES + 1; // frame zero is the standing pose
export const CELL = 96;
export const SPEEDS = [1, 2.5, 5, 9];
export const ROWS = SPEEDS.length * 2;
export const EXTENT = 1024 / BODY; // width of a cell in body lengths

const INK = '#302B28';

export function poseRow(speed) {
  const [a, b, c, d] = SPEEDS;
  if (speed < (a + b) / 2) return 0;
  if (speed < (b + c) / 2) return 1;
  return speed < (c + d) / 2 ? 2 : 3;
}

export function poseFrame(distance, span, length, fraction, phase) {
  if (distance < .5 || span <= 0) return 0;
  const stride = phase + strides(distance, span, length) * fraction;
  return 1 + Math.floor((stride % 2) * FRAMES / 2);
}

export async function atlas(svgText, colors) {
  const canvas = new OffscreenCanvas(CELL * COLUMNS, CELL * ROWS);
  const context = canvas.getContext('2d');
  // Bake each skeleton once and only recolour its graphite parts per colony.
  const svg = new DOMParser().parseFromString(svgText, 'image/svg+xml').documentElement;
  svg.querySelector('metadata')?.remove();
  svg.querySelector('#background')?.remove();
  svg.setAttribute('viewBox', `${CENTER[0] - 512} ${CENTER[1] - 512} 1024 1024`);
  const body = svg.querySelector('#ant');
  body.removeAttribute('id');
  const skeleton = rig(body);
  const serializer = new XMLSerializer();
  const idle = makeAnt({ scale: 1 / BODY });
  advance(idle, 0);
  const template = (ant) => {
    pose(skeleton, ant.pose);
    body.setAttribute('transform', `rotate(${ant.sway} ${CENTER.join(' ')})`);
    return serializer.serializeToString(svg);
  };
  const still = template(idle);

  for (const [speedIndex, speed] of SPEEDS.entries()) {
    // The model's absolute idle cutoff is in pixels per second. Solve at
    // normal stage scale and express the requested speed in body lengths.
    const ant = makeAnt({ scale: 100 / BODY });
    ant.target.v = speed * 100;
    const step = 1 / 360;
    // Let the ant settle into a steady 2-stride walk before taking poses.
    while (ant.phase < 4) advance(ant, step);
    const frames = [still];
    for (let frame = 0; frame < FRAMES; frame++) {
      const phase = 4 + 2 * frame / FRAMES;
      while (ant.phase < phase) advance(ant, step);
      frames.push(template(ant));
    }
    await Promise.all(colors.flatMap((color, colony) => frames.map(async (markup, frame) => {
      const image = await rasterize(markup.replaceAll(INK, color));
      context.drawImage(image, frame * CELL, (colony * SPEEDS.length + speedIndex) * CELL, CELL, CELL);
    })));
  }
  return canvas;
}

async function rasterize(svgText) {
  const url = URL.createObjectURL(new Blob([svgText], { type: 'image/svg+xml' }));
  try {
    const image = new Image(CELL, CELL);
    image.src = url;
    await image.decode();
    return image;
  } finally {
    URL.revokeObjectURL(url);
  }
}
