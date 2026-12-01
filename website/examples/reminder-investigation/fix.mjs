import { replayReminders } from './replay.mjs';
import { compile } from './simulation.mjs';

export async function mount(element) {
  const panel = document.createElement('div');
  panel.className = 'reminder-fix';
  panel.innerHTML = `
    <div class="reminder-fix__inputs">
      <h3>Saved sequence</h3>
      <ol>
        <li><time>04:12</time> The daily schedule starts the report.</li>
        <li><time>04:14</time> A staff member runs the report again.</li>
        <li><time>04:16</time> They reopen the browser on that report page.</li>
      </ol>
    </div>
    <div class="reminder-fix__controls">
      <button class="ta-btn ta-btn--secondary" type="button" data-original>Replay original</button>
      <button class="ta-btn ta-btn--primary" type="button" data-fixed>Replay with the fix</button>
    </div>
    <div class="reminder-fix__result" role="status" aria-atomic="true"></div>
  `;
  element.replaceChildren(panel);

  const status = panel.querySelector('[role="status"]');
  const original = panel.querySelector('[data-original]');
  const fixed = panel.querySelector('[data-fixed]');
  let compiled;

  async function replay(useMailboxPolicy) {
    original.disabled = true;
    fixed.disabled = true;
    status.dataset.outcome = '';
    status.textContent = 'Replaying the saved sequence…';
    try {
      if (!compiled) {
        const sources = await Promise.all(['reminders.scxml', 'reminder-property.scxml', 'delivery-policy.scxml'].map(async name => {
          const response = await fetch(new URL(name, import.meta.url));
          if (!response.ok) throw new Error(`Could not load ${name}`);
          return response.text();
        }));
        compiled = compile(...sources);
      }
      const result = await replayReminders(compiled, useMailboxPolicy);
      const completed = result.runs.filter(run => run.finish !== null).length;
      const deliveries = result.notices.shared.length;
      const failed = result.property.status === 'failed';
      const heading = document.createElement('strong');
      heading.textContent = failed ? 'Property failed' : 'Property held';
      const summary = document.createElement('p');
      summary.textContent = `${completed} reports finished. Support Staff received ${deliveries} ${deliveries === 1 ? 'reminder' : 'reminders'}.`;
      const rows = document.createElement('ol');
      rows.setAttribute('aria-label', 'Support Staff deliveries');
      for (const run of result.runs) {
        const delivered = result.notices.shared.some(notice => notice.run === run.id);
        const row = document.createElement('li');
        row.textContent = `Run #${run.id} · ${delivered ? 'Reminder delivered' : 'Skipped · already sent today'}`;
        rows.append(row);
      }
      status.dataset.outcome = failed ? 'failed' : 'held';
      status.replaceChildren(heading, summary, rows);
    } catch (error) {
      status.dataset.outcome = 'failed';
      status.textContent = error.message;
    } finally {
      original.disabled = false;
      fixed.disabled = false;
    }
  }

  original.addEventListener('click', () => replay(false));
  fixed.addEventListener('click', () => replay(true));
}
