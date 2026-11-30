import { compile, completion, failure, revocation, run } from './compare.mjs';

const actionNames = {
  [revocation]: 'Jordan loses project access',
  [completion]: 'Customer list finishes processing',
};

function delivery(result) {
  if (result.requests.length) {
    const [request] = result.requests;
    return request.hasAccess
      ? { text: 'Would email Jordan', detail: 'Jordan still had access when the file was ready.', kind: 'sent' }
      : { text: 'Would email Jordan', detail: 'Jordan had already lost access.', kind: 'leak' };
  }
  if (result.outcome === 'canceled') {
    return { text: 'Outbox empty', detail: 'The export was canceled when Jordan lost access.', kind: 'canceled' };
  }
  return { text: 'Outbox empty', detail: 'The customer list is still queued.', kind: 'pending' };
}

export async function mount(element) {
  const response = await fetch(new URL('./export.scxml', import.meta.url));
  if (!response.ok) throw new Error('Could not load the export chart');
  const compiled = compile(await response.text());
  let actions = [];
  let fixed = false;

  const demo = document.createElement('div');
  demo.className = 'export-demo';
  demo.innerHTML = `
    <div class="export-demo__setup">
      <strong>Customer list</strong>
      <span>Queued export for Jordan Lee</span>
    </div>
    <div class="export-demo__controls" aria-label="Choose the order of events" role="group">
      <button class="ta-btn ta-btn--primary" type="button">Remove Jordan’s access</button>
      <button class="ta-btn ta-btn--secondary" type="button">Finish the export</button>
      <button class="ta-btn ta-btn--secondary" type="button">Start over</button>
    </div>
    <ol class="export-demo__events" aria-label="Events in order"></ol>
    <section class="export-demo__outbox" aria-label="Simulated outbox" aria-live="polite" aria-atomic="true">
      <h3></h3>
      <p class="export-demo__result"></p>
      <p class="export-demo__detail"></p>
    </section>
    <button class="export-demo__replay ta-btn ta-btn--primary" type="button" hidden>Replay with the fix</button>
    <p class="export-demo__error" role="status"></p>
  `;
  const [removeAccess, finishExport, reset, replay] = demo.querySelectorAll('button');
  const events = demo.querySelector('ol');
  const outbox = demo.querySelector('.export-demo__outbox');
  const error = demo.querySelector('.export-demo__error');
  const buttons = [removeAccess, finishExport, replay, reset];

  function updateControls() {
    removeAccess.disabled = actions.includes(revocation);
    finishExport.disabled = actions.includes(completion);
    reset.disabled = actions.length === 0;
    replay.disabled = replay.hidden;
  }

  function show(result) {
    events.replaceChildren(...['Export queued', ...actions.map(action => actionNames[action])].map((name) => {
      const item = document.createElement('li');
      item.textContent = name;
      return item;
    }));
    const view = delivery(result);
    outbox.dataset.outcome = view.kind;
    outbox.querySelector('h3').textContent = fixed ? 'Replay with the fix applied' : 'Simulated outbox';
    outbox.querySelector('.export-demo__result').textContent = view.text;
    outbox.querySelector('.export-demo__detail').textContent = view.detail;
    replay.hidden = view.kind !== 'leak';
    updateControls();
  }

  async function play(next, trigger, applyFix = false) {
    const keepFocus = document.activeElement === trigger;
    buttons.forEach(button => { button.disabled = true; });
    error.textContent = '';
    try {
      const result = await run(compiled, [failure, ...next], applyFix);
      actions = next;
      fixed = applyFix;
      show(result);
    } catch {
      error.textContent = 'The export did not run. Try again.';
      updateControls();
    }
    if (keepFocus) (trigger.disabled ? buttons.find(button => !button.disabled) : trigger)?.focus();
  }

  show(await run(compiled, [failure], false));
  removeAccess.addEventListener('click', () => play([...actions, revocation], removeAccess));
  finishExport.addEventListener('click', () => play([...actions, completion], finishExport));
  reset.addEventListener('click', () => play([], reset));
  replay.addEventListener('click', () => play(actions, replay, true));
  element.prepend(demo);
}
