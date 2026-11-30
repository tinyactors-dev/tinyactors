import { checkCases, compile, completion, failure, revocation, run, sequences } from './compare.mjs';

const eventLabels = {
  [failure]: 'Worker reports a failure',
  [revocation]: 'Access revoked',
  [completion]: 'Worker checks the retry queue',
};

const stateLabels = {
  preparing: 'First attempt',
  retrying: 'Waiting to retry',
  requested: 'Email requested',
  canceled: 'Export canceled',
};

const views = {
  trace: 'Replay a run',
  cases: 'Browse test cases',
  chart: 'Follow the chart',
};

function node(tag, className, text) {
  const element = document.createElement(tag);
  if (className) element.className = className;
  if (text) element.textContent = text;
  return element;
}

function chartFromSource(source) {
  const chart = new DOMParser().parseFromString(source, 'application/xml').documentElement;
  const graph = node('ol', 'export-property__chart');
  const states = new Map();
  for (const state of chart.children) {
    if (!['state', 'final'].includes(state.localName)) continue;
    const id = state.getAttribute('id');
    const card = node('li', '');
    card.append(node('strong', '', stateLabels[id]));
    for (const transition of state.children) {
      if (transition.localName !== 'transition') continue;
      const event = eventLabels[transition.getAttribute('event')];
      const target = stateLabels[transition.getAttribute('target')];
      const condition = transition.hasAttribute('cond') ? ' (with the fix)' : '';
      card.append(node('span', '', `${event} → ${target}${condition}`));
    }
    graph.append(card);
    states.set(id, card);
  }
  return { graph, states };
}

