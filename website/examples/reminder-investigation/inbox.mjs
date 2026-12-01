import { compile, morning, scenarios, simulate } from './simulation.mjs';

const observed = [15240, 36360, 36367];
const actions = {
  scheduled: 'The scheduled report starts.',
  blocked: 'A second request arrives while the report is running. It’s blocked.',
  reopened: 'The report is reopened and runs again.',
  'staff-skipped': 'The staff reminder is skipped. It was already sent today.',
};
const results = {
  overlap: 'The app blocked the overlapping request. Each inbox got one copy, so this run doesn’t explain the report.',
  reopen: 'Reopening the finished report ran it again. The staff reminder was already marked as sent. The shared inbox had no staff record, so it got another copy on each run.',
};

function formatTime(seconds) {
  const hour = String(Math.floor(seconds / 3600)).padStart(2, '0');
  const minute = String(Math.floor(seconds / 60) % 60).padStart(2, '0');
  return `${hour}:${minute}`;
}

export async function mount(element) {
  const response = await fetch(new URL('./reminders.scxml', import.meta.url));
  if (!response.ok) throw new Error('Could not load the reminder chart');
  const chart = compile(await response.text());
  const initial = (await simulate(chart, morning)).at(-1);

  const panel = document.createElement('div');
  panel.className = 'reminder-demo';
  panel.innerHTML = `
    <div class="reminder-demo__controls">
      <div class="reminder-demo__opening">
        <h3>A report that sends reminders</h3>
        <p>The app runs a report each morning to see which tasks are due and email reminders. One morning, the shared inbox got the same reminder three times. Every other reminder went out once.</p>
        <button class="ta-btn ta-btn--primary" type="button" data-start>Investigate in the simulator</button>
      </div>
      <div class="reminder-demo__experiment" hidden>
        <h3>What else could have run the report?</h3>
        <p>The scheduled run puts one copy in each inbox. Try two explanations for the extra mail. The simulator records outgoing email here.</p>
        <div class="reminder-demo__choices" role="group" aria-label="Choose what to simulate">
          <button class="ta-btn ta-btn--secondary" type="button" data-run="overlap">Try overlapping runs</button>
          <button class="ta-btn ta-btn--secondary" type="button" data-run="reopen">Reopen the report page twice</button>
        </div>
        <p class="reminder-demo__result" role="status"></p>
        <details hidden>
          <summary>See what the report did</summary>
          <ol aria-label="Report activity"></ol>
        </details>
      </div>
    </div>
    <section class="reminder-demo__inbox" aria-label="Shared inbox">
      <div class="reminder-demo__inbox-head"><h3>Shared inbox</h3><span data-label>Incident day</span></div>
      <div class="reminder-demo__mail-head"><span>Subject</span><span>Received</span></div>
      <ul class="reminder-demo__messages" aria-label="Reminders in the shared inbox"></ul>
      <p class="reminder-demo__counts" aria-live="polite"></p>
    </section>
  `;

  const opening = panel.querySelector('.reminder-demo__opening');
  const experiment = panel.querySelector('.reminder-demo__experiment');
  const label = panel.querySelector('[data-label]');
  const messages = panel.querySelector('ul');
  const counts = panel.querySelector('.reminder-demo__counts');
  const status = panel.querySelector('[role="status"]');
  const detail = panel.querySelector('details');
  const activity = detail.querySelector('ol');
  const buttons = Array.from(panel.querySelectorAll('[data-run]'));

  function showInbox(times) {
    messages.replaceChildren(...times.map(seconds => {
      const row = document.createElement('li');
      const subject = document.createElement('strong');
      subject.textContent = 'Verify last month';
      const time = document.createElement('time');
      time.textContent = formatTime(seconds);
      row.append(subject, time);
      return row;
    }));
  }

  function showRun(world) {
    showInbox(world.shared);
    counts.textContent = `Shared inbox: ${world.shared.length} (observed: 3) · Staff inbox: ${world.staff.length}`;
    activity.replaceChildren(...world.report.map(entry => {
      const row = document.createElement('li');
      row.textContent = `${formatTime(entry.time)} · ${actions[entry.action]}`;
      return row;
    }));
  }

  panel.querySelector('[data-start]').addEventListener('click', () => {
    opening.hidden = true;
    experiment.hidden = false;
    label.textContent = 'Simulated inbox';
    showRun(initial);
    buttons[0].focus({ preventScroll: true });
  });

  for (const button of buttons) {
    button.addEventListener('click', async () => {
      const choice = button.dataset.run;
      buttons.forEach(control => {
        control.disabled = true;
        control.setAttribute('aria-pressed', String(control === button));
      });
      detail.hidden = true;
      status.textContent = 'Running the simulation…';
      try {
        const snapshots = await simulate(chart, scenarios[choice]);
        if (!matchMedia('(prefers-reduced-motion: reduce)').matches) {
          for (const world of snapshots.slice(0, -1)) {
            showRun(world);
            await new Promise(resolve => setTimeout(resolve, 290));
          }
        }
        showRun(snapshots.at(-1));
        status.textContent = results[choice];
        detail.hidden = false;
      } catch {
        status.textContent = 'The simulation did not finish. Try the run again.';
      } finally {
        buttons.forEach(control => { control.disabled = false; });
      }
    });
  }

  showInbox(observed);
  counts.textContent = '3 copies of the same reminder';
  element.prepend(panel);
}
