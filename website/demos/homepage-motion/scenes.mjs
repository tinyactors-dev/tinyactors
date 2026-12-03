import { liveChart } from '/assets/components/live-chart.mjs';
export { capacityScene } from './capacity.mjs';
export { propertyScene } from './property.mjs';

import { clamp, controller, ease, node, stage, svg } from './motion.mjs';

function socketDiagram() {
  const view = svg('svg', {
    class: 'motion__socket-diagram',
    viewBox: '0 0 300 80',
    role: 'img',
    'aria-label': 'WebSocket between the editor and server',
  });
  const circuit = svg('path', {
    class: 'motion__socket-circuit',
    d: 'M53 40h194',
  });
  const gap = svg('path', {
    class: 'motion__socket-gap',
    d: 'M53 40h83m28 0h83m-101-5 8 10m0-10-8 10',
  });
  const terminal = svg('path', {
    class: 'motion__socket-endpoint',
    d: 'M14 25h39v30H14Zm7 9 5 5-5 5m10 0h8',
  });
  const server = svg('path', {
    class: 'motion__socket-endpoint',
    d: 'M247 25h39v13h-39Zm0 17h39v13h-39Zm7-11h1m-1 17h1m13-17h11m-11 17h11',
  });
  const signal = svg('path', {
    class: 'motion__socket-signal',
    d: 'M262 21q4-5 9 0m-13-5q8-8 17 0',
  });
  const packets = [0, 1, 2].map(() => svg('circle', {
    class: 'motion__socket-packet',
    cy: 40,
    r: 4.5,
  }));
  view.append(circuit, gap, terminal, server, signal, ...packets);
  return { view, signal, packets };
}

/** The statechart and the editor's network activity use the same host trace. */
export function reconnectScene(host, {
  seconds = 15, trace, chartText, draft = 'Find where uploads are queued.', editor = 'Prompt editor',
} = {}) {
  const root = stage(host, 'reconnect', 'A WebSocket drops and retries while the editor keeps its draft. The chart follows the active state.');
  const pairing = node('div', 'motion__pairing');
  const workspace = node('div', 'motion__editor-workspace');
  const editorCard = node('div', 'motion__editor');
  const editorBar = node('div', 'motion__editor-head', editor);
  const editorDraft = node('div', 'motion__draft');
  editorDraft.append(node('span', 'motion__prompt-mark', '›'), node('span', '', draft));
  const status = node('div', 'motion__status');
  const indicator = node('i');
  const label = node('strong');
  status.append(indicator, label);
  editorCard.append(editorBar, editorDraft, status);
  const socket = node('div', 'motion__socket');
  socket.append(node('span', 'motion__panel-label', 'WebSocket'));
  const { view, signal, packets } = socketDiagram();
  socket.append(view);
  workspace.append(editorCard, socket);

  const chartCard = node('div', 'motion__chart');
  const header = node('div', 'motion__chart-header');
  const event = node('code');
  header.append(node('span', 'motion__panel-label', 'WebSocket statechart'), event);
  const chartFrame = node('div', 'motion__chart-frame');
  chartCard.append(header, chartFrame);
  const chart = liveChart(chartText, chartFrame);
  pairing.append(workspace, chartCard);
  root.append(pairing);

  const reducedMotion = matchMedia('(prefers-reduced-motion: reduce)');
  let currentIndex = -1;
  return controller(seconds, progress => {
    const index = Math.max(0, trace.findLastIndex(entry => progress >= entry.fraction));
    const frame = trace[index];
    const elapsed = (progress - frame.fraction) * seconds;
    const online = frame.state === 'online';
    const dialing = frame.state?.recovering === 'dialing';
    const drop = frame.event === 'socket.closed';
    const failure = frame.event === 'socket.failed';
    const impact = (drop || failure) && elapsed < .78;
    if (impact !== root.hasAttribute('data-impact')) root.toggleAttribute('data-impact', impact);
    const statusText = impact ? (drop ? 'Connection lost' : 'Attempt failed') : frame.status;
    if (label.textContent !== statusText) label.textContent = statusText;
    if (index !== currentIndex) {
      root.dataset.connection = online ? 'online' : dialing ? 'dialing' : 'broken';
      event.textContent = frame.event ?? '';
      // Feed the actual preceding state before a seek so the chart highlights the right edge.
      if (index !== currentIndex + 1) {
        chart.restart();
        if (index > 0) chart.show(trace[index - 1].state);
      }
      chart.show(frame.state, frame.event ? [frame.event] : []);
      currentIndex = index;
    }

    const moving = !reducedMotion.matches && progress < 1;
    const shock = drop && moving && elapsed < .43
      ? Math.sin(elapsed * 47) * 7 * (1 - ease(elapsed / .43))
      : 0;
    editorCard.style.setProperty('--reconnect-shock', `${shock}px`);
    for (const [packetIndex, packet] of packets.entries()) {
      // A retry sends a single probe. Established traffic flows both ways.
      const distance = online ? ((elapsed / 1.15) + packetIndex / packets.length) % 1 : ease(elapsed / .85);
      const position = online && packetIndex === 1 ? 1 - distance : distance;
      const visible = moving && (online || (dialing && packetIndex === 0 && elapsed < .98));
      packet.setAttribute('cx', String(59 + 182 * position));
      packet.setAttribute('opacity', visible ? String(Math.min(1, distance * 10, (1 - distance) * 10)) : '0');
    }
    const restored = frame.event === 'socket.opened';
    signal.style.opacity = String(restored && elapsed < .65 ? .55 + .45 * (1 - clamp(elapsed / .65)) : .55);
  });
}

