import { compile, filename, inputLabels, simulate } from './world.mjs';

const start = ['upload', 'start'];
const report = [...start, 'disconnect', 'finish', 'reconnect'];
const connectedRun = [...start, 'stay', 'finish', 'stay'];
const browserLabels = { processing: 'Processing…', ready: 'Photo saved' };

function explanation(world) {
  if (world.worker === 'working') {
    return world.connected
      ? 'Decide what happens to the browser’s connection before the resize finishes.'
      : 'The browser is offline. The server can still finish the resize and save the photo.';
  }
  if (!world.connected) return 'The photo is saved. The browser missed the update while it was offline.';
  if (world.browser === 'processing') return 'The browser reconnected. It’s still showing the last status it received.';
  if (!world.update.delivered) return 'Refreshing reads the saved photo. That’s why it appeared for the tester.';
  return 'The browser received the update as soon as the photo was saved.';
}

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
        <blockquote>“My photo only showed up after I refreshed.”</blockquote>
        <div class="upload-world__opening">
          <p>Is the photo still resizing, or is the app showing an old status?</p>
          <button class="ta-btn ta-btn--primary" type="button" data-intro>Investigate in the simulator</button>
        </div>
        <div class="upload-world__experiment" hidden>
          <div class="upload-world__signals" aria-label="What happened on the server">
            <section aria-label="Saved photo">
              <h4>Saved photo</h4>
              <p data-saved></p>
            </section>
            <section aria-label="Update to the browser">
              <h4>Update to the browser</h4>
              <p data-delivery></p>
            </section>
          </div>
          <p class="upload-world__explanation" aria-live="polite"></p>
          <div class="upload-world__actions">
            <button class="ta-btn ta-btn--primary" type="button" data-next></button>
            <button class="ta-btn ta-btn--secondary" type="button" data-alternate hidden></button>
            <button class="ta-btn ta-btn--secondary" type="button" data-replay hidden>Replay this run</button>
          </div>
        </div>
        <p class="upload-world__status" role="status"></p>
      </div>
      <section class="upload-world__browser" aria-label="Simulated profile settings">
        <div class="upload-world__address"><span>your-app.test/settings/profile</span><strong data-connection hidden></strong></div>
        <div class="upload-world__profile">
          <h3>Profile settings</h3>
          <div class="upload-world__portrait">
            <span>No photo yet</span>
            <img width="112" height="112" src="/assets/brand/ant.svg" alt="The saved ant avatar" hidden>
          </div>
          <div class="upload-world__file">
            <img width="40" height="40" src="/assets/brand/ant.svg" alt="">
            <div><strong>${filename}</strong><span data-browser-status aria-live="polite"></span></div>
          </div>
        </div>
      </section>
    </div>
    <details class="upload-world__explore" hidden>
      <summary>Inspect the recorded events</summary>
      <div class="upload-world__details">
        <p>Simulated time <time></time></p>
        <ol aria-label="Recorded events"></ol>
      </div>
    </details>
  `;

  const intro = panel.querySelector('[data-intro]');
  const opening = panel.querySelector('.upload-world__opening');
  const experiment = panel.querySelector('.upload-world__experiment');
  const explore = panel.querySelector('.upload-world__explore');
  const next = panel.querySelector('[data-next]');
  const alternate = panel.querySelector('[data-alternate]');
  const replay = panel.querySelector('[data-replay]');
  const status = panel.querySelector('[role="status"]');
  const time = panel.querySelector('time');
  const events = explore.querySelector('ol');
  const portrait = panel.querySelector('.upload-world__portrait img');
  const empty = panel.querySelector('.upload-world__portrait span');
  const browserStatus = panel.querySelector('[data-browser-status]');
  const connection = panel.querySelector('[data-connection]');
  const saved = panel.querySelector('[data-saved]');
  const delivery = panel.querySelector('[data-delivery]');
  const description = panel.querySelector('.upload-world__explanation');

  let inputs = report;
  let frames = await simulate(compiled, inputs);
  let frame = inputs.length;
  let investigating = false;
  let busy = false;

  function show() {
    const { world, time: now } = frames[frame];
    const working = world.worker === 'working';
    const finished = !working && world.connected;
    const missed = world.update?.delivered === false;
    browserStatus.textContent = browserLabels[world.browser];
    browserStatus.dataset.state = world.browser;
    portrait.hidden = world.browser !== 'ready';
    empty.hidden = !portrait.hidden;
    connection.hidden = !investigating;
    connection.textContent = world.connected ? 'Connected' : 'Offline';
    connection.dataset.state = world.connected ? 'ready' : 'failed';
    opening.hidden = investigating;
    experiment.hidden = !investigating;
    explore.hidden = !investigating;
    intro.disabled = busy;

    if (!investigating) return;
    saved.textContent = world.photo.status === 'ready' ? 'Ready' : 'Resizing';
    saved.dataset.state = world.photo.status;
    delivery.textContent = world.update ? (missed ? 'Missed while offline' : 'Delivered') : 'Waiting for the resize';
    delivery.dataset.state = missed ? 'failed' : world.update ? 'ready' : 'processing';
    description.textContent = explanation(world);

    if (working) {
      next.textContent = world.connected ? 'Disconnect the browser' : 'Finish the resize';
      alternate.textContent = 'Finish while connected';
    } else if (!world.connected) {
      next.textContent = 'Reconnect the browser';
    } else if (world.browser === 'processing') {
      next.textContent = 'Refresh the page';
      alternate.textContent = 'Try it connected';
    } else {
      next.textContent = 'Start over';
      alternate.textContent = missed ? 'Try it connected' : 'Start a new investigation';
    }

    alternate.hidden = busy || !world.connected || (finished && !missed);
    replay.hidden = busy || !finished;
    next.disabled = busy;
    time.textContent = `${now / 1000} s`;
    events.replaceChildren(...inputs.slice(0, frame).map((input, index) => {
      const row = document.createElement('li');
      row.textContent = `${frames[index + 1].time / 1000} s · ${inputLabels[input]}`;
      return row;
    }));
  }

  async function run(nextInputs, { animate = false, message = '' } = {}) {
    busy = true;
    show();
    status.textContent = animate ? 'Replaying the recorded events…' : '';
    try {
      frames = await simulate(compiled, nextInputs);
      inputs = nextInputs;
      investigating = true;
      if (animate && !matchMedia('(prefers-reduced-motion: reduce)').matches) {
        for (frame = start.length; frame < inputs.length; frame++) {
          show();
          await new Promise(resolve => setTimeout(resolve, 650));
        }
      }
      frame = inputs.length;
      status.textContent = message;
    } catch {
      status.textContent = 'The simulation did not run. Try the action again.';
    } finally {
      busy = false;
      show();
    }
  }

  intro.addEventListener('click', async () => {
    await run(start);
    if (investigating) next.focus({ preventScroll: true });
  });
  next.addEventListener('click', () => {
    const { world } = frames[frame];
    if (world.worker === 'working') run([...inputs, world.connected ? 'disconnect' : 'finish']);
    else if (!world.connected) run([...inputs, 'reconnect']);
    else if (world.browser === 'processing') run([...inputs, 'refresh']);
    else run(start);
  });
  alternate.addEventListener('click', () => {
    run(connectedRun, {
      animate: true,
      message: 'The resize finished at the same time. This time the browser stayed connected.',
    });
  });
  replay.addEventListener('click', () => run(inputs, {
    animate: true,
    message: 'Same events, same result.',
  }));

  show();
  element.prepend(panel);
}
