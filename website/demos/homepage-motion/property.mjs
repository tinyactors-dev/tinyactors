import { clamp, controller, ease, node, stage, svg } from './motion.mjs';

const symbols = {
  drop: { shape: 'diamond', label: 'Socket drops' },
  return: { shape: 'circle', label: 'Socket opens' },
  failed: { shape: 'square', label: 'Retry fails' },
};

function glyph(kind) {
  const { shape, label } = symbols[kind];
  const token = node('span', `token token--${shape}`);
  token.setAttribute('role', 'img');
  token.setAttribute('aria-label', label);
  return token;
}

function timedToken({ kind, at }) {
  const token = node('span', 'pt-timed-token');
  token.append(glyph(kind), node('code', '', `${at}s`));
  return token;
}

function mark(path) {
  const icon = svg('svg', { viewBox: '0 0 24 24', 'aria-hidden': 'true' });
  icon.append(svg('path', { d: path }));
  return icon;
}

function testLane(events = []) {
  const row = node('div', 'pt-lane');
  const source = node('div', 'pt-source');
  const rail = node('div', 'pt-rail');
  const packet = node('div', 'pt-packet');
  packet.setAttribute('aria-hidden', 'true');
  rail.append(packet);
  const verdict = node('div', 'pt-verdict');
  verdict.append(mark('M5 12l4 4L19 6'), mark('M7 7l10 10M17 7L7 17'));
  row.append(source, rail, verdict);
  const lane = { row, source, rail, packet, verdict };
  setSequence(lane, events);
  return lane;
}

function setSequence(lane, inputs, packet = inputs) {
  lane.source.replaceChildren(...inputs.map(timedToken));
  lane.packet.replaceChildren(...packet.map(({ kind }) => glyph(kind)));
}

function showVerdict(lane, failure) {
  const result = failure == null ? 'waiting' : failure ? 'failure' : 'pass';
  if (lane.verdict.dataset.result === result) return;
  lane.verdict.dataset.result = result;
  lane.verdict.setAttribute('aria-label', failure == null ? 'Waiting for result' : failure ? 'Rule failed' : 'Rule passed');
  lane.verdict.setAttribute('role', 'img');
}

function sendPacket(lane, progress) {
  const travel = ease(progress);
  const visible = ease(progress / .13) * (1 - ease((progress - .79) / .21));
  lane.rail.style.setProperty('--pt-progress', travel);
  lane.packet.style.opacity = visible;
}

