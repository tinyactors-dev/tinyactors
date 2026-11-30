import { compareEvents, compile, completion, failure, revocation } from './compare.mjs';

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
    <div class="export-demo__results" aria-live="polite" aria-atomic="true">
      <section aria-label="Current rules outbox">
        <h3>Current rules</h3>
        <p class="export-demo__result"></p>
        <p class="export-demo__detail"></p>
      </section>
      <section aria-label="New rules outbox">
        <h3>Cancel when access is removed</h3>
        <p class="export-demo__result"></p>
        <p class="export-demo__detail"></p>
      </section>
    </div>
    <p class="export-demo__footnote">Simulation. Email requests appear here.</p>
    <p class="export-demo__error" role="status"></p>
  `;
  const [removeAccess, finishExport, reset] = demo.querySelectorAll('button');
  const events = demo.querySelector('ol');
  const cards = demo.querySelectorAll('.export-demo__results section');
  const error = demo.querySelector('.export-demo__error');
  const buttons = [removeAccess, finishExport, reset];

  function updateControls() {
    removeAccess.disabled = actions.includes(revocation);
    finishExport.disabled = actions.includes(completion);
    reset.disabled = actions.length === 0;
  }

  function show(results) {
    events.replaceChildren(...['Export queued', ...actions.map(action => actionNames[action])].map((name) => {
      const item = document.createElement('li');
      item.textContent = name;
      return item;
    }));
    results.forEach((result, index) => {
      const view = delivery(result);
      cards[index].dataset.outcome = view.kind;
      cards[index].querySelector('.export-demo__result').textContent = view.text;
      cards[index].querySelector('.export-demo__detail').textContent = view.detail;
    });
    updateControls();
  }

  async function play(next, trigger) {
    const keepFocus = document.activeElement === trigger;
    buttons.forEach(button => { button.disabled = true; });
    error.textContent = '';
    try {
      const results = await compareEvents(compiled, [failure, ...next]);
      actions = next;
      show(results);
    } catch {
      error.textContent = 'The export did not run. Try again.';
      updateControls();
    }
    if (keepFocus) (trigger.disabled ? buttons.find(button => !button.disabled) : trigger)?.focus();
  }

  show(await compareEvents(compiled, [failure]));
  removeAccess.addEventListener('click', () => play([...actions, revocation], removeAccess));
  finishExport.addEventListener('click', () => play([...actions, completion], finishExport));
  reset.addEventListener('click', () => play([], reset));
  element.prepend(demo);
}
