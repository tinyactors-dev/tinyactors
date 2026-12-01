import { replayReminders } from './replay.mjs';
import { compile } from './simulation.mjs';

export async function mount(element) {
  const panel = document.createElement('div');
  panel.className = 'reminder-fix';
  panel.innerHTML = `
    <fieldset class="reminder-fix__rule">
      <legend>What should the delivery rule look up?</legend>
      <label><input type="radio" name="reminder-lookup" value="staff"> Staff record <small>Original</small></label>
      <label><input type="radio" name="reminder-lookup" value="inbox" checked> Inbox <small>Fix</small></label>
    </fieldset>
    <div class="reminder-fix__logic" data-original-rule hidden>
      <p>Look up the recipient’s staff record. With no record for Support Staff, Monitor sends every time.</p>
    </div>
    <div class="reminder-fix__logic" data-fixed-rule>
      <p>Look up the inbox’s last delivery day. If it matches today, skip. Otherwise, record today and send.</p>
      <code data-guard></code>
      <details>
        <summary>View the statechart used in this replay</summary>
        <pre><code data-source></code></pre>
      </details>
    </div>
    <div class="reminder-fix__inputs">
      <h3>Saved sequence</h3>
      <ol>
        <li><time>04:12</time> The daily schedule starts the report.</li>
        <li><time>04:14</time> A staff member runs the report again.</li>
        <li><time>04:16</time> They reopen the browser on that report page.</li>
      </ol>
    </div>
    <div class="reminder-fix__controls">
      <button class="ta-btn ta-btn--primary" type="button" data-replay disabled>Replay sequence</button>
    </div>
    <div class="reminder-fix__result" role="status" aria-atomic="true"></div>
  `;
  element.replaceChildren(panel);

  const status = panel.querySelector('[role="status"]');
  const rule = panel.querySelector('fieldset');
  const fixed = rule.querySelector('[value="inbox"]');
  const replay = panel.querySelector('[data-replay]');
  const originalRule = panel.querySelector('[data-original-rule]');
  const fixedRule = panel.querySelector('[data-fixed-rule]');

  rule.addEventListener('change', () => {
    originalRule.hidden = fixed.checked;
    fixedRule.hidden = !fixed.checked;
    status.textContent = '';
    status.dataset.outcome = '';
  });

  let compiled;
  try {
    const sources = await Promise.all(['reminders.scxml', 'reminder-property.scxml', 'delivery-policy.scxml'].map(async name => {
      const response = await fetch(new URL(name, import.meta.url));
      if (!response.ok) throw new Error(`Could not load ${name}`);
      return response.text();
    }));
    const source = sources[2];
    const chart = new DOMParser().parseFromString(source, 'application/xml');
    const guard = chart.querySelector('transition[cond]').getAttribute('cond');
    panel.querySelector('[data-guard]').textContent = 'Skip if ' + guard;
    panel.querySelector('[data-source]').textContent = source.trim();
    compiled = compile(...sources);
    replay.disabled = false;
  } catch (error) {
    status.dataset.outcome = 'error';
    status.textContent = error.message;
    return;
  }

  replay.addEventListener('click', async () => {
    replay.disabled = true;
    rule.disabled = true;
    status.dataset.outcome = '';
    status.textContent = 'Replaying the saved sequence…';
    try {
      const result = await replayReminders(compiled, fixed.checked);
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
        const decision = result.deliveryDecisions.find(entry => entry.recipient === 'shared' && entry.run === run.id);
        const delivered = result.notices.shared.some(notice => notice.run === run.id);
        const row = document.createElement('li');
        const outcome = document.createElement('strong');
        outcome.textContent = `Run #${run.id} · ${delivered ? 'Reminder delivered' : 'Skipped'}`;
        const details = document.createElement('span');
        if (decision) {
          const previous = decision.previousDay === null ? 'none' : `Day ${decision.previousDay + 1}`;
          details.textContent = `Last delivery: ${previous}. Request: Day ${decision.day + 1}.`;
        } else {
          details.textContent = 'No staff record to check.';
        }
        row.append(outcome, details);
        rows.append(row);
      }
      status.dataset.outcome = failed ? 'failed' : 'held';
      status.replaceChildren(heading, summary, rows);
    } catch (error) {
      status.dataset.outcome = 'error';
      status.textContent = error.message;
    } finally {
      replay.disabled = false;
      rule.disabled = false;
    }
  });
}
