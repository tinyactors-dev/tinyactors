import { compile, completion, failure, revocation, run } from './compare.mjs';

const actionNames = {
  [failure]: 'First attempt fails',
  [revocation]: 'Requester loses project access',
  [completion]: 'Worker checks for a retry',
};

function delivery(result) {
  if (result.requests.length) {
    const [request] = result.requests;
    return request.hasAccess
      ? { text: 'Would email the file', detail: 'The requester still had access when the file was ready.', kind: 'sent' }
      : { text: 'Would email the file', detail: 'The requester had already lost access.', kind: 'leak' };
  }
  if (result.outcome === 'canceled') {
    return { text: 'Outbox empty', detail: 'Removing access canceled the export.', kind: 'canceled' };
  }
  return { text: 'Outbox empty', detail: '', kind: 'pending' };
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
      <span></span>
    </div>
    <div class="export-demo__controls" aria-label="Choose the order of events" role="group">
      <button class="ta-btn ta-btn--primary" type="button">Fail the first attempt</button>
      <button class="ta-btn ta-btn--secondary" type="button">Revoke access</button>
      <button class="ta-btn ta-btn--secondary" type="button">Run queued retry</button>
      <button class="ta-btn ta-btn--secondary" type="button">Start over</button>
    </div>
    <section class="export-demo__queue" aria-label="Retry queue" aria-live="polite" aria-atomic="true">
      <h3>Retry queue <span></span></h3>
      <p></p>
    </section>
    <ol class="export-demo__events" aria-label="Events in order"></ol>
    <section class="export-demo__outbox" aria-label="Simulated outbox" aria-live="polite" aria-atomic="true">
      <h3></h3>
      <p class="export-demo__result"></p>
      <p class="export-demo__detail"></p>
    </section>
    <button class="export-demo__replay ta-btn ta-btn--primary" type="button" hidden>Replay with the fix</button>
    <p class="export-demo__error" role="status"></p>
  `;
  const [fail, removeAccess, runRetry, reset, replay] = demo.querySelectorAll('button');
  const access = demo.querySelector('.export-demo__setup span');
  const events = demo.querySelector('ol');
  const queue = demo.querySelector('.export-demo__queue');
  const outbox = demo.querySelector('.export-demo__outbox');
  const error = demo.querySelector('.export-demo__error');
  const buttons = [fail, removeAccess, runRetry, replay, reset];
  let result;

  function updateControls() {
    fail.disabled = actions.includes(failure);
    removeAccess.disabled = actions.includes(revocation);
    runRetry.disabled = result.queue.length === 0;
    reset.disabled = actions.length === 0;
    replay.disabled = replay.hidden;
  }

  function show() {
    access.textContent = result.hasAccess ? 'Requester has project access' : 'Requester’s access was revoked';
    events.replaceChildren(...['First attempt starts', ...actions.map(action => actionNames[action])].map((name) => {
      const item = document.createElement('li');
      item.textContent = name;
      return item;
    }));
    const [retry] = result.queue;
    queue.dataset.queued = String(Boolean(retry));
    queue.querySelector('h3 span').textContent = retry ? '1 job' : '0 jobs';
    queue.querySelector('p').textContent = retry ? `${retry.name} · Attempt ${retry.attempt}` : 'No jobs waiting';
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
      result = await run(compiled, next, applyFix);
      actions = next;
      fixed = applyFix;
      show();
    } catch {
      error.textContent = 'The export did not run. Try again.';
      updateControls();
    }
    if (keepFocus) (trigger.disabled ? buttons.find(button => !button.disabled) : trigger)?.focus();
  }

  result = await run(compiled, [], false);
  show();
  fail.addEventListener('click', () => play([...actions, failure], fail));
  removeAccess.addEventListener('click', () => play([...actions, revocation], removeAccess));
  runRetry.addEventListener('click', () => play([...actions, completion], runRetry));
  reset.addEventListener('click', () => play([], reset));
  replay.addEventListener('click', () => play(actions, replay, true));
  element.prepend(demo);
}
