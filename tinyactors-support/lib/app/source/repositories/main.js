// The repository browser: an MCP App (the io.modelcontextprotocol/ui
// extension, protocol 2026-01-26). The host renders it for
// list_repositories, list_branches and list_commits; it talks to the host in
// JSON-RPC over postMessage, and reads only through the server's own tools
// (tools/call through the host).
//
// What it does is the chart's (machine.js), what it draws the view's
// (view.js); this file is the page: the host's messages turned into the
// chart's events, the chart's `call` made a tools/call, and what the chart
// shows put on the page. tools/build-app.mjs bundles it with xstate and
// micromark (bun build) into lib/app/repositories.html.
import { createActor, fromPromise } from 'xstate';
import { repositoriesMachine, shown } from './machine.js';
import { esc } from './markdown.js';
import * as view from './view.js';

const PROTOCOL = '2026-01-26';

// --- the host: JSON-RPC over postMessage ---------------------------------------
const pending = new Map();
let nextID = 1;
const send = (message) => window.parent.postMessage({ jsonrpc: '2.0', ...message }, '*');
const request = (method, params) => new Promise((resolve, reject) => {
  const id = nextID++;
  pending.set(id, { resolve, reject });
  send({ id, method, params });
});
const notify = (method, params) => send({ method, params });

async function call({ input: { name, args } }) {
  try {
    const result = await request('tools/call', { name, arguments: args });
    const data = result?.structuredContent ?? {};
    const text = result?.content?.find((c) => c.type === 'text')?.text ?? '';
    return { data, text, refused: !!result?.isError || !!data.error || ['refused', 'failed'].includes(data.answer) };
  } catch (error) {
    return { data: { error: error.message }, text: error.message, refused: true };
  }
}

const actor = createActor(repositoriesMachine.provide({ actors: { call: fromPromise(call) } }), { input: { hidden: document.hidden } });

const handlers = {
  'ui/notifications/host-context-changed': (params) => { applyContext(params); draw(); },
  'ui/notifications/tool-input': ({ arguments: args = {} }) => actor.send({ type: 'TOOL_INPUT', args }),
  'ui/notifications/tool-result': (result) => actor.send({ type: 'TOOL_RESULT', result }),
  'ui/resource-teardown': () => actor.stop(),
};
window.addEventListener('message', (event) => {
  if (event.source !== window.parent) return;
  const m = event.data;
  if (!m || m.jsonrpc !== '2.0') return;
  if (m.id !== undefined && !m.method) {
    const waiter = pending.get(m.id);
    pending.delete(m.id);
    if (!waiter) return;
    if (m.error) waiter.reject(new Error(m.error.message ?? 'refused by the host'));
    else waiter.resolve(m.result);
    return;
  }
  handlers[m.method]?.(m.params ?? {});
  if (m.id !== undefined) send({ id: m.id, result: {} });
});

// --- the host's context: theme, size, display mode -----------------------------
let context = {};
function applyContext(changed = {}) {
  context = { ...context, ...changed };
  const root = document.documentElement;
  if (context.theme === 'dark' || context.theme === 'light') root.dataset.theme = context.theme;
  root.dataset.mode = context.displayMode ?? 'inline';
  const dimensions = context.containerDimensions ?? {};
  root.style.maxHeight = dimensions.maxHeight ? `${dimensions.maxHeight}px` : '';
  root.style.maxWidth = dimensions.maxWidth ? `${dimensions.maxWidth}px` : dimensions.width ? `${dimensions.width}px` : '';
  const touch = context.deviceCapabilities?.touch ?? window.matchMedia?.('(pointer: coarse)').matches ?? false;
  root.dataset.touch = String(!!touch);
  const inset = context.safeAreaInsets ?? {};
  for (const side of ['top', 'right', 'bottom', 'left']) root.style.setProperty(`--safe-${side}`, `${Number(inset[side]) || 0}px`);
}
const canExpand = () => (context.availableDisplayModes ?? []).includes('fullscreen') && context.displayMode !== 'fullscreen';

