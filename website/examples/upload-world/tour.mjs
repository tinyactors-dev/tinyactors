import { canApply, compile, filename, inputLabels, simulate } from './world.mjs';

const guide = [
  { title: 'Send a profile photo', detail: 'Start in Profile settings. Upload the sample photo and watch the resize job appear in the queue.' },
  { title: 'Make the queue wait', detail: 'The server accepted the file. The browser says Processing while the resize job waits in the queue. Advance the clock before letting the worker start.', input: 'wait' },
  { title: 'Five seconds later, it’s still queued', detail: 'The browser is still waiting. You can see exactly why: the same job is sitting in the queue. Let the worker pick it up now.', input: 'start' },
  { title: 'The worker picked up the job', detail: 'The queue is empty because the worker has the file. Finish the resize to see what the browser does next.', input: 'finish' },
  { title: 'The photo is ready', detail: 'Replay the upload with the same five-second wait. You’ll see the same queue, worker, and browser states at the same times.' },
];

const browserLabels = { idle: 'Ready to upload', processing: 'Processing…', ready: 'Photo saved', failed: 'Upload failed' };
const workerLabels = { idle: 'Idle', working: 'Resizing', failed: 'Failed', ready: 'Finished' };

export async function mount(element) {
  const response = await fetch(new URL('./upload.scxml', import.meta.url));
  if (!response.ok) throw new Error('Could not load upload rules');
  const compiled = compile(await response.text());
  const panel = document.createElement('div');
  panel.className = 'upload-world';
  panel.innerHTML = `
    <div class="upload-world__layout">
      <div class="upload-world__simulation">
        <div class="upload-world__toolbar">
          <div class="upload-world__modes" role="group" aria-label="Simulation mode">
            <button type="button" aria-pressed="true">Guided tour</button>
            <button type="button" aria-pressed="false">Free play</button>
          </div>
          <span>Simulated time <time></time></span>
        </div>
        <div class="upload-world__guide">
          <div class="upload-world__story" aria-live="polite">
            <h3></h3>
            <p></p>
          </div>
          <button class="ta-btn ta-btn--primary" type="button" hidden></button>
        </div>
        <div class="upload-world__free" hidden>
          <p>Upload the sample photo, then choose when the worker starts and how the resize ends.</p>
          <div class="upload-world__inputs"></div>
          <button class="upload-world__replay ta-btn ta-btn--secondary" type="button">Replay these events</button>
        </div>
        <div class="upload-world__pipeline">
          <section class="upload-world__device" aria-label="Message queue">
            <h3>Message queue <span data-count></span></h3>
            <div class="upload-world__job" data-queued></div>
          </section>
          <span class="upload-world__arrow" aria-hidden="true">→</span>
          <section class="upload-world__device" aria-label="Image worker">
            <h3>Image worker</h3>
            <div class="upload-world__job" data-worker></div>
            <p data-worker-status></p>
          </section>
        </div>
        <div class="upload-world__utilities">
          <button class="ta-btn ta-btn--secondary" type="button">Start over</button>
          <p role="status"></p>
        </div>
        <details class="upload-world__services">
          <summary>Inspect the server and database</summary>
          <div>
            <section aria-label="Web server">
              <h3>Web server</h3>
              <p data-request></p>
            </section>
            <section aria-label="Database">
              <h3>Database</h3>
              <table>
                <thead><tr><th scope="col">File</th><th scope="col">Status</th></tr></thead>
                <tbody><tr><td data-file></td><td data-photo-status></td></tr></tbody>
              </table>
            </section>
          </div>
        </details>
      </div>
      <section class="upload-world__browser" aria-label="Simulated profile settings">
        <div class="upload-world__address"><span aria-hidden="true"></span> your-app.test/settings/profile</div>
        <div class="upload-world__profile">
          <h3>Profile settings</h3>
          <div class="upload-world__portrait">
            <span>No photo yet</span>
            <img width="112" height="112" src="/assets/images/upload-sample.webp" alt="The uploaded profile photo" hidden>
          </div>
          <div class="upload-world__file">
            <img width="40" height="40" src="/assets/images/upload-sample.webp" alt="">
            <div><strong>photo.jpg</strong><span data-browser-status aria-live="polite"></span></div>
          </div>
          <button class="ta-btn ta-btn--primary" type="button">Upload the sample photo</button>
        </div>
      </section>
    </div>
    <details class="upload-world__history">
      <summary>See the recorded events</summary>
      <ol aria-label="Events in order"></ol>
      <p></p>
    </details>
  `;

  const time = panel.querySelector('time');
  const [guided, freePlay] = panel.querySelectorAll('.upload-world__modes button');
  const guidePanel = panel.querySelector('.upload-world__guide');
  const freePanel = panel.querySelector('.upload-world__free');
  const storyTitle = guidePanel.querySelector('h3');
  const storyText = guidePanel.querySelector('p');
  const guideButton = guidePanel.querySelector('button');
  const replay = panel.querySelector('.upload-world__replay');
  const reset = panel.querySelector('.upload-world__utilities button');
  const status = panel.querySelector('[role="status"]');
  const events = panel.querySelector('.upload-world__history ol');
  const noEvents = panel.querySelector('.upload-world__history p');
  const browser = panel.querySelector('.upload-world__browser');
  const upload = browser.querySelector('button');
  const portrait = browser.querySelector('.upload-world__portrait img');
  const empty = browser.querySelector('.upload-world__portrait span');
  const browserStatus = browser.querySelector('[data-browser-status]');
  const count = panel.querySelector('[data-count]');
  const queue = panel.querySelector('[data-queued]');
  const worker = panel.querySelector('[data-worker]');
  const workerStatus = panel.querySelector('[data-worker-status]');
  const request = panel.querySelector('[data-request]');
  const file = panel.querySelector('[data-file]');
  const photoStatus = panel.querySelector('[data-photo-status]');

  let mode = 'guided';
  let inputs = [];
  let frames = await simulate(compiled, []);
  let frame = 0;
  let busy = false;

  function show() {
    const { world, time: now } = frames[frame];
    const isGuided = mode === 'guided';
    const current = guide[frame];
    time.textContent = `${now / 1000} s`;
    count.textContent = world.queue.length;
    queue.textContent = world.queue[0]?.file ?? 'Empty';
    queue.dataset.hasJob = String(world.queue.length > 0);
    worker.textContent = world.worker === 'idle' ? 'No file' : filename;
    worker.dataset.hasJob = String(world.worker !== 'idle');
    workerStatus.textContent = workerLabels[world.worker];
    workerStatus.dataset.state = world.worker;
    request.textContent = world.request ? `${world.request.method} ${world.request.path} · ${world.request.status} Accepted` : 'No requests yet';
    file.textContent = world.photo?.file ?? '—';
    photoStatus.textContent = world.photo?.status ?? '—';

    browserStatus.textContent = browserLabels[world.browser];
    browserStatus.dataset.state = world.browser;
    portrait.hidden = world.browser !== 'ready';
    empty.hidden = !portrait.hidden;
    upload.disabled = busy || !canApply(world, 'upload');
    upload.hidden = world.browser !== 'idle';

    guided.setAttribute('aria-pressed', String(isGuided));
    freePlay.setAttribute('aria-pressed', String(!isGuided));
    guidePanel.hidden = !isGuided;
    freePanel.hidden = isGuided;
    if (isGuided) {
      storyTitle.textContent = current.title;
      storyText.textContent = current.detail;
      guideButton.textContent = current.input ? inputLabels[current.input] : 'Replay this upload';
      guideButton.hidden = frame === 0;
      guideButton.disabled = busy;
    }

    for (const [input, button] of buttons) button.disabled = busy || !canApply(world, input);
    replay.disabled = busy || inputs.length === 0;
    reset.disabled = busy || inputs.length === 0;
    guided.disabled = busy;
    freePlay.disabled = busy;
    events.replaceChildren(...inputs.slice(0, frame).map((input, index) => {
      const row = document.createElement('li');
      row.textContent = `${frames[index + 1].time / 1000} s · ${inputLabels[input]}`;
      if (frame === index + 1) row.setAttribute('aria-current', 'step');
      return row;
    }));
    noEvents.textContent = frame === 0 ? 'No events yet.' : '';
  }

  async function run(next, { animate = false, nextMode = mode } = {}) {
    busy = true;
    show();
    status.textContent = animate ? 'Replaying the recorded events…' : '';
    try {
      const rendered = await simulate(compiled, next);
      inputs = next;
      frames = rendered;
      mode = nextMode;
      if (animate && !matchMedia('(prefers-reduced-motion: reduce)').matches) {
        for (frame = 0; frame < frames.length - 1; frame++) {
          show();
          await new Promise(resolve => setTimeout(resolve, 650));
        }
      }
      frame = frames.length - 1;
      if (animate) status.textContent = 'Replay complete. Same events, same result.';
    } catch {
      status.textContent = 'The simulation did not run. Try the action again.';
    } finally {
      busy = false;
      show();
    }
  }

  const buttons = new Map();
  for (const input of ['wait', 'start', 'finish', 'fail']) {
    const button = document.createElement('button');
    button.className = 'ta-btn ta-btn--secondary';
    button.type = 'button';
    button.textContent = inputLabels[input];
    button.addEventListener('click', () => run([...inputs, input]));
    buttons.set(input, button);
    panel.querySelector('.upload-world__inputs').append(button);
  }

  guided.addEventListener('click', () => { if (mode !== 'guided') run([], { nextMode: 'guided' }); });
  freePlay.addEventListener('click', () => { if (mode !== 'free') run(inputs, { nextMode: 'free' }); });
  upload.addEventListener('click', async () => {
    await run([...inputs, 'upload']);
    if (mode === 'guided' && !guideButton.hidden) guideButton.focus({ preventScroll: true });
  });
  replay.addEventListener('click', () => run(inputs, { animate: true }));
  reset.addEventListener('click', () => run([]));
  guideButton.addEventListener('click', () => {
    const { input } = guide[frame];
    if (input) run([...inputs, input]);
    else run(inputs, { animate: true });
  });

  show();
  element.prepend(panel);
}
