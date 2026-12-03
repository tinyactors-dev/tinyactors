import { clamp, controller, ease, node, stage, svg } from './motion.mjs';

const descriptions = [
  'Load chart v2 into the running host.',
  'Start a new actor on v2.',
  'Messages to export.7 still reach it on v1.',
  'Migrate export.7 to v2 at the same address.',
];

function label(value, x, y, className) {
  const text = svg('text', { x, y, class: className });
  text.textContent = value;
  return text;
}

function position(x, y) {
  return 'translate(' + x + ' ' + y + ')';
}

// Open state nodes show the rules stored in a chart definition.
function chartSheet(value, x, y) {
  const sheet = svg('g', { transform: position(x, y) });
  sheet.append(
    svg('path', { d: 'M0 0H142L156 14V38H0ZM142 0V14H156', class: 'ta-schematic-node deploy-sheet' }),
    svg('path', { d: 'M17 25L30 13H40M36 9L40 13L36 17', class: 'deploy-chart-wire' }),
    svg('circle', { cx: 15, cy: 26, r: 3.25, class: 'deploy-state' }),
    svg('circle', { cx: 44, cy: 13, r: 3.25, class: 'deploy-state' }),
    label(value, 56, 24, 'deploy-chart-title'),
  );
  return sheet;
}

// An actor has an address and its own current state, marked in pine.
function runningActor(address, x, y, active) {
  const actor = svg('g', { class: 'deploy-actor', transform: position(x, y) });
  const states = [26, 78, 130];
  actor.append(
    svg('rect', { width: 156, height: 66, rx: 1, class: 'ta-schematic-node deploy-actor-case' }),
    svg('path', { d: 'M0 28H156M35 46H68M64 42L68 46L64 50M88 46H121M117 42L121 46L117 50', class: 'deploy-chart-wire' }),
    svg('circle', { cx: 15, cy: 14, r: 3.5, class: 'deploy-running-dot' }),
    label(address, 26, 19, 'deploy-address'),
    ...states.map((cx, i) => svg('circle', { cx, cy: 46, r: 7, class: i === active ? 'deploy-state is-active' : 'deploy-state' })),
    svg('circle', { cx: states[active], cy: 46, r: 2.5, class: 'deploy-running-dot' }),
    svg('circle', { cy: 14, r: 3, class: 'ta-schematic-pad' }),
  );
  return actor;
}

export function deploymentScene(host, { seconds = 13 } = {}) {
  const root = stage(host, 'deployment', 'The running host keeps both chart versions. Pine marks each actor’s current state. During migration, export.7 keeps its address and its state.');
  const picture = svg('svg', { viewBox: '0 0 560 326', class: 'deploy-plate ta-instrument__grid', 'aria-hidden': 'true' });
  const boundary = svg('rect', { x: 26, y: 66, width: 508, height: 244, rx: 1, class: 'deploy-host' });
  const incoming = chartSheet('Chart v2', 344, 12);
  const oldVersion = chartSheet('Chart v1', 60, 106);
  const newVersion = chartSheet('Chart v2', 344, 106);
  const actor = runningActor('export.7', 60, 167, 1);
  const spawned = runningActor('export.8', 344, 167, 0);
  const paths = [
    'M422 50V106',
    'M422 144V167',
    'M8 181H60',
    'M216 181H266L282 197V231L302 251H344',
  ].map(d => svg('path', { d, class: 'deploy-trace' }));
  const pulse = svg('circle', { r: 4.5, class: 'deploy-running-dot deploy-packet' });
  picture.append(boundary, label('One running host', 48, 91, 'deploy-host-label'), incoming,
    svg('path', { d: 'M138 144V167M500 125H518V242L509 251H500', class: 'deploy-trace' }),
    ...paths, oldVersion, newVersion, spawned, actor, pulse);
  const footer = node('div', 'motion__footer deploy-caption');
  footer.setAttribute('role', 'status');
  root.append(picture, footer);
  const lengths = paths.map(path => path.getTotalLength());
  return controller(seconds, progress => {
    const index = Math.min(3, Math.floor(progress * 4));
    const beat = progress * 4 - index;
    const migrated = index === 3 ? ease((beat - .34) / .44) : 0;
    actor.setAttribute('transform', position(60 + 284 * migrated, 167 + 70 * migrated));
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
