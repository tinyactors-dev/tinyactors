import { liveChart } from '/assets/components/live-chart.mjs';
import { clamp, controller, ease, node, stage, svg } from './motion.mjs';
import { capacityTerminalMark, draftingLayerMark } from './capacity-icons.mjs';

const actorRoles = [
  { icon: 'socket', tone: 'pine', label: 'WebSocket connection', job: 'Tracks whether the browser is connected or reconnecting.' },
  { icon: 'request', tone: 'ochre', label: 'HTTP request lifecycle', job: 'Tracks each request until the response is ready.' },
  { icon: 'subscription', tone: 'slate', label: 'Redis connection', job: 'Maintains the subscription that supplies live updates.' },
];
const icons = {
  browser: 'M3 5H29V26H3ZM3 11H29M7 8H8M10 8H11M14 8H15M8 17L11 20L8 23M15 23H22',
  socket: 'M11 5V11M21 5V11M8 11H24V16A8 8 0 0 1 8 16ZM16 24V28',
  request: 'M4 10H26M21 5L26 10L21 15M28 22H6M11 17L6 22L11 27',
  subscription: 'M6 17A10 10 0 0 1 26 17M10 17A6 6 0 0 1 22 17M13.5 17A2.5 2.5 0 0 1 18.5 17M16 21V26',
  redis: 'M3 10L16 4L29 10L16 16ZM3 15L16 21L29 15M3 20L16 26L29 20',
};
const layers = {
  left: [[0, 1, 1], [1, 1, 1], [1, 1, 0], [0, 1, 0]],
  right: [[1, 1, 1], [1, 0, 1], [1, 0, 0], [1, 1, 0]],
  top: [[0, 0, 1], [1, 0, 1], [1, 1, 1], [0, 1, 1]],
};
const lerp = (a, b, t) => a + (b - a) * t;
const fade = (t, inAt, inTime, outAt, outTime) =>
  ease((t - inAt) / inTime) * (1 - ease((t - outAt) / outTime));

function symbol(name) {
  return svg('path', { d: icons[name], class: 'capacity-icon', transform: 'translate(-16 -16)' });
}

function diagramLabel(content, x, y, className = '') {
  const label = svg('text', { x, y, class: className, 'text-anchor': 'middle' });
  label.textContent = content;
  return label;
}

function prism(className) {
  const group = svg('g', { class: className });
  const faces = Object.entries(layers).map(([face, corners]) => {
    const shape = svg('polygon', { class: `capacity-face capacity-face--${face}` });
    group.append(shape);
    return { shape, corners };
  });
  return {
    group,
    project(x, y, size, height = size) {
      for (const { shape, corners } of faces) {
        const points = corners.map(([u, v, w]) => `${x + (u - v) * size},${y + (u + v - 1) * size / 2 + (1 - w) * height}`);
        shape.setAttribute('points', points.join(' '));
      }
    },
  };
}

function terminal(name, position, label, drafting) {
  const group = svg('g', { class: 'capacity-terminal', transform: `translate(${position.join(' ')})` });
  if (drafting) {
    group.append(
      capacityTerminalMark(name),
      svg('circle', { cx: name === 'browser' ? 27 : -27, cy: 0, r: 2.8, class: 'ta-schematic-pad' }),
    );
  } else {
    group.append(svg('rect', { x: -27, y: -27, width: 54, height: 54, rx: 2 }), symbol(name));
  }
  if (label) group.append(diagramLabel(label, 0, 48));
  return group;
}

function track(parent, paths) {
  const group = svg('g', { class: 'capacity-traces' });
  const segments = paths.map(d => {
    const path = svg('path', { d });
    group.append(path);
    return path;
  });
  parent.append(group);
  const lengths = segments.map(segment => segment.getTotalLength());
  const total = lengths.reduce((sum, length) => sum + length);
  return {
    group,
    position(fraction) {
      let remaining = clamp(fraction) * total;
      for (const [i, segment] of segments.entries()) {
        if (remaining <= lengths[i] || i === segments.length - 1) return segment.getPointAtLength(remaining);
        remaining -= lengths[i];
      }
    },
  };
}