export function propertyScene(host, {
  seconds = 26, recording, rule = 'Give every reconnect 30 seconds', bookmarks = false, explainWindow = false,
} = {}) {
  const { deadline, cases, steps, smallest, failure } = recording;
  const failIndex = cases.findIndex(({ result }) => result.failed);
  if (failIndex < 1 || !steps.length) throw new RangeError('Provide a passing case followed by a shrinkable failure');
  const outcomes = cases.map(({ result }) => result.failed);
  const root = stage(host, 'property', 'Watch a property test check one case, generate more cases, and shrink the first failure.');

  const head = node('div', 'pt-head');
  const chapters = node('ol', 'pt-steps');
  const tabLabels = ['Run one case', 'Generate more', 'Shrink the failure'];
  const chapterStarts = [0, .21, .51];
  const chapterEnds = [.20, .50, 1];
  if (bookmarks) head.classList.add('pt-head--bookmarks');
  const tabs = tabLabels.map((label, index) => {
    const item = node('li');
    chapters.append(item);
    if (!bookmarks) {
      item.textContent = label;
      return item;
    }
    const button = node('button', '', label);
    button.type = 'button';
    button.addEventListener('click', () => {
      const reduced = matchMedia('(prefers-reduced-motion: reduce)').matches;
      root.dispatchEvent(new CustomEvent('motion-seek', {
        bubbles: true,
        detail: { time: seconds * (reduced ? chapterEnds[index] : chapterStarts[index]), play: !reduced },
      }));
    });
    item.append(button);
    return button;
  });
  const title = node('h2', 'pt-rule', rule);
  const legend = node('div', 'pt-key');
  for (const [kind, { label }] of Object.entries(symbols)) {
    const key = node('span');
    key.append(glyph(kind), label);
    legend.append(key);
  }
  head.append(chapters, title, legend);

  const board = node('div', 'pt-board');
  const track = node('div', 'pt-column-heads');
  track.append(node('span', '', 'Events'), node('span', '', 'WebSocket chart'), node('span', '', `Check at ${deadline}s`));
  const lanes = node('div', 'pt-lanes');
  const wires = node('div', 'pt-processor');
  if (explainWindow) wires.append(node('span', 'pt-processor-outcome', 'Went offline'));
  lanes.append(wires);
  const tests = cases.map(({ inputs }) => testLane(inputs));
  const candidate = testLane();
  candidate.row.classList.add('pt-lane--candidate');
  lanes.append(...tests.map(lane => lane.row), candidate.row);
  const status = node('div', 'pt-takeaway');
  const end = deadline + failure.remaining;
  const secondDrop = smallest.at(-1).at;
  if (explainWindow) {
    status.classList.add('pt-takeaway--window');
    status.append(node('p', 'pt-window-setup', `The socket drops again at ${secondDrop}s. If it still hasn’t connected at ${end}s, it can stop trying.`));
    const result = node('dl', 'pt-window-result');
    const expected = node('div', 'pt-window-expected');
    expected.append(node('dt', '', 'Expected at ' + deadline + 's'), node('dd', '', 'Still trying to reconnect'));
    const actual = node('div', 'pt-window-actual');
    actual.append(node('dt', '', 'Actual at ' + deadline + 's'), node('dd', '', `Gave up ${failure.remaining}s early`));
    result.append(expected, actual);
    status.append(result);
  } else if (bookmarks) {
    status.append(
      node('strong', 'pt-failure-gap', `${failure.remaining} seconds early`),
      node('p', '', `The first timer fires at ${deadline}s. The second reconnect has until ${deadline + failure.remaining}s.`),
    );
  } else {
    status.append(node('p', '', `The first timer ends the second reconnect ${failure.remaining}s early.`));
  }
  const timers = node('div', 'pt-timers');
  for (const [label, start, stop] of [
    [explainWindow ? 'Old timer' : 'First timer', smallest[0].at, deadline],
    [explainWindow ? 'New window' : 'Second timer', secondDrop, end],
  ]) {
    const row = node('div', 'pt-timer');
    const rail = node('div', 'pt-timer-rail');
    const bar = node('i');
    bar.style.insetInline = `${100 * start / end}% ${100 * (end - stop) / end}%`;
    rail.append(bar);
    row.append(node('span', '', label), rail, node('code', '', `${stop}s`));
    timers.append(row);
  }
  status.append(timers);
  if (!explainWindow) lanes.append(status);
  board.append(track, lanes);
  if (explainWindow) board.append(status);
  root.append(head, board);

  let activeShrink;
  const firstBatch = .235;
  const generated = cases.length - 1;
  const batchDuration = .25;
  const spacing = batchDuration / generated;
  const batchSlots = cases.length;
  const batchY = index => (index + .5) / batchSlots;
  const shrinkStart = .51;
  const zoomDuration = .04;
  const tryStart = shrinkStart + zoomDuration;
  const stepsDuration = .33;

  return controller(seconds, t => {
    const batch = t >= .21;
    const reducing = t >= shrinkStart;
    const focus = ease((t - shrinkStart) / zoomDuration);
    const progress = (t - tryStart) / stepsDuration * steps.length;
    const trial = progress >= 0 ? steps[Math.floor(progress)] : null;
    const finished = progress >= steps.length;
    const beat = trial ? progress % 1 : 0;
    const chapter = reducing ? 2 : batch ? 1 : 0;
    tabs.forEach((tab, i) => {
      if (i === chapter) tab.setAttribute('aria-current', 'step');
      else tab.removeAttribute('aria-current');
    });

    tests.forEach((lane, i) => {
      const y = i === 0 ? .50 + (batchY(i) - .50) * ease((t - .21) / .032) : batchY(i);
      const start = i === 0 ? .035 : firstBatch + (i - 1) * spacing;
      const duration = i === 0 ? .15 : spacing * .92;
      const runProgress = (t - start) / duration;
      const opacity = (i === 0 ? 1 : ease((t - start + .008) / .022)) * (1 - focus);
      lane.row.style.setProperty('--pt-y', `${y * 100}%`);
      lane.row.style.opacity = opacity;
      lane.row.hidden = opacity === 0;
      lane.row.toggleAttribute('data-failure', runProgress >= .94 && outcomes[i]);
      showVerdict(lane, runProgress >= .94 ? outcomes[i] : null);
      sendPacket(lane, clamp(runProgress));
    });

    candidate.row.hidden = !reducing;
    if (!reducing) {
      board.removeAttribute('data-focused');
      board.removeAttribute('data-window-result');
      status.hidden = true;
      return;
    }
    candidate.row.style.setProperty('--pt-y', `${(batchY(failIndex) + (.5 - batchY(failIndex)) * focus) * 100}%`);
    candidate.row.style.opacity = focus;
    board.setAttribute('data-focused', '');
    status.hidden = !finished;
    if (explainWindow) board.toggleAttribute('data-window-result', finished);
    const key = finished ? 'done' : trial ? Math.floor(progress) : 'zoom';
    if (key !== activeShrink) {
      activeShrink = key;
      setSequence(candidate, finished ? smallest : trial?.inputs ?? cases[failIndex].inputs, trial?.candidate);
    }
    if (!trial) {
      candidate.row.setAttribute('data-failure', '');
      showVerdict(candidate, true);
      sendPacket(candidate, 0);
      return;
    }

    const removal = ease((beat - .13) / .22);
    const restore = trial.keep ? 0 : ease((beat - .74) / .24);
    const displacement = removal * (1 - restore);
    for (const [i, token] of [...candidate.source.children].entries()) {
      if (i === trial.index) {
        token.toggleAttribute('data-try', beat < .35);
        token.style.transform = `translateY(${displacement * 2.8}em) scale(${1 - displacement * .16})`;
        token.style.opacity = 1 - displacement * (trial.keep ? .94 : .62);
      } else {
        token.style.setProperty('--pt-shift', i > trial.index ? -displacement : 0);
      }
    }
    const testProgress = clamp((beat - .24) / .33);
    sendPacket(candidate, testProgress);
    const failure = beat < .15 || restore > .8 ? true : beat > .57 ? trial.keep : null;
    candidate.row.toggleAttribute('data-failure', failure === true);
    showVerdict(candidate, failure);
  });
}
