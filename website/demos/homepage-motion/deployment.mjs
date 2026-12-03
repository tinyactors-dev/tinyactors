import { clamp, controller, ease, node, stage, svg } from './motion.mjs';

const descriptions = [
  'Load chart v2 into the running host.',
  'Start a new actor on v2.',
  'Messages to export.7 still reach it on v1.',
  'Migrate export.7 to v2 at the same address.',
];

function label(value, x, y, className = '') {
  const text = svg('text', { x, y, class: className, 'text-anchor': 'middle' });
  text.textContent = value;
  return text;
}

function chip(value, x, y, width, className = '') {
  const mark = svg('g', { class: className, transform: `translate(${x} ${y})` });
  const pins = 'M8-4v-5m9 5v-5m9 5v-5m0 43v5m-9-5v5m-9-5v5';
  mark.append(
    svg('rect', { x: 0, y: -4, width, height: 38, rx: 1, class: 'ta-schematic-node' }),
    svg('path', { d: pins, class: 'ta-schematic-glyph' }),
    label(value, width / 2, 20, 'deploy-chip-text'),
  );
  return mark;
}

/** The two chart versions and the actors they host remain visible during each step. */
export function deploymentScene(host, { seconds = 13 } = {}) {
  const root = stage(host, 'deployment', 'Load a chart, start a new actor, route a message to the old actor, then migrate it.');
  const picture = svg('svg', { viewBox: '0 0 560 302', class: 'deploy-plate ta-instrument__grid', 'aria-hidden': 'true' });
  const hostLine = svg('rect', { x: 22, y: 80, width: 516, height: 209, rx: 1, class: 'deploy-host' });
  const boundary = svg('path', { d: 'M280 117V265', class: 'deploy-divider' });
  const incoming = chip('Compiled chart v2', 335, 24, 164);
  const oldVersion = chip('Chart v1', 74, 135, 134);
  const newVersion = chip('Chart v2', 352, 135, 134);
  const actor = chip('export.7', 74, 208, 134, 'deploy-actor');
  const spawned = chip('export.8', 352, 208, 134, 'deploy-actor');
  const paths = [
    'M419 59V135',
    'M419 170V204',
    'M22 223H74',
    'M208 223H283L323 263H352',
  ].map(d => svg('path', { d, class: 'deploy-trace' }));
  const pulse = svg('circle', { r: 5.2, class: 'ta-schematic-pad' });
  picture.append(hostLine, boundary, label('One running host', 280, 105, 'deploy-host-label'),
    incoming, ...paths, oldVersion, newVersion, actor, spawned, pulse);
  const footer = node('div', 'motion__footer deploy-caption');
  footer.setAttribute('role', 'status');
  root.append(picture, footer);
  const lengths = paths.map(path => path.getTotalLength());
  return controller(seconds, progress => {
    const index = Math.min(3, Math.floor(progress * 4));
    const beat = progress * 4 - index;
    const migrated = index === 3 ? ease((beat - .34) / .44) : 0;
    actor.setAttribute('transform', `translate(${74 + 278 * migrated} ${208 + 40 * migrated})`);
    newVersion.style.opacity = String(index > 0 ? 1 : .25 + .75 * ease((beat - .37) / .32));
    spawned.style.opacity = String(index > 1 ? 1 : index === 1 ? ease((beat - .4) / .25) : 0);
    paths.forEach((path, i) => path.classList.toggle('is-current', i === index));
    const point = paths[index].getPointAtLength(lengths[index] * clamp(beat / .66));
    pulse.setAttribute('cx', point.x);
    pulse.setAttribute('cy', point.y);
    pulse.style.opacity = beat < .66 ? 1 : 0;
    if (footer.textContent !== descriptions[index]) footer.textContent = descriptions[index];
  });
}
