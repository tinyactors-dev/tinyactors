// The verifier's run page: the form that starts a run, and the progress of a
// run streamed from the server (Server-Sent Events).
const form = document.getElementById('run-form');
if (form) {
  const tabs = [...form.querySelectorAll('[role="tab"]')];
  const select = mode => {
    form.elements.mode.value = mode;
    for (const tab of tabs) tab.setAttribute('aria-selected', String(tab.dataset.mode === mode));
    for (const panel of form.querySelectorAll('[data-panel]')) panel.hidden = panel.dataset.panel !== mode;
    for (const input of form.querySelectorAll('[data-panel] input[data-required]')) input.required = input.closest('[data-panel]').dataset.panel === mode;
  };
  for (const tab of tabs) tab.addEventListener('click', () => select(tab.dataset.mode));
  form.querySelector('[data-fill="github"]')?.addEventListener('click', () => {
    select('manual');
    form.elements.issuer.value = 'https://github.com';
    form.elements.authorizationEndpoint.value = 'https://github.com/login/oauth/authorize';
    form.elements.tokenEndpoint.value = 'https://github.com/login/oauth/access_token';
    form.elements.revocationEndpoint.value = '';
  });
  select(form.elements.mode.value || 'discovery');
  const status = document.getElementById('run-status');
  form.addEventListener('submit', async event => {
    event.preventDefault();
    const data = Object.fromEntries(new FormData(form));
    data.confirm = form.elements.confirm.checked;
    status.textContent = 'Starting…';
    form.querySelector('button[type="submit"]').disabled = true;
    try {
      const response = await fetch('/verify/api/runs', {method: 'POST', headers: {'content-type': 'application/json'}, body: JSON.stringify(data)});
      const reply = await response.json().catch(() => ({}));
      if (!response.ok) throw Error(reply.error || response.statusText);
      location.href = '/verify/runs/' + reply.id + '/';
    } catch (error) {
      status.textContent = String(error.message || error);
      form.querySelector('button[type="submit"]').disabled = false;
    }
  });
}

const progress = document.getElementById('run-progress');
if (progress) {
  const id = progress.dataset.run, budget = Number(progress.dataset.budget);
  const log = document.getElementById('run-log'), bar = document.getElementById('run-bar'), count = document.getElementById('run-count');
  const state = document.getElementById('run-state'), result = document.getElementById('run-result');
  const charts = new Map();
  const line = (text, kind) => {
    const div = document.createElement('div');
    div.className = kind;
    div.textContent = text;
    const atEnd = log.scrollTop + log.clientHeight >= log.scrollHeight - 20;
    log.append(div);
    if (atEnd) log.scrollTop = log.scrollHeight;
  };
  const time = at => new Date(at).toLocaleTimeString([], {hour: '2-digit', minute: '2-digit', second: '2-digit'});
  const source = new EventSource('/verify/api/runs/' + id + '/events');
  source.onmessage = message => {
    const event = JSON.parse(message.data);
    if (event.type === 'exchange') {
      const what = event.refused ? 'refused locally: ' + event.refused : event.status !== undefined ? String(event.status) : event.failed ? 'failed: ' + event.failed : event.accepted !== undefined ? (event.accepted ? 'accepted ' + (event.protocol || '') : 'refused') : event.publicRoot !== undefined ? (event.publicRoot ? 'public root' : 'not a public root') : '';
      line(`${time(event.at)}  #${event.total}  ${event.method} ${event.url}  ${what}`, 'exchange');
      bar.style.width = Math.min(100, 100 * event.total / budget) + '%';
      count.textContent = event.total + ' of at most ' + budget + ' requests';
    } else if (event.type === 'step') line(event.text, 'step');
    else if (event.type === 'descriptor') line(`Descriptor ${event.name}: roles ${event.roles.join(', ')}; features ${event.features.join(', ') || 'none'}; hosts ${event.hosts.join(', ')}`, 'step');
    else if (event.type === 'plan') line('Charts to run: ' + event.plan.join(' → '), 'step');
    else if (event.type === 'chart') {
      const tally = event.tally ? Object.entries(event.tally).map(([k, v]) => v + ' ' + k).join(', ') : '';
      line(`${event.chart}: ${event.status}${tally ? ' (' + tally + ')' : ''}${event.aborted ? ' aborted: ' + event.aborted : ''}${event.reason ? ': ' + event.reason : ''}`, event.status === 'done' || event.status === 'started' ? 'step' : 'bad');
      charts.set(event.chart, event.status);
    } else if (event.type === 'finished') {
      state.textContent = 'Finished';
      state.className = 'pill s-passed';
      const counts = Object.entries(event.counts).map(([k, v]) => `${v} ${k}`).join(', ');
      result.hidden = false;
      result.querySelector('[data-summary]').textContent = `${counts || 'no verdicts'}; ${event.unchecked} claims of these roles unchecked; ${event.violations} contract violations; ${event.requests} requests${event.stopped ? '; stopped: ' + event.stopped : ''}.`;
    } else if (event.type === 'error') {
      line('Error: ' + event.text, 'bad');
      state.textContent = 'Failed';
      state.className = 'pill s-failed';
    } else if (event.type === 'end') {
      if (state.textContent === 'Running') { state.textContent = event.code === 0 ? 'Finished' : 'Ended'; state.className = 'pill ' + (event.code === 0 ? 's-passed' : 's-failed'); }
      source.close();
    }
  };
  source.onerror = () => { if (state.textContent === 'Running') line('Connection to the progress stream lost; reload to resume.', 'bad'); source.close(); };
}