export async function mount(element) {
  const response = await fetch(new URL('./export.scxml', import.meta.url));
  if (!response.ok) throw new Error('Could not load the export chart');
  const source = await response.text();
  const compiled = compile(source);
  const cases = sequences(4);
  const { graph, states } = chartFromSource(source);

  const panel = node('div', 'export-property');
  panel.innerHTML = `
    <div class="export-property__views" role="group" aria-label="Property test view"></div>
    <div class="export-property__run">
      <button class="ta-btn ta-btn--primary" type="button">Run the property test</button>
      <span>Export with the bug</span>
    </div>
    <details class="export-property__coverage">
      <summary>Where do the 81 cases come from?</summary>
      <p>Each case has four events. At each step, the test tries a failure report, access revocation, or a worker checking the retry queue. Events can repeat.</p>
    </details>
    <progress aria-label="Test cases checked"></progress>
    <p class="export-property__summary" role="status">Checks all 81 sequences of four events.</p>
    <div class="export-property__case-grid" hidden>
      <p>Select a numbered case to see its events below. Each square is one run.</p>
      <div class="export-property__grid" role="group" aria-label="Test cases"></div>
      <p class="export-property__legend"><span>Passed</span><span>Failed</span></p>
    </div>
    <div class="export-property__diagram" hidden>
      <p>Each box is a state of the export. As you step, the highlight shows the state reached after that event.</p>
    </div>
    <p class="export-property__hint">Run the check to see what happened step by step.</p>
    <div class="export-property__inspector" hidden>
      <div class="export-property__steps">
        <button class="ta-btn ta-btn--secondary" type="button">Previous</button>
        <p></p>
        <button class="ta-btn ta-btn--secondary" type="button">Next</button>
      </div>
      <ol class="export-property__timeline" aria-label="Events in this case"></ol>
      <p class="export-property__snapshot" aria-live="polite"></p>
      <button class="export-property__play ta-btn ta-btn--secondary" type="button">Play steps</button>
    </div>
    <details class="export-property__source">
      <summary>Read the statechart definition</summary>
      <p>This XML file defines the states and what moves the export between them. Both runs use it. Applying the fix turns on the rules that cancel the export.</p>
      <pre><code></code></pre>
    </details>
  `;

  const viewButtons = panel.querySelector('.export-property__views');
  const runButton = panel.querySelector('.export-property__run button');
  const rule = panel.querySelector('.export-property__run span');
  const progress = panel.querySelector('progress');
  const summary = panel.querySelector('.export-property__summary');
  const caseGrid = panel.querySelector('.export-property__case-grid');
  const grid = panel.querySelector('.export-property__grid');
  const diagram = panel.querySelector('.export-property__diagram');
  const hint = panel.querySelector('.export-property__hint');
  const inspector = panel.querySelector('.export-property__inspector');
  const [previous, next] = inspector.querySelectorAll('button');
  const position = inspector.querySelector('.export-property__steps p');
  const timeline = inspector.querySelector('ol');
  const snapshot = inspector.querySelector('.export-property__snapshot');
  const play = inspector.querySelector('.export-property__play');
  panel.querySelector('code').textContent = source.trim();
  diagram.append(graph);
  progress.max = cases.length;
  progress.value = 0;

  let view = 'trace';
  let fixed = false;
  let results = [];
  let selection = null;
  let steps = [];
  let step = 0;
  let playback = null;

  function stopPlayback() {
    clearInterval(playback);
    playback = null;
    play.textContent = 'Play steps';
  }

  function playSteps() {
    if (playback !== null) {
      stopPlayback();
      return;
    }
    step = 0;
    showStep();
    play.textContent = 'Pause steps';
    playback = setInterval(() => {
      step++;
      showStep();
      if (step === steps.length - 1) stopPlayback();
    }, 650);
  }

  function showStep() {
    const current = steps[step];
    for (const [id, card] of states) {
      if (id === current?.state) card.setAttribute('aria-current', 'step');
      else card.removeAttribute('aria-current');
    }
    inspector.hidden = !current;
    hint.hidden = Boolean(current);
    if (!current) return;
    const result = results[selection].passed ? 'passed' : 'failed';
    position.textContent = `Case ${selection + 1} ${result} · Step ${step + 1} of ${steps.length}`;
    previous.disabled = step === 0;
    next.disabled = step === steps.length - 1;
    timeline.replaceChildren(...steps.map((entry, index) => {
      const item = node('li', '', entry.event ? eventLabels[entry.event] : 'Export starts');
      if (index === step) item.setAttribute('aria-current', 'step');
      return item;
    }));
    const queue = current.queued ? 'Retry waiting' : 'Queue empty';
    const outbox = current.sent ? 'Email requested' : 'Outbox empty';
    const access = current.hasAccess ? 'Access allowed' : 'Access revoked';
    snapshot.textContent = current.passed
      ? `${access} · ${queue} · ${outbox}`
      : 'Rule broken. The export requested an email after access was revoked.';
    snapshot.dataset.failed = String(!current.passed);
  }

  function showView() {
    for (const button of viewButtons.children) button.setAttribute('aria-pressed', String(button.value === view));
    caseGrid.hidden = view !== 'cases';
    diagram.hidden = view !== 'chart';
    panel.dataset.view = view;
  }

  for (const [key, name] of Object.entries(views)) {
    const button = node('button', '', name);
    button.type = 'button';
    button.value = key;
    button.addEventListener('click', () => { stopPlayback(); view = key; showView(); });
    viewButtons.append(button);
  }

  async function select(index, startAtEnd = false) {
    stopPlayback();
    const selected = results[index];
    const runResults = results;
    const result = await run(compiled, selected.events, fixed, { trace: true });
    if (results !== runResults) return;
    selection = index;
    steps = result.steps;
    step = startAtEnd ? steps.findIndex(entry => !entry.passed) : 0;
    if (step < 0) step = 0;
    for (const [index, button] of Array.from(grid.children).entries()) {
      button.setAttribute('aria-pressed', String(index === selection));
      button.tabIndex = index === selection ? 0 : -1;
    }
    showStep();
  }

  const cells = cases.map((_, index) => {
    const button = node('button', '', String(index + 1));
    button.type = 'button';
    button.disabled = true;
    button.tabIndex = -1;
    button.setAttribute('aria-pressed', 'false');
    button.setAttribute('aria-label', `Case ${index + 1}, not checked`);
    button.addEventListener('click', () => {
      select(index).catch(() => { summary.textContent = 'Could not open this case. Try running the test again.'; });
    });
    grid.append(button);
    return button;
  });

  grid.addEventListener('keydown', (event) => {
    const offset = { ArrowLeft: -1, ArrowRight: 1, ArrowUp: -9, ArrowDown: 9 }[event.key];
    if (!offset) return;
    const target = cells[cells.indexOf(event.target) + offset];
    if (target) {
      event.preventDefault();
      event.target.tabIndex = -1;
      target.tabIndex = 0;
      target.focus();
    }
  });
  previous.addEventListener('click', () => { stopPlayback(); step--; showStep(); });
  next.addEventListener('click', () => { stopPlayback(); step++; showStep(); });
  play.addEventListener('click', playSteps);

  runButton.addEventListener('click', async () => {
    stopPlayback();
    fixed = results.length > 0 && !fixed;
    runButton.disabled = true;
    runButton.textContent = 'Running…';
    rule.textContent = fixed ? 'Export with the fix' : 'Export with the bug';
    selection = null;
    steps = [];
    results = [];
    progress.value = 0;
    summary.textContent = 'Checking each sequence in the browser…';
    showStep();
    for (const [index, cell] of cells.entries()) {
      cell.disabled = true;
      delete cell.dataset.result;
      cell.setAttribute('aria-pressed', 'false');
      cell.setAttribute('aria-label', `Case ${index + 1}, not checked`);
    }
    let passed = 0;
    try {
      for await (const result of checkCases(compiled, cases, fixed)) {
        const index = results.length;
        const holds = result.passed;
        if (holds) passed++;
        results.push(result);
        cells[index].dataset.result = holds ? 'passed' : 'failed';
        cells[index].setAttribute('aria-label', `Case ${index + 1}, ${holds ? 'passed' : 'failed'}`);
        progress.value = index + 1;
        if (index % 9 === 8) await new Promise(resolve => setTimeout(resolve, 45));
      }
      const failed = results.length - passed;
      const familiar = cases.findIndex(
        events => events[0] === failure && events[1] === revocation && events[2] === completion
      );
      const example = failed && results[familiar].passed ? results.findIndex(result => !result.passed) : familiar;
      await select(example, failed > 0 && view === 'cases');
      summary.textContent = `${passed} passed · ${failed} failed`;
      cells.forEach(cell => { cell.disabled = false; });
      runButton.textContent = fixed ? 'Run with the bug' : 'Run with the fix';
      if (view === 'trace' && !matchMedia('(prefers-reduced-motion: reduce)').matches) playSteps();
    } catch {
      results = [];
      summary.textContent = 'The test did not finish. Try again.';
      runButton.textContent = 'Run the property test';
    } finally {
      runButton.disabled = false;
    }
  });

  showStep();
  showView();
  element.prepend(panel);
}
