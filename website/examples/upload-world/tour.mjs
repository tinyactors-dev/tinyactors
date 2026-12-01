import { canApply, compile, filename, inputLabels, simulate } from './world.mjs';

const guide = [
  { title: 'Start in the browser', detail: 'Send a photo to the server.', button: 'Upload a photo', cards: ['browser'], input: 'upload' },
  { title: 'The server receives the photo', detail: 'It saves a record so the app can tell whether the photo is ready.', button: 'See the saved record', cards: ['request'], action: 'look' },
  { title: 'The database records the upload', detail: 'The photo still needs resizing. The server left a job in the message queue.', button: 'See the queued job', cards: ['photo'], action: 'look' },
  { title: 'The resize job is waiting', detail: 'The queue holds the job until a worker picks it up.', button: 'Give the job to the worker', cards: ['queue'], input: 'start' },
  { title: 'The job moves to the worker', detail: 'The worker took the job out of the queue and is resizing the photo now.', button: 'Make the resize fail', cards: ['queue', 'worker'], handoff: true, input: 'fail' },
  { title: 'The browser is still waiting', detail: 'The worker failed. The browser never heard about it, so it still says Processing.', button: 'Retry once and replay', cards: ['worker', 'browser'], action: 'retry' },
  { title: 'The same failure now queues a retry', detail: 'The upload and failure happened in the same order. The new rule put the job back in the queue.', button: 'Give the retry to the worker', cards: ['queue'], input: 'start' },
  { title: 'The worker tries again', detail: 'The queue handed over the job for attempt two.', button: 'Finish the resize', cards: ['queue', 'worker'], handoff: true, input: 'finish' },
  { title: 'The photo appears', detail: 'You could see where the upload got stuck and replay it with one rule changed.', button: 'Try free play', cards: ['browser'], action: 'free' },
];

const browserLabels = { idle: 'Ready to upload', processing: 'Processing…', ready: 'Photo ready', failed: 'Upload failed' };
const workerLabels = { idle: 'Waiting for work', working: 'Resizing photo', failed: 'Resize failed', ready: 'Resize finished' };
const photoLabels = { processing: 'processing', ready: 'ready', failed: 'failed' };

