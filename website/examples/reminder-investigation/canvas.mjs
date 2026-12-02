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

function mountWires(element, map, isOverview = false) {
  const lines = node('canvas', 'reminder-canvas__lines');
  lines.setAttribute('aria-hidden', 'true');
  element.prepend(lines);
  const anchors = new Map(Array.from(element.querySelectorAll('[data-node]')).map(card => [card.dataset.node, card]));
  const route = (from, to) => `${map[from]}:${map[to]}`;
  const routes = [...new Set(connections.map(([from, to]) => route(from, to)))]
    .map(pair => pair.split(':')).filter(([from, to]) => from !== to && anchors.has(from) && anchors.has(to));

  let active = new Set();
  const theme = new MutationObserver(draw);
  theme.observe(document.documentElement, { attributes: true, attributeFilter: ['data-theme'] });
  new ResizeObserver(draw).observe(element);

  function draw() {
    const width = element.clientWidth;
    const height = element.clientHeight;
    if (width === 0 || height === 0) return;
    const dpr = devicePixelRatio;
    lines.width = Math.round(width * dpr);
    lines.height = Math.round(height * dpr);
    const context = lines.getContext('2d');
    context.scale(dpr, dpr);
    const style = getComputedStyle(element);
    const base = style.getPropertyValue('--fg-2').trim();
    const accent = style.getPropertyValue('--accent').trim();
    const point = id => {
      const card = anchors.get(id);
      return { x: card.offsetLeft, y: card.offsetTop, w: card.offsetWidth, h: card.offsetHeight };
    };

    for (const [from, to] of routes) {
      const a = point(from);
      const b = point(to);
      const ac = [a.x + a.w / 2, a.y + a.h / 2];
      const bc = [b.x + b.w / 2, b.y + b.h / 2];
      const stackedSchedule = isOverview && from === 'scheduler' && matchMedia('(max-width: 560px)').matches;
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

  return batch => {
    if (batch.length > 0) active = new Set(batch.map(entry => route(entry.from, entry.to)));
    draw();
  };
}

const serverParts = {
  monitor: 'Report workflow',
  worker: 'Report worker',
  recipients: 'Recipient records',
  delivery: 'Delivery rule',
};

export function mountCanvas(stage, sources) {
  const overview = stage.querySelector('[data-view="system"]');
  const network = stage.querySelector('[data-server-network]');
  const cards = Object.entries(serverParts).map(([id, label]) => {
    const button = node('button', 'reminder-canvas__node reminder-canvas__entry');
    button.type = 'button';
    button.dataset.openView = id;
    button.dataset.node = id;
    const status = node('span', 'reminder-canvas__state');
    button.append(node('strong', '', label), status);
    network.append(button);
    return [id, status];
  });
  const showOverview = mountWires(overview, groups, true);
  const showServer = mountWires(network, Object.fromEntries(Object.keys(serverParts).map(id => [id, id])));
  const charts = Object.entries(components).filter(([, part]) => part.chart).map(([id, part]) => {
    const room = stage.querySelector(`[data-chart-room="${id}"]`);
    const sourceXML = sources[part.chart].trim();
    const chart = new DOMParser().parseFromString(sourceXML, 'application/xml');
    const strip = node('div', 'reminder-zoom__states');
    strip.setAttribute('aria-label', 'Statechart states');
    const states = Array.from(chart.documentElement.children)
      .filter(state => state.localName === 'state')
      .map(state => {
        const name = state.getAttribute('id');
        const chip = node('span', '', name);
        strip.append(chip);
        return [name, chip];
      });
    const details = node('details', 'reminder-canvas__definition');
    const pre = node('pre', '', '');
    pre.append(node('code', '', sourceXML));
    const events = Object.entries(contracts).filter(([, [from, to]]) => from === id || to === id)
      .map(([event, [, , fields]]) => `${event}(${Object.keys(fields).join(', ')})`);
    details.append(node('summary', '', 'Chart source and message contracts'), node('p', '', events.join(' · ')), pre);
    room.append(strip, details);
    return [id, states];
  });

  let seen = 0;
  let previousState;
  return (state, actors) => {
    const values = {
      ...actors,
      worker: state.job ? `Run #${state.job.run} in progress` : 'Idle',
      recipients: state.sharedStaffRecord ? 'Support Staff linked' : 'Support Staff unlinked',
    };
    for (const [id, status] of cards) status.textContent = values[id];
    for (const [id, states] of charts) {
      for (const [name, chip] of states) {
        if (name === actors[id]) chip.setAttribute('aria-current', 'true');
        else chip.removeAttribute('aria-current');
      }
    }
    if (seen > state.messages.length || state.time < previousState) seen = 0;
    const batch = state.messages.slice(seen);
    seen = state.messages.length;
    previousState = state.time;
    overview.dataset.running = String(actors.monitor === 'running');
    showOverview(batch.filter(entry => groups[entry.from] !== groups[entry.to]));
    showServer(batch.filter(entry => serverParts[entry.from] && serverParts[entry.to]));
  };
}
