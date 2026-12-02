import { compile, simulate } from './outbox.mjs';

const names = { composer: 'Composer', outbox: 'Outbox', inbox: 'Mail handler' };
const descriptions = {
  'mail.send': 'Send requested',
  'outbox.held': 'Held for Undo',
  'mail.undo': 'Undo requested',
  'outbox.restored': 'Returned to draft',
  'mail.deliver': 'Delivery requested',
  'delivery.accepted': 'Message received',
  'delivery.rejected': 'Delivery failed',
  'outbox.rejected': 'Returned to draft',
};
const states = { draft: 'Draft', holding: 'Holding', delivering: 'Delivering', sent: 'Sent' };

function textNode(tag, text) {
  const node = document.createElement(tag);
  node.textContent = text;
  return node;
}

export async function mount(element) {
  const response = await fetch(new URL('./outbox.scxml', import.meta.url));
  if (!response.ok) throw new Error('Could not load the outbox statechart');
  const source = await response.text();
  const compiled = compile(source);
  let world = await simulate(compiled);
  let paused = false;
  let timer;
  let shownMessages = 0;
  let shownState;
  let pending = Promise.resolve();
  let activeView = 'system';
  let zoomAnimation;

  const panel = document.createElement('div');
  panel.className = 'undo-mail';
  panel.innerHTML = `
    <div class="undo-mail__toolbar">
      <nav class="undo-mail__path" aria-label="Canvas location">
        <span data-system-current aria-current="location" tabindex="-1">System</span>
        <button type="button" class="undo-mail__text-button" data-system hidden>System</button>
        <span data-outbox-current tabindex="-1" hidden>Outbox</span>
      </nav>
      <div class="undo-mail__clock" aria-label="Simulation controls">
        <button type="button" class="undo-mail__text-button" data-pause disabled>Pause time</button>
        <button type="button" class="undo-mail__text-button" data-step disabled>+1 s</button>
        <button type="button" class="undo-mail__text-button" data-near hidden>Pause at 1 s left</button>
        <button type="button" class="undo-mail__text-button" data-reset>Reset</button>
      </div>
    </div>
    <div class="undo-mail__layout">
      <div class="undo-mail__stage">
        <div class="undo-mail__map" aria-label="Mail system" data-map>
          <form class="undo-mail__card undo-mail__compose">
            <h3>New message</h3>
            <div class="undo-mail__address"><span>To</span><strong>You</strong></div>
            <label class="undo-mail__subject"><span>Subject</span><input name="subject" required value="Test email"></label>
            <textarea name="body" aria-label="Message body" rows="3">This is a test message.</textarea>
            <footer>
              <button type="submit" class="ta-btn ta-btn--primary" data-send>Send</button>
              <button type="button" class="ta-btn ta-btn--secondary" data-undo hidden>Undo</button>
              <span role="status" tabindex="-1" data-compose-status></span>
            </footer>
          </form>
          <button type="button" class="undo-mail__card undo-mail__outbox" data-open-outbox>
            <strong>Outbox</strong>
            <span data-outbox-status>Empty</span>
            <progress aria-label="Time left to undo" max="1" value="0" hidden></progress>
          </button>
          <section class="undo-mail__card undo-mail__inbox" aria-label="Your test inbox">
            <header><span class="undo-mail__avatar" aria-hidden="true">Y</span><div><h3>Your test inbox</h3><span data-inbox-count>0 messages</span></div></header>
            <p data-empty>No mail yet.</p>
            <article data-letter hidden>
              <span class="undo-mail__sender">You</span>
              <h4 data-letter-subject></h4>
              <p data-letter-body></p>
            </article>
          </section>
        </div>
        <section class="undo-mail__focused" aria-label="Inside the outbox" data-outbox-view hidden>
          <h3>Inside the outbox</h3>
          <div class="undo-mail__states" aria-label="Outbox statechart"></div>
          <div class="undo-mail__focused-actions">
            <p data-focused-status></p>
            <button type="button" class="ta-btn ta-btn--secondary" data-undo hidden>Undo</button>
          </div>
          <details>
            <summary>View the statechart</summary>
            <pre><code data-source></code></pre>
          </details>
        </section>
      </div>
      <section class="undo-mail__messages" aria-label="Messages">
        <h3>Messages</h3>
        <p data-no-events>Send a message to see what the app does.</p>
        <ol aria-label="Message sequence" tabindex="-1"></ol>
      </section>
    </div>
    <section class="undo-mail__check" aria-label="Undo rule">
      <div>
        <h3>Once Undo succeeds, the app must never request delivery for that send</h3>
        <p data-check-status role="status" aria-atomic="true">Undo a send to check this rule.</p>
      </div>
      <button type="button" class="ta-btn ta-btn--secondary" data-check-deadline hidden>Check at deadline</button>
    </section>
  `;
  element.replaceChildren(panel);

  const get = selector => panel.querySelector(selector);
  const compose = get('form');
  const subject = compose.elements.subject;
  const body = compose.elements.body;
  const pause = get('[data-pause]');
  const step = get('[data-step]');
  const near = get('[data-near]');
  const checkButton = get('[data-check-deadline]');
  const checkStatus = get('[data-check-status]');
  const messages = get('.undo-mail__messages ol');
  const outbox = get('[data-open-outbox]');
  const progress = outbox.querySelector('progress');
  const chart = new DOMParser().parseFromString(source, 'application/xml');
  progress.max = Number(chart.querySelector('send[id="undo-window"]').getAttribute('delay').slice(0, -1)) * 1000;
  get('[data-source]').textContent = source.trim();
  const stateChips = Array.from(chart.documentElement.children).filter(state => state.localName === 'state')
    .map(state => {
      const id = state.getAttribute('id');
      const chip = textNode('span', states[id]);
      get('.undo-mail__states').append(chip);
      return [id, chip];
    });

  function show(view) {
    zoomAnimation?.cancel();
    const origin = outbox.getBoundingClientRect();
    activeView = view;
    const inside = view === 'outbox';
    get('[data-map]').hidden = inside;
    get('[data-outbox-view]').hidden = !inside;
    const system = get('[data-system-current]');
    const location = get('[data-outbox-current]');
    system.hidden = inside;
    get('[data-system]').hidden = !inside;
    location.hidden = !inside;
    const current = inside ? location : system;
    (inside ? system : location).removeAttribute('aria-current');
    current.setAttribute('aria-current', 'location');
    current.focus({ preventScroll: true });
    if (inside && !matchMedia('(prefers-reduced-motion: reduce)').matches) {
      const room = get('[data-outbox-view]');
      const target = room.getBoundingClientRect();
      zoomAnimation = room.animate([
        { transformOrigin: 'top left', transform: `translate(${origin.left - target.left}px, ${origin.top - target.top}px) scale(.7)`, opacity: .6 },
        { transformOrigin: 'top left', transform: 'none', opacity: 1 },
      ], { duration: 210, easing: 'ease-out' });
    }
  }

  outbox.addEventListener('click', () => show('outbox'));
  get('[data-system]').addEventListener('click', () => show('system'));
  panel.addEventListener('keydown', event => {
    if (event.key === 'Escape' && activeView === 'outbox') show('system');
  });

  function render(snapshot) {
    const { state, remaining, inbox, messages: events, check } = snapshot;
    const holding = state === 'holding';
    panel.dataset.mailState = state;
    subject.readOnly = state !== 'draft';
    body.readOnly = state !== 'draft';
    get('[data-send]').hidden = state !== 'draft';
    const undoButtons = Array.from(panel.querySelectorAll('[data-undo]'));
    const undoHadFocus = undoButtons.includes(document.activeElement);
    for (const undo of undoButtons) undo.hidden = !holding;
    pause.disabled = !holding;
    pause.textContent = paused ? 'Resume time' : 'Pause time';
    step.disabled = !holding;
    near.hidden = !holding;
    checkButton.hidden = check?.status !== 'waiting';
    const result = check ? {
      waiting: `Undo confirmed for send #${check.attempt}. Check when its timer would have expired.`,
      passed: `Passed. Send #${check.attempt} made zero delivery requests through its original deadline.`,
      failed: `Failed. The outbox requested delivery for send #${check.attempt} even though Undo succeeded.`,
    }[check.status] : 'Undo a send to check this rule.';
    if (checkStatus.textContent !== result) checkStatus.textContent = result;
    checkStatus.dataset.result = check?.status ?? '';
    const seconds = Math.ceil(remaining / 1000);
    const outboxStatus = holding ? `${seconds}s to undo` : { draft: 'Empty', delivering: 'Delivering', sent: 'Delivered' }[state];
    get('[data-outbox-status]').textContent = outboxStatus;
    get('[data-focused-status]').textContent = outboxStatus;
    progress.hidden = !holding;
    progress.value = remaining;
    for (const [id, chip] of stateChips) {
      if (id === state) chip.setAttribute('aria-current', 'true');
      else chip.removeAttribute('aria-current');
    }

    if (shownState !== state) {
      const latest = events.at(-1)?.event;
      get('[data-compose-status]').textContent = state === 'holding' ? 'Waiting in outbox'
        : state === 'sent' ? 'Delivered to your test inbox'
        : latest === 'outbox.restored' ? 'Draft restored' : '';
      shownState = state;
    }
    if (undoHadFocus && state === 'sent') {
      get(activeView === 'system' ? '[data-compose-status]' : '[data-outbox-current]').focus({ preventScroll: true });
    }
    const letter = inbox[0];
    get('[data-inbox-count]').textContent = letter ? '1 message' : '0 messages';
    get('[data-empty]').hidden = Boolean(letter);
    get('[data-letter]').hidden = !letter;
    if (letter) {
      get('[data-letter-subject]').textContent = letter.subject;
      get('[data-letter-body]').textContent = letter.body;
    }

    if (shownMessages > events.length) {
      shownMessages = 0;
      messages.replaceChildren();
    }
    if (shownMessages < events.length) {
      for (const event of events.slice(shownMessages)) {
        const row = document.createElement('li');
        const details = document.createElement('details');
        const summary = document.createElement('summary');
        summary.append(
          textNode('time', `${(event.time / 1000).toFixed(1)}s`),
          textNode('strong', descriptions[event.event]),
          textNode('small', `${names[event.from]} → ${names[event.to]}`
            + (event.data?.attempt ? ` · Send #${event.data.attempt}` : '')),
        );
        details.append(summary, textNode('code', event.event + (event.data ? ` ${JSON.stringify(event.data)}` : '')));
        row.append(details);
        messages.append(row);
      }
      shownMessages = events.length;
      messages.scrollTop = messages.scrollHeight;
    }
    get('[data-no-events]').hidden = events.length > 0;
    clearTimeout(timer);
    if (holding && !paused) timer = setTimeout(() => apply(() => world.advance(100)), 100);
  }

  function apply(action) {
    pending = pending.then(async () => {
      await action();
      render(await world.snapshot());
    }).catch(error => {
      clearTimeout(timer);
      get('[data-compose-status]').textContent = 'The simulation stopped. Use Reset to try again.';
      console.error(error);
    });
    return pending;
  }

  compose.addEventListener('submit', async event => {
    event.preventDefault();
    await apply(() => world.send(subject.value, body.value));
    if (panel.dataset.mailState === 'holding') get('[data-undo]').focus({ preventScroll: true });
  });
  for (const undo of panel.querySelectorAll('[data-undo]')) {
    undo.addEventListener('click', async () => {
      await apply(() => world.undo());
      const target = activeView === 'system' ? subject : get('[data-outbox-current]');
      target.focus({ preventScroll: true });
    });
  }
  pause.addEventListener('click', () => {
    clearTimeout(timer);
    apply(() => { paused = !paused; });
  });
  step.addEventListener('click', () => apply(() => world.advance(1000)));
  near.addEventListener('click', () => {
    clearTimeout(timer);
    apply(async () => {
      paused = true;
      const { remaining } = await world.snapshot();
      await world.advance(Math.max(0, remaining - 1000));
    });
  });
  checkButton.addEventListener('click', async () => {
    await apply(async () => {
      const { check, time } = await world.snapshot();
      if (check?.status === 'waiting') await world.advance(check.deadline - time + 1);
    });
    checkStatus.tabIndex = -1;
    checkStatus.focus({ preventScroll: true });
  });
  get('[data-reset]').addEventListener('click', () => {
    clearTimeout(timer);
    apply(async () => {
      world.close();
      world = await simulate(compiled);
      paused = false;
      compose.reset();
      if (activeView !== 'system') show('system');
    });
  });
  render(await world.snapshot());
}