function drawPacket(packet, route, progress, alpha = 1) {
  packet.style.opacity = String(alpha);
  if (!alpha) return;
  const { x, y } = route.position(progress);
  packet.setAttribute('cx', x.toFixed(2));
  packet.setAttribute('cy', y.toFixed(2));
}

function connectProcess(parent, drafting) {
  const network = svg('g', { class: 'capacity-network' });
  const browserYs = [155, 224, 293];
  const clients = [
    { path: 'M157 155H177L198 181H216', port: [216, 181] },
    { path: 'M157 224H216', port: [216, 224] },
    { path: 'M157 293H175L200 267H216', port: [216, 267] },
  ];
  const cache = { path: 'M484 224H514L534 207H563', port: [484, 224] };
  const links = [...clients, cache].map(({ path, port }) => {
    const route = track(network, [path]);
    const [cx, cy] = port;
    const call = svg('circle', { r: 5, class: 'capacity-packet capacity-packet--request' });
    const reply = svg('circle', { r: 4.5, class: 'capacity-packet' });
    route.group.append(svg('circle', { cx, cy, r: 3, class: 'capacity-port' }), call, reply);
    return { route, call, reply };
  });
  network.append(
    ...browserYs.map(y => terminal('browser', [130, y], null, drafting)),
    diagramLabel('Browsers', 130, 351, 'capacity-network-label'),
    terminal('redis', [590, 207], 'Redis', drafting),
  );
  parent.append(network);
  return {
    render(opacity, time) {
      network.style.opacity = String(opacity);
      if (!opacity) return;
      links.forEach(({ route, call, reply }, index) => {
        const cycle = time / 1.65 + index * .17;
        const outbound = (cycle + .03) % 1;
        const inbound = (cycle + .32) % 1;
        drawPacket(call, route, outbound, ease(outbound * 12) * ease((1 - outbound) * 12));
        drawPacket(reply, route, 1 - inbound, ease(inbound * 12) * ease((1 - inbound) * 12));
      });
    },
  };
}

const introductionSeconds = 12;

function capacityIntroduction(picture, chartText) {
  const panel = svg('foreignObject', { x: 235, y: 7, width: 230, height: 360 });
  const diagram = node('div', 'capacity-intro-chart');
  const chart = liveChart(chartText, diagram);
  chart.show('online');
  panel.append(diagram);
  picture.append(panel);
  const label = diagramLabel('', 350, 384, 'capacity-process-label');
  picture.append(label);
  let current = -1;
  return (time, actorIndex, title) => {
    const fold = ease((time - 2.45) / 1.3);
    const alpha = 1 - ease((time - 3.05) / .64);
    panel.style.visibility = alpha ? 'visible' : 'hidden';
    diagram.style.opacity = String(alpha);
    diagram.style.transform = `translateY(${-45 * fold}px) perspective(520px) rotateX(${57 * fold}deg) rotateZ(${45 * fold}deg) scale(${lerp(1, .52, fold)})`;
    label.style.opacity = String(1 - ease((time - 11.85) / .15));
    if (actorIndex !== current) {
      label.textContent = title;
      current = actorIndex;
    }
  };
}