// --- drawing ------------------------------------------------------------------------
const app = document.getElementById('app');
let last = null;            // what was drawn: the level, the list's key, the commit open, the check
function draw() {
  const m = shown(actor.getSnapshot());
  const now = Date.now();
  const active = document.activeElement;
  const focused = active?.id === 'branch-filter' ? active.selectionStart : null;
  if (!app.firstChild) app.innerHTML = '<header></header><main></main>';
  app.firstChild.outerHTML = view.header(m, { now, canExpand: canExpand() });
  const body = app.lastChild;
  if (body.dataset.view !== m.view) body.replaceChildren();   // another level's leaves nothing behind
  body.dataset.view = m.view;
  if (m.view === 'commits') drawCommits(body, m, now);
  else body.innerHTML = m.view === 'repos' ? view.repos(m, { now }) : view.branches(m, { now });
  if (focused !== null) { const input = document.getElementById('branch-filter'); input?.focus(); input?.setSelectionRange(focused, focused); }

  const place = `${m.view}\n${m.repo}\n${m.branch}`;
  if (last && last.checkedAt !== m.checkedAt && m.checkedAt && last.place === place) tick();
  if (!last || last.place !== place) focusFirst();
  else if (last.open !== m.open) {
    window.scrollTo({ top: 0 });
    if (m.open) [...app.querySelectorAll('.detail-back, .back')].find((b) => b.offsetParent)?.focus({ preventScroll: true });
    else if (last.open) app.querySelector(`.commit[data-sha="${CSS.escape(last.open)}"]`)?.focus();
  }
  last = { place, open: m.open, checkedAt: m.checkedAt };
}

// The commit list is kept, not drawn again: a commit that arrives is put
// above the ones shown, so their marks keep running.
function drawCommits(body, m, now) {
  const placeholder = view.commitsPlaceholder(m);
  const key = `${m.repo}\n${m.branch}`;
  let list = body.querySelector('ul.commits');
  if (placeholder !== null || (list && list.dataset.key !== key)) { body.innerHTML = placeholder ?? ''; list = null; }
  if (placeholder !== null) return;
  let slot = body.querySelector('.detail-slot');
  if (m.open) {
    if (!slot) { slot = document.createElement('div'); slot.className = 'detail-slot'; body.prepend(slot); }
    const drawn = `${m.open}\n${m.commits.length}`;
    if (slot.dataset.drawn !== drawn) { slot.innerHTML = view.detail(m, { now }); slot.dataset.drawn = drawn; }
  } else slot?.remove();
  if (!list) {
    list = document.createElement('ul');
    list.className = 'commits'; list.dataset.key = key; list.setAttribute('aria-label', `Commits on ${m.branch}`);
    body.append(list);
  }
  list.hidden = !!m.open;
  const row = (c) => {
    const li = document.createElement('li');
    li.dataset.sha = c.sha;
    li.innerHTML = view.commitRow(c, { now });
    if (m.arrived.includes(c.sha)) {
      const button = li.firstElementChild;
      button.classList.add('arrived');
      button.addEventListener('animationend', () => button.classList.remove('arrived'), { once: true });
    }
    return li;
  };
  const drawnShas = [...list.children].map((li) => li.dataset.sha);
  const wanted = m.commits.map((c) => c.sha);
  const at = drawnShas.length ? wanted.indexOf(drawnShas[0]) : -1;
  if (at >= 0 && wanted.slice(at, at + drawnShas.length).join() === drawnShas.join()) {
    const first = list.firstChild;
    for (const c of m.commits.slice(0, at)) list.insertBefore(row(c), first);
    while (list.children.length > wanted.length) list.lastChild.remove();
  } else list.replaceChildren(...m.commits.map(row));
}

// a check that answered: the dot marks it
function tick() {
  const live = app.querySelector('.live');
  if (!live) return;
  live.classList.remove('tick'); void live.offsetWidth; live.classList.add('tick');
}
function focusFirst() { requestAnimationFrame(() => app.querySelector('main .tile, main .commit')?.focus({ preventScroll: true })); }

// the times say how long ago, so they are read again as time passes
setInterval(() => {
  const m = shown(actor.getSnapshot()), now = Date.now();
  for (const t of app.querySelectorAll('time[datetime]')) t.textContent = view.ago(t.getAttribute('datetime'), now);
  const live = app.querySelector('.live');
  if (live) { live.querySelector('.live-text').textContent = view.liveText(m, now); live.querySelector('.live-short').textContent = view.liveShort(m, now); }
}, 1000);

