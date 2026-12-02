import { components, connections, contracts } from './system.mjs';

function node(tag, className, text) {
  const element = document.createElement(tag);
  element.className = className;
  if (text) element.textContent = text;
  return element;
}

export function mountCanvas(element, sources, onSelect) {
  const surface = node('div', 'reminder-canvas__surface');
  const grid = node('div', 'reminder-canvas__grid');
  const lines = node('canvas', 'reminder-canvas__lines');
  lines.setAttribute('aria-hidden', 'true');
  const caption = node('p', 'reminder-canvas__message');
  const inspector = node('details', 'reminder-canvas__inspector');
  const inspectTitle = node('summary', '', 'Inspect statechart');
  const inspectText = node('p', '', '');
  const source = node('pre', '', '');
  const code = node('code', '', '');
  source.append(code);
  inspector.append(inspectTitle, inspectText, source);
  inspector.hidden = true;

  let current;
  let latest;
  let selected = 'browser';
  const cards = new Map(Object.entries(components).map(([id, part]) => {
    const button = node('button', 'reminder-canvas__card');
    button.type = 'button';
    button.style.gridArea = id;
    button.setAttribute('aria-pressed', String(id === selected));
    const label = node('strong', '', part.label);
    const status = node('span', 'reminder-canvas__state');
    button.append(label, status);
    button.addEventListener('click', () => {
      selected = id;
      for (const [component, card] of cards) card.button.setAttribute('aria-pressed', String(component === id));
      inspector.open = false;
      showInspector();
      onSelect(id);
    });
    grid.append(button);
    return [id, { button, status }];
  }));
  surface.append(lines, grid);
  element.append(surface, caption, inspector);
  new ResizeObserver(draw).observe(surface);

  function showInspector() {
    const part = components[selected];
    inspector.hidden = false;
    if (!current) return;
    inspectTitle.textContent = `Inspect ${part.label}`;
    const events = Object.entries(contracts).filter(([, [from, to]]) => from === selected || to === selected)
      .map(([event, [, , fields]]) => `${event}(${Object.keys(fields).join(', ')})`);
    const state = part.chart ? `Active state: ${current[selected]}. ` : '';
    inspectText.textContent = `${state}Messages: ${events.join(' · ')}`;
    source.hidden = !part.chart;
    code.textContent = part.chart ? sources[part.chart].trim() : '';
  }

  function draw() {
    const bounds = surface.getBoundingClientRect();
    const dpr = devicePixelRatio;
    lines.width = Math.round(bounds.width * dpr);
    lines.height = Math.round(bounds.height * dpr);
    const context = lines.getContext('2d');
    context.scale(dpr, dpr);
    const style = getComputedStyle(surface);
    const base = style.getPropertyValue('--fg-2').trim() || '#8a8074';
    const accent = style.getPropertyValue('--accent').trim() || '#386352';
    const point = id => {
      const box = cards.get(id).button.getBoundingClientRect();
      return { x: box.x - bounds.x, y: box.y - bounds.y, w: box.width, h: box.height };
    };

    for (const [from, to] of connections) {
      const a = point(from);
      const b = point(to);
      const ac = [a.x + a.w / 2, a.y + a.h / 2];
      const bc = [b.x + b.w / 2, b.y + b.h / 2];
      const horizontal = Math.abs(ac[0] - bc[0]) > 12;
      const direction = Math.sign(bc[horizontal ? 0 : 1] - ac[horizontal ? 0 : 1]);
      const active = latest?.from === from && latest?.to === to;
      const reverse = connections.some(([x, y]) => x === to && y === from);
      const offset = reverse ? direction * 8 : 0;
      const start = horizontal ? [ac[0] + direction * a.w / 2, ac[1] + offset] : [ac[0] + offset, ac[1] + direction * a.h / 2];
      const end = horizontal ? [bc[0] - direction * b.w / 2, bc[1] + offset] : [bc[0] + offset, bc[1] - direction * b.h / 2];
      const mid = (start[0] + end[0]) / 2;
      context.globalAlpha = active ? 1 : 0.6;
      context.strokeStyle = active ? accent : base;
      context.lineWidth = active ? 2 : 1.15;
      context.beginPath();
      context.moveTo(...start);
      if (horizontal) context.bezierCurveTo(mid, start[1], mid, end[1], ...end);
      else context.lineTo(...end);
      if (horizontal) {
        context.lineTo(end[0] - direction * 6, end[1] + 4);
        context.moveTo(...end);
        context.lineTo(end[0] - direction * 6, end[1] - 4);
      } else {
        context.lineTo(end[0] + 4, end[1] - direction * 6);
        context.moveTo(...end);
        context.lineTo(end[0] - 4, end[1] - direction * 6);
      }
      context.stroke();
    }
  }

  return function show(state, actors) {
    current = actors;
    latest = state.messages.findLast(entry => entry.from !== entry.to);
    const count = state.notices.shared.length;
    const summaries = {
      browser: state.browser.open ? 'Open' : 'Closed',
      scheduler: actors.scheduler,
      monitor: actors.monitor,
      worker: state.job ? `Run #${state.job.run} in progress` : 'Idle',
      recipients: state.sharedStaffRecord ? 'Support Staff linked' : 'Support Staff unlinked',
      delivery: actors.delivery,
      inbox: `${count} shared ${count === 1 ? 'reminder' : 'reminders'}`,
      property: actors.property,
    };
    for (const [id, card] of cards) card.status.textContent = summaries[id];
    cards.get('property').button.dataset.failed = String(actors.property === 'failed');
    caption.textContent = latest
      ? `${components[latest.from].label} → ${components[latest.to].label} · ${latest.event}`
      : '';
    showInspector();
    draw();
  };
}