export async function mount(element) {
  const response = await fetch(new URL('./upload.scxml', import.meta.url));
  if (!response.ok) throw new Error('Could not load upload rules');
  const source = await response.text();
  const compiled = compile(source);
  const panel = document.createElement('div');
  panel.className = 'upload-world';
  panel.innerHTML = `
    <div class="upload-world__layout">
      <div class="upload-world__map" aria-label="State of the simulated app and services">
        <section class="upload-world__service upload-world__browser" data-service="browser" aria-label="Browser session">
          <h3>Browser session</h3>
          <div class="upload-world__screen">
            <div class="upload-world__address">your-app.test/profile</div>
            <div class="upload-world__profile">
              <span class="upload-world__avatar" aria-hidden="true"></span>
              <div><strong>Profile photo</strong><span data-value></span></div>
            </div>
          </div>
        </section>
        <span class="upload-world__wire upload-world__wire--request" aria-hidden="true">→</span>
        <section class="upload-world__service upload-world__server" data-service="request" aria-label="Web server">
          <h3>Web server</h3>
          <span data-value></span><small data-detail></small>
        </section>
        <span class="upload-world__wire upload-world__wire--database" aria-hidden="true">→</span>
        <section class="upload-world__service upload-world__database" data-service="photo" aria-label="Database">
          <h3>Database</h3>
          <span data-value></span><small data-detail></small>
        </section>
        <span class="upload-world__wire upload-world__wire--queue" aria-hidden="true">↓</span>
        <section class="upload-world__service upload-world__queue" data-service="queue" aria-label="Message queue">
          <h3>Message queue <span data-count></span></h3>
          <span data-value></span><small data-detail></small>
        </section>
        <span class="upload-world__wire upload-world__wire--worker" aria-hidden="true">→</span>
        <span class="upload-world__handoff" aria-hidden="true" hidden>→</span>
        <section class="upload-world__service upload-world__worker" data-service="worker" aria-label="Image worker">
          <h3>Image worker</h3>
          <span data-value></span><small data-detail></small>
        </section>
      </div>
      <div class="upload-world__controls">
        <div class="upload-world__modes" role="group" aria-label="Simulation mode">
          <button type="button" aria-pressed="true">Guided tour</button>
          <button type="button" aria-pressed="false">Free play</button>
        </div>
        <div class="upload-world__guide">
          <p class="upload-world__position"></p>
          <div class="upload-world__story" aria-live="polite">
            <h3></h3>
            <p></p>
          </div>
          <button class="ta-btn ta-btn--primary" type="button"></button>
        </div>
        <div class="upload-world__free" hidden>
          <p>Simulated time <time>0 s</time></p>
          <div class="upload-world__rule">
            <label><input type="checkbox"> Retry a failed resize once</label>
          </div>
          <p>Set the retry rule before uploading. Then choose an event or advance the clock.</p>
          <div class="upload-world__inputs"></div>
          <button class="upload-world__replay ta-btn ta-btn--secondary" type="button">Replay these events</button>
        </div>
        <div class="upload-world__utilities">
          <button class="ta-btn ta-btn--secondary" type="button">Start over</button>
          <p role="status"></p>
        </div>
      </div>
    </div>
    <details class="upload-world__history">
      <summary>See the events</summary>
      <ol aria-label="Events in order"></ol>
      <p></p>
    </details>
  `;

  const time = panel.querySelector('time');
  const services = new Map(Array.from(panel.querySelectorAll('[data-service]'), card => [card.dataset.service, card]));
  const handoff = panel.querySelector('.upload-world__handoff');
  const [guided, freePlay] = panel.querySelectorAll('.upload-world__modes button');
  const guidePanel = panel.querySelector('.upload-world__guide');
  const freePanel = panel.querySelector('.upload-world__free');
  const stepCount = panel.querySelector('.upload-world__position');
  const storyTitle = guidePanel.querySelector('h3');
  const storyText = guidePanel.querySelector('.upload-world__story p');
  const guideButton = guidePanel.querySelector('button');
  const checkbox = freePanel.querySelector('input');
  const replay = panel.querySelector('.upload-world__replay');
  const reset = panel.querySelector('.upload-world__utilities button');
  const status = panel.querySelector('[role="status"]');
  const events = panel.querySelector('.upload-world__history ol');
  const noEvents = panel.querySelector('.upload-world__history p');

  let mode = 'guided';
  let inputs = [];
  let retryOnce = false;
  let step = 0;
  let frames = await simulate(compiled, [], false);
  let frame = 0;
  let busy = false;

  function service(name, value, detail, state) {
    const card = services.get(name);
    card.querySelector('[data-value]').textContent = value;
    const line = card.querySelector('[data-detail]');
    if (line) line.textContent = detail;
    card.dataset.state = state;
  }

  function show() {
    const { world, time: now } = frames[frame];
    time.textContent = `${now / 1000} s`;
    service('browser', browserLabels[world.browser], '', world.browser);
    service('request', world.request ? `${world.request.method} ${world.request.path}` : 'No requests yet', world.request ? '202 · Upload accepted' : '', '');
    service('photo', world.photo ? world.photo.file : 'No photo record', world.photo ? `status: ${photoLabels[world.photo.status]}` : '', world.photo?.status ?? '');
    const [job] = world.queue;
    service('queue', job ? `Resize ${job.file}` : 'No jobs waiting', job ? `Attempt ${job.attempt}` : '', job ? 'processing' : '');
    services.get('queue').querySelector('[data-count]').textContent = world.queue.length;
    service('worker', workerLabels[world.worker.status], world.worker.attempt ? `${filename} · Attempt ${world.worker.attempt}` : '', world.worker.status);

    const isGuided = mode === 'guided';
    const current = guide[step];
    panel.dataset.mode = mode;
    for (const [name, card] of services) {
      const position = current.cards.indexOf(name);
      card.hidden = isGuided && position === -1;
      card.style.order = isGuided ? 2 * position : '';
    }
    handoff.hidden = !isGuided || !current.handoff;
    guided.setAttribute('aria-pressed', String(isGuided));
    freePlay.setAttribute('aria-pressed', String(!isGuided));
    guidePanel.hidden = !isGuided;
    freePanel.hidden = isGuided;
    stepCount.textContent = `Step ${step + 1} of ${guide.length}`;
    storyTitle.textContent = current.title;
    storyText.textContent = current.detail;
    guideButton.textContent = current.button;
    checkbox.checked = retryOnce;
    checkbox.disabled = busy || world.request !== null;
    for (const [input, button] of buttons) button.disabled = busy || !canApply(world, input);
    guideButton.disabled = busy;
    replay.disabled = busy || inputs.length === 0;
    reset.disabled = busy || inputs.length === 0;
    guided.disabled = busy;
    freePlay.disabled = busy;

    events.replaceChildren(...inputs.map((input, index) => {
      const row = document.createElement('li');
      row.textContent = `${frames[index + 1].time / 1000} s · ${inputLabels[input]}`;
      if (frame === index + 1) row.setAttribute('aria-current', 'step');
      return row;
    }));
    noEvents.textContent = inputs.length === 0 ? 'The simulation starts with no events.' : '';
  }

  async function run(next, retry, nextStep, { animate = false, nextMode = mode, message = '' } = {}) {
    busy = true;
    show();
    status.textContent = animate ? 'Replaying the recorded events.' : '';
    try {
      const rendered = await simulate(compiled, next, retry);
      inputs = next;
      frames = rendered;
      retryOnce = retry;
      mode = nextMode;
      if (animate && !matchMedia('(prefers-reduced-motion: reduce)').matches) {
        for (frame = 0; frame < frames.length - 1; frame++) {
          show();
          await new Promise(resolve => setTimeout(resolve, 420));
        }
      }
      frame = frames.length - 1;
      step = nextStep;
      status.textContent = message;
    } catch {
      status.textContent = 'The simulation did not run. Try the action again.';
    } finally {
      busy = false;
      show();
    }
  }

  const buttons = new Map();
  for (const [input, label] of Object.entries(inputLabels)) {
    const button = document.createElement('button');
    button.className = 'ta-btn ta-btn--secondary';
    button.type = 'button';
    button.textContent = label;
    button.addEventListener('click', () => run([...inputs, input], retryOnce, 0));
    buttons.set(input, button);
    panel.querySelector('.upload-world__inputs').append(button);
  }

  function changeMode(nextMode) {
    if (nextMode !== mode) run([], false, 0, { nextMode });
  }

  guided.addEventListener('click', () => changeMode('guided'));
  freePlay.addEventListener('click', () => changeMode('free'));
  checkbox.addEventListener('change', () => { retryOnce = checkbox.checked; });
  replay.addEventListener('click', () => run(inputs, retryOnce, 0, { animate: true, message: 'Replay complete. Same events, same result.' }));
  reset.addEventListener('click', () => run([], mode === 'free' && retryOnce, 0));
  guideButton.addEventListener('click', () => {
    const current = guide[step];
    if (current.input) run([...inputs, current.input], retryOnce, step + 1);
    else if (current.action === 'look') { step++; show(); }
    else if (current.action === 'retry') run(inputs, true, step + 1);
    else changeMode('free');
  });

  show();
  element.prepend(panel);
}