/** Mount the Anthill itself as a passive media component after capturing Follow Ant. */
export function antScene(host, {
  src, poster, label = 'Follow a foraging ant and see its statechart change alongside it',
  loop = false, aspect = '16 / 9', manual = false,
} = {}) {
  const root = stage(host, 'ant', label);
  if (!src) throw new TypeError('An Anthill recording is required');
  const video = node('video', 'motion__ant-video');
  video.src = src;
  if (poster) video.poster = poster;
  video.preload = 'metadata';
  video.muted = true;
  video.playsInline = true;
  video.loop = loop;
  video.style.aspectRatio = aspect;
  root.append(video);
  if (manual) return () => video.pause();
  const preference = matchMedia('(prefers-reduced-motion: reduce)');
  let visible = false;
  function sync() {
    if (visible && !preference.matches) video.play().catch(() => {});
    else video.pause();
  }
  const observer = new IntersectionObserver(([entry]) => { visible = entry.isIntersecting; sync(); }, { threshold: .35 });
  observer.observe(video);
  preference.addEventListener('change', sync);
  return () => { observer.disconnect(); preference.removeEventListener('change', sync); video.pause(); };
}

export function playInView(host, player, { loop = false } = {}) {
  const preference = matchMedia('(prefers-reduced-motion: reduce)');
  let frame = 0, start = null, visible = false, ended = false;
  function stop() { cancelAnimationFrame(frame); frame = 0; start = null; }
  function tick(now) {
    start ??= now;
    const elapsed = (now - start) / 1000;
    player.render(loop ? elapsed % player.seconds : elapsed);
    if (loop || elapsed < player.seconds) frame = requestAnimationFrame(tick);
    else { ended = true; frame = 0; }
  }
  function sync() {
    stop();
    if (preference.matches) player.render(player.seconds);
    else if (visible && (!ended || loop)) frame = requestAnimationFrame(tick);
  }
  preference.addEventListener('change', sync);
  const observer = new IntersectionObserver(([entry]) => { visible = entry.isIntersecting; sync(); }, { threshold: .35 });
  observer.observe(host);
  sync();
  return () => { stop(); observer.disconnect(); preference.removeEventListener('change', sync); };
}
