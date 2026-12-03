import { clamp, controller, ease, node, stage, svg } from './motion.mjs';

const descriptions = [
  'Load WebSocket chart v2 with the reconnect timer fix.',
  'A new connection starts on v2.',
  'socket.opened still reaches ws.7 on v1.',
  'Move ws.7 to v2. It stays online at the same address.',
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
    label(value, 50, 25, 'deploy-chart-title'),
  );
  return sheet;
}

// An actor has an address and its own current state, marked in pine.
function runningActor(address, x, y, active) {
  const actor = svg('g', { class: 'deploy-actor', transform: position(x, y) });
  const states = ['online', 'recovering', 'offline'];
  const positions = [26, 78, 130];
  const dots = positions.map(cx => svg('circle', { cx, cy: 38, r: 5, class: 'deploy-state' }));
  const marker = svg('circle', { cy: 38, r: 2.5, class: 'deploy-running-dot' });
  const stateLabel = label('', 78, 61, 'deploy-state-label');
  actor.append(
    svg('rect', { width: 156, height: 66, rx: 1, class: 'ta-schematic-node deploy-actor-case' }),
    svg('path', { d: 'M0 28H156M34 38H69M65 34L69 38L65 42M86 38H122M118 34L122 38L118 42', class: 'deploy-chart-wire' }),
    svg('circle', { cx: 15, cy: 14, r: 3.5, class: 'deploy-running-dot' }),
    label(address, 26, 19, 'deploy-address'),
    stateLabel, ...dots, marker,
    svg('circle', { cy: 14, r: 3, class: 'ta-schematic-pad' }),
  );
  function showState(index) {
    if (stateLabel.textContent === states[index]) return;
    stateLabel.textContent = states[index];
    marker.setAttribute('cx', positions[index]);
    dots.forEach((dot, i) => dot.classList.toggle('is-active', i === index));
  }
  showState(active);
  return { element: actor, showState };
}

export function deploymentScene(host, { seconds = 13 } = {}) {
  const root = stage(host, 'deployment', 'Both WebSocket chart versions run in one host. The existing connection comes back online on v1, then moves to v2 while keeping its address and state.');
  const picture = svg('svg', { viewBox: '0 0 560 326', class: 'deploy-plate ta-instrument__grid', 'aria-hidden': 'true' });
  const boundary = svg('rect', { x: 26, y: 66, width: 508, height: 244, rx: 1, class: 'deploy-host' });
  const incoming = chartSheet('Chart v2', 344, 12);
  const oldVersion = chartSheet('Chart v1', 60, 106);
  const newVersion = chartSheet('Chart v2', 344, 106);
  const actor = runningActor('ws.7', 60, 167, 1);
  const spawned = runningActor('ws.8', 344, 167, 0);
  const paths = [
    'M422 50V106',
    'M422 144V167',
    'M8 181H60',
    'M216 181H266L282 197V231L302 251H344',
  ].map(d => svg('path', { d, class: 'deploy-trace' }));
  const pulse = svg('circle', { r: 4.5, class: 'deploy-running-dot deploy-packet' });
  picture.append(boundary, label('One running host', 48, 91, 'deploy-host-label'), incoming,
    svg('path', { d: 'M138 144V167M500 125H518V242L509 251H500', class: 'deploy-trace' }),
    ...paths, oldVersion, newVersion, spawned.element, actor.element, pulse);
  const footer = node('div', 'motion__footer deploy-caption');
  footer.setAttribute('role', 'status');
  root.append(picture, footer);
  const lengths = paths.map(path => path.getTotalLength());
  return controller(seconds, progress => {
    const index = Math.min(3, Math.floor(progress * 4));
    const beat = progress * 4 - index;
    const migrated = index === 3 ? ease((beat - .34) / .44) : 0;
    actor.element.setAttribute('transform', position(60 + 284 * migrated, 167 + 70 * migrated));
    actor.showState(index > 2 || (index === 2 && beat >= .66) ? 0 : 1);
    newVersion.style.opacity = String(index > 0 ? 1 : .25 + .75 * ease((beat - .37) / .32));
    spawned.element.style.opacity = String(index > 1 ? 1 : index === 1 ? ease((beat - .4) / .25) : 0);
    paths.forEach((path, i) => path.classList.toggle('is-current', i === index));
    const point = paths[index].getPointAtLength(lengths[index] * clamp(beat / .66));
    pulse.setAttribute('cx', point.x);
    pulse.setAttribute('cy', point.y);
    pulse.style.opacity = beat < .66 ? 1 : 0;
    if (footer.textContent !== descriptions[index]) footer.textContent = descriptions[index];
  });
}