/** Three actors pass messages for a session, which is the unit repeated in one process. */
export function capacityScene(host, {
  seconds = 19, depth = 6, connection = 'WebSocket session', openingSeconds = seconds * .79,
  fillSeconds, drafting = false, memoryBenchmark, introChart,
} = {}) {
  if (!Number.isInteger(depth) || depth < 2 || depth > 10) throw new RangeError('Use a cube depth of 2–10');
  const root = stage(host, 'capacity', 'WebSocket, request-response and Redis subscription actors combine into one session. Many browsers keep separate sessions in the same process, exchanging messages through the process and with Redis.');
  const picture = svg('svg', { class: 'capacity-illustration', viewBox: '65 0 570 420', 'aria-hidden': 'true' });
  const exploded = svg('g');
  const routes = track(exploded, introChart ? [
    'M157 135H216L230 142H350L390 163',
    'M390 163H484L500 179V252L479 276H350',
    'M350 276L309 253H245L232 240V226L249 209H350',
    'M350 209L391 232H516L535 282H553',
  ] : [
    'M157 135H216L230 142H350L390 163',
    'M390 163H466L478 175V179L466 191H398L350 209',
    'M350 209L390 232H473L485 244V252L473 264H412L350 276',
    'M350 276L398 294H523L535 282H553',
  ]);
  const browser = terminal('browser', [130, 135], 'Browser', drafting);
  const redis = terminal('redis', [580, 282], 'Redis', drafting);
  exploded.append(browser, redis);

  const stack = svg('g');
  const orderedRoles = introChart ? [actorRoles[0], actorRoles[2], actorRoles[1]] : actorRoles;
  const actors = orderedRoles.slice().reverse().map(({ icon, tone }) => {
    const body = prism(`capacity-actor capacity-actor--${tone}`);
    const mark = drafting ? draftingLayerMark(icon) : symbol(icon);
    const markFrame = svg('g');
    markFrame.append(mark);
    body.group.append(markFrame);
    stack.append(body.group);
    return { ...body, markFrame };
  }).reverse();
  const exchange = svg('g');
  const request = svg('circle', { r: 5, class: 'capacity-packet capacity-packet--request' });
  const updates = Array.from({ length: 3 }, () => svg('circle', { r: 4.5, class: 'capacity-packet' }));
  exchange.append(request, ...updates);
  exploded.append(stack, exchange);

  const process = svg('g');
  const shell = prism('capacity-shell');
  const width = 134, centerX = 350, floorY = 218;
  const step = width / depth, cell = step * .905;
  const firstCellY = floorY + step / 2 - cell;
  shell.project(centerX, floorY - width / 2, width);
  process.append(shell.group);
  const units = [];
  for (let z = 0; z < depth; z++) {
    for (let sum = 0; sum <= 2 * depth - 2; sum++) {
      for (let x = 0; x < depth; x++) {
        const y = sum - x;
        if (y < 0 || y >= depth) continue;
        const unit = prism('capacity-unit');
        unit.project(centerX + (x - y) * step, firstCellY + (x + y) * step / 2 - z * step, cell);
        process.append(unit.group);
        units.push(unit.group);
      }
    }
  }
  const network = connectProcess(process, drafting);
  const frameLabel = diagramLabel('One application process', centerX, 387, 'capacity-process-label');
  process.append(frameLabel);
  picture.append(process, exploded);
  const introduce = introChart && capacityIntroduction(picture, introChart);
  const footer = node('div', 'motion__footer capacity-caption');
  const caption = node('span');
  const key = drafting || memoryBenchmark ? node('strong', 'capacity-layer-key') : null;
  if (key) footer.append(key);
  const number = new Intl.NumberFormat('en');
  const benchmark = memoryBenchmark && node('a', 'capacity-memory-link',
    `≈ ${number.format(Math.round(memoryBenchmark.processBytes / memoryBenchmark.actors))} B per actor`);
  const population = node('span', 'capacity-population');
  if (benchmark) benchmark.href = memoryBenchmark.href;
  footer.append(caption);
  root.append(picture, footer);

  let visibleUnits = units.length;
  let previousCaption;
  return controller(seconds, progress => {
    const elapsed = progress * seconds;
    const introducing = introduce && elapsed < introductionSeconds;
    const time = Math.max(0, elapsed - (introduce ? introductionSeconds : 0));
    const t = clamp(time / openingSeconds);
    const roleIndex = elapsed < 4.8 ? 0 : elapsed < 7.7 ? 1 : 2;
    const role = orderedRoles[roleIndex];
    if (introduce) introduce(elapsed, roleIndex, role.label);
    const pack = ease((t - .47) / .12);
    const pullBack = ease((t - .59) / .12);
    const showShell = ease((t - .62) / .15);
    const actorWidth = lerp(86, cell, pullBack);
    const actorHeight = lerp(13, cell / 3, pullBack);
    const top = lerp(186, firstCellY, pullBack);
    const marks = 1 - ease((t - .52) / .07);
    actors.forEach(({ group, markFrame, project }, i) => {
      const shown = introducing
        ? ease((elapsed - [2.7, 4.8, 7.7][i]) / .46)
        : introduce ? 1 : ease((t - .04 - i * .06) / .07);
      const y = lerp(142 + i * 67, top + i * lerp(13, cell / 3, pullBack), pack);
      project(centerX, y - (1 - shown) * 13, actorWidth, actorHeight);
      markFrame.setAttribute('transform', `translate(${centerX} ${y + (drafting ? 5 : -1)})`);
      markFrame.style.opacity = String(introducing && i === 0 ? ease((elapsed - 3.05) / .65) : marks);
      group.style.opacity = String(shown * (1 - ease((t - .685) / .027)));
    });

    routes.group.style.opacity = String(fade(t, .11, .13, .45, .05));
    browser.style.opacity = String(introducing ? 0 : 1 - ease((t - .46) / .06));
    redis.style.opacity = String(fade(t, .135, .09, .45, .06));
    drawPacket(request, routes, (t - .105) / .177, fade(t, .105, .02, .278, .017));
    updates.forEach((packet, i) => {
      const start = .292 + i * .026;
      drawPacket(packet, routes, 1 - (t - start) / .117, fade(t, start, .014, start + .101, .016));
    });

    const fill = fillSeconds === undefined
      ? ease((t - .715) / .22)
      : clamp((time - openingSeconds * .715) / fillSeconds);
    process.style.opacity = String(ease((t - .62) / .09));
    shell.group.style.opacity = frameLabel.style.opacity = String(showShell);
    network.render(ease((t - .71) / .12), time);

    const count = t < .69 ? 0 : Math.max(1, Math.round(fill * units.length));
    for (let i = Math.min(count, visibleUnits); i < Math.max(count, visibleUnits); i++) {
      units[i].style.display = i < count ? '' : 'none';
    }
    if (count === 1) units[0].style.opacity = String(ease((t - .69) / .02));
    if (count > 1) units[0].style.opacity = '1';
    const showMemory = benchmark && t >= .69;
    const currentCaption = introducing ? role.job
      : t < .47 ? (introduce ? 'WebSocket · Redis subscription · HTTP request' : 'WebSocket · request / response · Redis subscription')
      : showMemory ? 'WebSocket benchmark' : t < .71 ? `One ${connection}` : 'New connections add more sessions';
    if (previousCaption !== currentCaption) {
      if (key) key.textContent = introducing ? `Layer ${roleIndex + 1} of 3`
        : showMemory ? 'Small actors make room for more sessions' : 'Each layer is a statechart-backed actor';
      if (showMemory) caption.replaceChildren(benchmark, ' in Node.js.');
      else caption.textContent = currentCaption;
      if (showMemory) footer.insertBefore(population, caption);
      else population.remove();
    }
    if (showMemory && (count !== visibleUnits || previousCaption !== currentCaption)) {
      const fraction = count / units.length;
      const actorCount = Math.round(fraction * memoryBenchmark.actors / 1000) * 1000;
      const memory = Math.round(fraction * memoryBenchmark.processBytes / 2 ** 20);
      population.textContent = `${number.format(actorCount)} WebSocket actors · ≈ ${number.format(memory)} MiB`;
    }
    visibleUnits = count;
    previousCaption = currentCaption;
  });
}
