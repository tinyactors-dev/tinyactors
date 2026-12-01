import { canApply, compile, filename, inputLabels, simulate } from './world.mjs';

const failureScenario = ['upload', 'start', 'fail'];
const timelineLabels = ['Photo submitted', 'Worker starts resizing', 'Resize fails'];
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
        <h3>A tester’s report</h3>
        <blockquote>“My photo upload failed and I couldn’t try again.”</blockquote>
        <div class="upload-world__actions">
          <button class="ta-btn ta-btn--primary" type="button" data-reproduce>Reproduce the failed upload</button>
          <p role="status"></p>
        </div>
        <ol class="upload-world__timeline" aria-label="What happened" hidden></ol>
        <div class="upload-world__check" hidden>
          <h3>Can they try again without refreshing?</h3>
          <button class="ta-btn ta-btn--primary" type="button">Check recovery</button>
          <p role="status" hidden></p>
        </div>
      </div>
      <section class="upload-world__browser" aria-label="Simulated profile settings">
        <div class="upload-world__address"><span aria-hidden="true"></span> your-app.test/settings/profile</div>
        <div class="upload-world__profile">
          <h3>Profile settings</h3>
          <div class="upload-world__portrait">
            <span>No photo yet</span>
            <img width="112" height="112" src="/assets/brand/ant.svg" alt="The uploaded ant avatar" hidden>
          </div>
          <div class="upload-world__file">
            <img width="40" height="40" src="/assets/brand/ant.svg" alt="">
            <div><strong>${filename}</strong><span data-browser-status aria-live="polite"></span></div>
          </div>
          <button class="ta-btn ta-btn--primary" type="button" data-upload>Upload the sample photo</button>
        </div>
      </section>
    </div>
    <details class="upload-world__explore">
      <summary>Explore the simulation</summary>
      <div class="upload-world__details">
        <div class="upload-world__toolbar">
          <p>Simulated time <time></time></p>
          <button class="ta-btn ta-btn--secondary" type="button" data-reset>Start over</button>
        </div>
        <div class="upload-world__inputs"></div>
        <div class="upload-world__pipeline">
          <section class="upload-world__device" aria-label="Message queue">
            <h4>Message queue <span data-count></span></h4>
            <div class="upload-world__job" data-queued></div>
          </section>
          <span class="upload-world__arrow" aria-hidden="true">→</span>
          <section class="upload-world__device" aria-label="Image worker">
            <h4>Image worker</h4>
            <div class="upload-world__job" data-worker></div>
            <p data-worker-status></p>
          </section>
        </div>
        <div class="upload-world__services">
          <section aria-label="Web server">
            <h4>Web server</h4>
            <p data-request></p>
          </section>
          <section aria-label="Database">
            <h4>Database</h4>
            <table>
              <thead><tr><th scope="col">File</th><th scope="col">Status</th></tr></thead>
              <tbody><tr><td data-file></td><td data-photo-status></td></tr></tbody>
            </table>
          </section>
        </div>
        <div class="upload-world__history">
          <h4>Recorded events</h4>
          <ol aria-label="Recorded events"></ol>
          <p></p>
        </div>
      </div>
    </details>
  `;

  const reproduce = panel.querySelector('[data-reproduce]');
  const check = panel.querySelector('.upload-world__check');
  const checkButton = check.querySelector('button');
  const checkResult = check.querySelector('p');
  const status = panel.querySelector('.upload-world__actions p');
  const timeline = panel.querySelector('.upload-world__timeline');
  const explore = panel.querySelector('.upload-world__explore');
  const time = panel.querySelector('time');
  const reset = panel.querySelector('[data-reset]');
  const events = panel.querySelector('.upload-world__history ol');
  const noEvents = panel.querySelector('.upload-world__history p');
  const upload = panel.querySelector('[data-upload]');
  const portrait = panel.querySelector('.upload-world__portrait img');
  const empty = panel.querySelector('.upload-world__portrait span');
  const browserStatus = panel.querySelector('[data-browser-status]');
  const count = panel.querySelector('[data-count]');
  const queue = panel.querySelector('[data-queued]');
  const worker = panel.querySelector('[data-worker]');
  const workerStatus = panel.querySelector('[data-worker-status]');
  const request = panel.querySelector('[data-request]');
  const file = panel.querySelector('[data-file]');
  const photoStatus = panel.querySelector('[data-photo-status]');

  let inputs = [];
  let frames = await simulate(compiled, []);
  let frame = 0;
  let scenario = false;
  let playing = false;

  function show() {
    const { world, time: now } = frames[frame];
    const canUpload = canApply(world, 'upload');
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
    upload.disabled = playing || !canUpload;
    upload.hidden = !canUpload || !explore.open;
    reset.disabled = playing || inputs.length === 0;
    for (const [input, button] of buttons) button.disabled = playing || !canApply(world, input);

    reproduce.textContent = playing ? 'Replaying…' : scenario ? 'Replay the failure' : 'Reproduce the failed upload';
    reproduce.disabled = playing;
    reproduce.classList.toggle('ta-btn--primary', !scenario);
    reproduce.classList.toggle('ta-btn--secondary', scenario);
    check.hidden = !scenario || playing || world.browser !== 'failed';
    timeline.hidden = !scenario;
    timeline.replaceChildren(...timelineLabels.map((label, index) => {
      const row = document.createElement('li');
      row.textContent = label;
      row.dataset.reached = String(frame > index);
      if (frame === index + 1) row.setAttribute('aria-current', 'step');
      return row;
    }));

    events.replaceChildren(...inputs.slice(0, frame).map((input, index) => {
      const row = document.createElement('li');
      row.textContent = `${frames[index + 1].time / 1000} s · ${inputLabels[input]}`;
      return row;
    }));
    noEvents.textContent = frame === 0 ? 'No events yet.' : '';
  }

  async function run(next, replay = false) {
    playing = true;
    show();
    status.textContent = '';
    if (!replay) checkResult.hidden = true;
    try {
      frames = await simulate(compiled, next);
      inputs = next;
      scenario = replay;
      if (replay && !matchMedia('(prefers-reduced-motion: reduce)').matches) {
        for (frame = 1; frame < frames.length - 1; frame++) {
          show();
          await new Promise(resolve => setTimeout(resolve, 750));
        }
      }
      frame = frames.length - 1;
    } catch {
      status.textContent = 'The simulation did not run. Try the action again.';
    } finally {
      playing = false;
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

  reproduce.addEventListener('click', () => run(failureScenario, true));
  checkButton.addEventListener('click', () => {
    const passed = canApply(frames[frame].world, 'upload');
    checkResult.textContent = passed ? 'Passed. The tester can upload again.' : 'Failed. The profile offers no way to upload again.';
    checkResult.dataset.state = passed ? 'ready' : 'failed';
    checkResult.hidden = false;
  });
  explore.addEventListener('toggle', show);
  upload.addEventListener('click', () => run([...inputs, 'upload']));
  reset.addEventListener('click', () => run([]));

  show();
  element.prepend(panel);
}
