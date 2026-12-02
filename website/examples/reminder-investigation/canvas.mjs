import { components, connections, contracts } from './system.mjs';

const groups = {
  browser: 'browser', scheduler: 'scheduler', monitor: 'monitor', worker: 'monitor',
  recipients: 'monitor', delivery: 'monitor', inbox: 'inbox', property: 'inbox',
};

function node(tag, className, text) {
  const element = document.createElement(tag);
  element.className = className;
  if (text) element.textContent = text;
  return element;
}

function route(from, to) {
  return `${groups[from]}:${groups[to]}`;
}

export function mountCanvas(element, inspector, sources) {
  const lines = node('canvas', 'reminder-canvas__lines');
  lines.setAttribute('aria-hidden', 'true');
  const message = node('p', 'reminder-canvas__message');
  element.prepend(lines);
  element.append(message);
  const anchors = new Map(Array.from(element.querySelectorAll('[data-node]')).map(card => [card.dataset.node, card]));
  const routes = [...new Set(connections.map(([from, to]) => route(from, to)))]
    .map(pair => pair.split(':')).filter(([from, to]) => from !== to);
  const actorRows = Object.entries(components).filter(([, part]) => part.chart).map(([id, part]) => {
    const details = node('details', 'reminder-canvas__actor');
    const heading = node('summary', '', '');
    heading.append(node('strong', '', part.label));
    const status = node('span', 'reminder-canvas__state');
    heading.append(status);
    const events = Object.entries(contracts).filter(([, [from, to]]) => from === id || to === id)
      .map(([event, [, , fields]]) => `${event}(${Object.keys(fields).join(', ')})`);
    const source = node('pre', '', '');
    source.append(node('code', '', sources[part.chart].trim()));
    details.append(heading, node('p', '', events.join(' · ')), source);
    inspector.append(details);
    return [id, status];
  });

  let seen = 0;
  let active = new Set();
  const theme = new MutationObserver(draw);
  theme.observe(document.documentElement, { attributes: true, attributeFilter: ['data-theme'] });
  new ResizeObserver(draw).observe(element);

  function draw() {
    const bounds = element.getBoundingClientRect();
    const dpr = devicePixelRatio;
    lines.width = Math.round(bounds.width * dpr);
    lines.height = Math.round(bounds.height * dpr);
    const context = lines.getContext('2d');
    context.scale(dpr, dpr);
    const style = getComputedStyle(element);
    const base = style.getPropertyValue('--fg-2').trim();
    const accent = style.getPropertyValue('--accent').trim();
    const point = id => {
      const box = anchors.get(id).getBoundingClientRect();
      return { x: box.x - bounds.x, y: box.y - bounds.y, w: box.width, h: box.height };
    };

    for (const [from, to] of routes) {
      const a = point(from);
      const b = point(to);
      const ac = [a.x + a.w / 2, a.y + a.h / 2];
      const bc = [b.x + b.w / 2, b.y + b.h / 2];
      const stackedSchedule = from === 'scheduler' && matchMedia('(max-width: 560px)').matches;
      const horizontal = stackedSchedule || Math.abs(ac[0] - bc[0]) > 12;
      const direction = stackedSchedule ? 1 : Math.sign(bc[horizontal ? 0 : 1] - ac[horizontal ? 0 : 1]);
      const start = stackedSchedule ? [a.x, ac[1]]
        : horizontal ? [ac[0] + direction * a.w / 2, ac[1]] : [ac[0], ac[1] + direction * a.h / 2];
      const end = horizontal ? [bc[0] - direction * b.w / 2, bc[1]] : [bc[0], bc[1] - direction * b.h / 2];
      const highlighted = active.has(`${from}:${to}`);
      context.globalAlpha = highlighted ? 1 : 0.48;
      context.strokeStyle = highlighted ? accent : base;
      context.lineWidth = highlighted ? 2 : 1;
      context.beginPath();
      context.moveTo(...start);
      if (horizontal) {
        if (stackedSchedule) {
          context.lineTo(6, start[1]);
          context.lineTo(6, end[1]);
          context.lineTo(...end);
        } else {
          const mid = (start[0] + end[0]) / 2;
          context.bezierCurveTo(mid, start[1], mid, end[1], ...end);
        }
        context.lineTo(end[0] - direction * 7, end[1] + 4);
        context.moveTo(...end);
        context.lineTo(end[0] - direction * 7, end[1] - 4);
      } else {
        const mid = (start[1] + end[1]) / 2;
        context.bezierCurveTo(start[0], mid, end[0], mid, ...end);
        context.lineTo(end[0] + 4, end[1] - direction * 7);
        context.moveTo(...end);
        context.lineTo(end[0] - 4, end[1] - direction * 7);
      }
      context.stroke();
    }
  }

  return function show(state, actors) {
    for (const [id, status] of actorRows) status.textContent = actors[id];
    if (seen > state.messages.length) seen = 0;
    const batch = state.messages.slice(seen).filter(entry => groups[entry.from] !== groups[entry.to]);
    seen = state.messages.length;
    if (batch.length > 0) {
      active = new Set(batch.map(entry => route(entry.from, entry.to)));
      const latest = batch.at(-1);
      const from = components[latest.from].label;
      const to = components[latest.to].label;
      message.textContent = `${from} → ${to} · ${latest.event}`;
    }
    element.dataset.running = String(actors.monitor === 'running');
    draw();
  };
}