// --- what you do -----------------------------------------------------------------
const openLink = (url) => { if (/^https?:\/\//i.test(url)) request('ui/open-link', { url }).catch(() => {}); };
app.addEventListener('click', (e) => {
  const link = e.target.closest('a[href]');
  if (link) {
    e.preventDefault();
    const href = link.getAttribute('href');
    // a footnote's link stays on the page
    if (href.startsWith('#')) app.querySelector(`[id="${CSS.escape(href.slice(1))}"]`)?.scrollIntoView({ block: 'center' });
    else openLink(href);
    return;
  }
  const target = e.target.closest('button');
  if (!target) return;
  const m = shown(actor.getSnapshot());
  if (target.dataset.go === 'repos' && m.view !== 'repos') actor.send({ type: 'GO_REPOS' });
  else if (target.dataset.go === 'branches' && m.view !== 'branches') actor.send({ type: 'OPEN_REPO', repo: m.repo });
  else if (target.dataset.go === 'commits' && m.open) actor.send({ type: 'CLOSE_COMMIT' });
  else if (target.dataset.action === 'back') actor.send({ type: 'CLOSE_COMMIT' });
  else if (target.dataset.action === 'up') actor.send({ type: 'UP' });
  else if (target.dataset.action === 'newer') actor.send({ type: 'NEWER' });
  else if (target.dataset.action === 'older') actor.send({ type: 'OLDER' });
  else if (target.classList.contains('commit')) actor.send({ type: 'OPEN_COMMIT', sha: target.dataset.sha });
  else if (target.dataset.repo) actor.send({ type: 'OPEN_REPO', repo: target.dataset.repo });
  else if (target.dataset.branch) actor.send({ type: 'OPEN_BRANCH', repo: m.repo, branch: target.dataset.branch });
  else if (target.id === 'see-more') { actor.send({ type: 'SEE_MORE' }); app.querySelector('#rest .tile, #branch-filter')?.focus(); }
  else if (target.id === 'see-less') { actor.send({ type: 'SEE_LESS' }); app.querySelector('#see-more')?.focus(); }
  else if (target.dataset.url) openLink(target.dataset.url);
  else if (target.id === 'expand') expand();
});
app.addEventListener('input', (e) => { if (e.target.id === 'branch-filter') actor.send({ type: 'FILTER', text: e.target.value }); });
document.addEventListener('keydown', (e) => {
  const m = shown(actor.getSnapshot());
  if (e.key === 'Escape') {
    if (e.target.id === 'branch-filter' && m.branchFilter) { actor.send({ type: 'FILTER', text: '' }); return; }
    if (m.view !== 'repos') { e.preventDefault(); actor.send({ type: 'UP' }); }
  } else if (m.open && (e.key === 'j' || e.key === 'k')) actor.send({ type: e.key === 'j' ? 'OLDER' : 'NEWER' });
});
document.addEventListener('visibilitychange', () => actor.send({ type: document.hidden ? 'HIDDEN' : 'SHOWN' }));
async function expand() {
  try { const result = await request('ui/request-display-mode', { mode: 'fullscreen' }); applyContext({ displayMode: result?.mode }); }
  catch { /* the host kept the view as it is */ }
  draw();
}

// --- start ------------------------------------------------------------------------
let lastHeight = 0;
new ResizeObserver(() => {
  // the height the content needs (max-content, so content taller than the frame is not clamped to it)
  const html = document.documentElement, before = html.style.height;
  html.style.height = 'max-content';
  const height = Math.ceil(html.getBoundingClientRect().height);
  html.style.height = before;
  if (height !== lastHeight) { lastHeight = height; notify('ui/notifications/size-changed', { height }); }
}).observe(document.body);
if (!document.documentElement.dataset.theme && window.matchMedia?.('(prefers-color-scheme: dark)').matches) document.documentElement.dataset.theme = 'dark';

actor.subscribe(draw);
actor.start();
(async () => {
  try {
    const result = await request('ui/initialize', {
      appInfo: { name: 'tinyactors-support repositories', version: '1' },
      appCapabilities: { availableDisplayModes: ['inline', 'fullscreen'] }, protocolVersion: PROTOCOL });
    applyContext(result?.hostContext);
    notify('ui/notifications/initialized', {});
  } catch (error) {
    app.innerHTML = `<p class="error">The host did not start the app: ${esc(error.message)}</p>`;
    return;
  }
  actor.send({ type: 'START' });
})();
