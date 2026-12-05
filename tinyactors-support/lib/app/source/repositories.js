// The repository browser: an MCP App (the io.modelcontextprotocol/ui
// extension, protocol 2026-01-26). The host renders it for
// list_repositories, list_branches and list_commits; it talks to the host in
// JSON-RPC over postMessage, and reads only through the server's own tools
// (tools/call through the host).
//
// Three levels, each a step down: the repositories as tiles, the most
// recently pushed first; a repository's branches as tiles, the four most
// recently committed first and the rest behind "See more"; a branch's
// commits, newest first, kept current while you watch: list_commits again
// with `since` (the newest sha shown) every few seconds, each commit that
// arrives marked as it slides in. A hidden view stops asking until it is
// shown again. Escape goes up a level.
(() => {
  'use strict';
  const PROTOCOL = '2026-01-26';
  const FIRST_BRANCHES = 4;     // the branches shown before "See more"
  const POLL_MS = 5000;         // the least time between two asks of a branch's commits
  const KEPT = 200;             // the commits a branch's view keeps
  const FILTER_FROM = 9;        // "See more" shows a filter from this many branches

  // --- the host: JSON-RPC over postMessage ---------------------------------
  const pending = new Map();
  let nextID = 1;
  const send = (message) => window.parent.postMessage({ jsonrpc: '2.0', ...message }, '*');
  const request = (method, params) => new Promise((resolve, reject) => {
    const id = nextID++;
    pending.set(id, { resolve, reject });
    send({ id, method, params });
  });
  const notify = (method, params) => send({ method, params });
  const handlers = {};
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
    if (m.method === 'ping' || m.method === 'ui/resource-teardown') { if (m.method === 'ui/resource-teardown') stop(); send({ id: m.id, result: {} }); return; }
    handlers[m.method]?.(m.params ?? {});
    if (m.id !== undefined) send({ id: m.id, result: {} });
  });

  async function call(name, args = {}) {
    try {
      const result = await request('tools/call', { name, arguments: args });
      const data = result?.structuredContent ?? {};
      const text = result?.content?.find((c) => c.type === 'text')?.text ?? '';
      return { data, text, refused: !!result?.isError || !!data.error || ['refused', 'failed'].includes(data.answer) };
    } catch (error) {
      return { data: { error: error.message }, text: error.message, refused: true };
    }
  }

  // --- what the view knows ----------------------------------------------------
  const S = {
    view: 'repos',           // repos | branches | commits
    repos: null, reposError: null,
    repo: null,              // owner/name
    branches: null, defaultBranch: null, total: 0, branchesError: null, showAll: false, branchFilter: '',
    branch: null,
    commits: null, commitsError: null, arrived: new Set(),
    live: { state: 'checking', checkedAt: null, retryAt: null, note: null },
    context: {},
  };
  let generation = 0;        // a navigation's number: an answer for an older one is dropped
  let timer = null;          // the next ask of a branch's commits

  // --- the host's context: theme, size, display mode -----------------------
  function applyContext(context = {}) {
    S.context = { ...S.context, ...context };
    const theme = S.context.theme;
    if (theme === 'dark' || theme === 'light') document.documentElement.dataset.theme = theme;
    document.documentElement.dataset.mode = S.context.displayMode ?? 'inline';
    const dimensions = S.context.containerDimensions ?? {};
    const root = document.documentElement.style;
    root.maxHeight = dimensions.maxHeight ? `${dimensions.maxHeight}px` : '';
    root.maxWidth = dimensions.maxWidth ? `${dimensions.maxWidth}px` : dimensions.width ? `${dimensions.width}px` : '';
    const touch = S.context.deviceCapabilities?.touch ?? window.matchMedia?.('(pointer: coarse)').matches ?? false;
    document.documentElement.dataset.touch = String(!!touch);
    const inset = S.context.safeAreaInsets ?? {};
    for (const side of ['top', 'right', 'bottom', 'left']) root.setProperty(`--safe-${side}`, `${Number(inset[side]) || 0}px`);
  }
  const canExpand = () => (S.context.availableDisplayModes ?? []).includes('fullscreen') && S.context.displayMode !== 'fullscreen';
  handlers['ui/notifications/host-context-changed'] = (params) => { applyContext(params); render(); };
  // the tool the host called says where to start; its result, what to show there
  handlers['ui/notifications/tool-input'] = ({ arguments: args = {} }) => {
    if (args.repo && args.branch) openBranch(args.repo, args.branch, { fetch: false });
    else if (args.repo) openRepo(args.repo, { fetch: false });
  };
  handlers['ui/notifications/tool-result'] = (result) => {
    const data = result?.structuredContent ?? {};
    if (Array.isArray(data.repositories) && !S.repos) { S.repos = data.repositories; render(); }
    if (Array.isArray(data.branches) && S.view === 'branches' && S.repo === data.repo && !S.branches) { takeBranches(data); render(); }
    if (Array.isArray(data.commits) && S.view === 'commits' && S.repo === data.repo && S.branch === data.branch && !S.commits) {
      takeCommits(data, { first: true }); render(); schedule(data.pollAfter);
    }
  };

  // --- reading -------------------------------------------------------------------
  async function loadRepos() {
    S.reposError = null;
    const { data, text, refused } = await call('list_repositories');
    if (refused) S.reposError = text || 'The repositories could not be read.';
    else { S.repos = data.repositories ?? []; S.reposError = null; }
    if (S.view === 'repos') render();
  }

  function takeBranches(data) {
    S.branches = data.branches ?? []; S.defaultBranch = data.defaultBranch ?? null; S.total = data.total ?? S.branches.length;
  }
  async function loadBranches() {
    const mine = generation;
    const { data, text, refused } = await call('list_branches', { repo: S.repo });
    if (mine !== generation) return;
    if (refused) S.branchesError = text || 'The branches could not be read.';
    else takeBranches(data);
    render();
  }

  // A branch's commits: the first answer whole, each later one the commits
  // newer than the newest shown (all of the newest, when the answer could
  // not hold them all or the branch was rewritten).
  function takeCommits(data, { first = false } = {}) {
    const known = new Set((S.commits ?? []).map((c) => c.sha));
    const incoming = data.commits ?? [];
    if (first || data.truncated) S.commits = [...incoming];
    else S.commits = [...incoming, ...(S.commits ?? [])].slice(0, KEPT);
    if (!first) for (const c of incoming) if (!known.has(c.sha)) S.arrived.add(c.sha);
    S.live = { state: document.hidden ? 'paused' : 'live', checkedAt: data.checkedAt ?? new Date().toISOString(), retryAt: null, note: null };
    S.commitsError = null;
  }
  async function poll() {
    timer = null;
    if (S.view !== 'commits') return;
    if (document.hidden) { S.live = { ...S.live, state: 'paused' }; renderLive(); return; }
    const mine = generation, first = S.commits === null;
    const since = S.commits?.[0]?.sha;
    const { data, text, refused } = await call('list_commits', { repo: S.repo, branch: S.branch, ...(since ? { since } : {}) });
    if (mine !== generation) return;
    if (refused) {
      if (data.answer === 'failed' || !data.answer) {
        const wait = Number(data.retryAfter) || 30;
        S.live = { ...S.live, state: 'unavailable', retryAt: Date.now() + wait * 1000, note: text };
        if (first) S.commitsError = text;
        render(); schedule(wait);
      } else { S.commitsError = text || 'The commits could not be read.'; S.live = { ...S.live, state: 'unavailable', note: null }; render(); }
      return;
    }
    takeCommits(data, { first });
    render(); tick();
    schedule(data.pollAfter);
  }
  function schedule(seconds) {
    clearTimeout(timer);
    timer = setTimeout(poll, Math.max(POLL_MS, (Number(seconds) || 0) * 1000));
  }
  function stop() { clearTimeout(timer); timer = null; }
  document.addEventListener('visibilitychange', () => {
    if (S.view !== 'commits') return;
    if (document.hidden) { stop(); S.live = { ...S.live, state: 'paused' }; renderLive(); }
    else { S.live = { ...S.live, state: 'checking' }; renderLive(); stop(); poll(); }
  });

  // --- navigation ------------------------------------------------------------------
  function showRepos() {
    generation++; stop();
    S.view = 'repos'; S.repo = null; S.branch = null;
    render(); focusFirst();
    if (!S.repos) loadRepos();
  }
  // fetch: false when the host's tool result is on its way with the answer
  function openRepo(repo, { fetch = true } = {}) {
    generation++; stop();
    const same = S.repo === repo;
    S.view = 'branches'; S.repo = repo; S.branch = null; S.branchesError = null;
    if (!same) { S.branches = null; S.showAll = false; S.branchFilter = ''; }
    render(); focusFirst();
    if (fetch || S.branches) loadBranches();
    else setTimeout(() => { if (S.view === 'branches' && S.repo === repo && !S.branches) loadBranches(); }, 1500);
  }
  function openBranch(repo, branch, { fetch = true } = {}) {
    generation++; stop();
    if (S.repo !== repo) { S.branches = null; S.showAll = false; S.branchFilter = ''; }
    S.view = 'commits'; S.repo = repo; S.branch = branch;
    S.commits = null; S.commitsError = null; S.arrived = new Set();
    S.live = { state: 'checking', checkedAt: null, retryAt: null, note: null };
    render(); focusFirst();
    if (fetch) poll();
    else schedule(1.5);   // the host's result normally comes first, and starts the polling
  }
  function up() {
    if (S.view === 'commits') openRepo(S.repo);
    else if (S.view === 'branches') showRepos();
  }

  // --- drawing ----------------------------------------------------------------------
  const esc = (value) => String(value ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c]);
  function ago(iso) {
    if (!iso) return '';
    const seconds = Math.max(0, (Date.now() - Date.parse(iso)) / 1000);
    if (seconds < 45) return 'just now';
    if (seconds < 3600) return `${Math.round(seconds / 60)} min ago`;
    if (seconds < 86400) return `${Math.round(seconds / 3600)} h ago`;
    if (seconds < 86400 * 30) return `${Math.round(seconds / 86400)} d ago`;
    return new Date(iso).toISOString().slice(0, 10);
  }
  const when = (iso) => iso ? `<time datetime="${esc(iso)}" title="${esc(iso)}">${esc(ago(iso))}</time>` : '';
  const app = document.getElementById('app');

  function crumbs() {
    const parts = [`<button class="crumb" data-go="repos" ${S.view === 'repos' ? 'aria-current="page"' : ''}>Repositories</button>`];
    if (S.repo) {
      const name = S.repo.split('/')[1] ?? S.repo;
      parts.push('<span class="sep" aria-hidden="true">/</span>',
        `<button class="crumb" data-go="branches" title="${esc(S.repo)}" ${S.view === 'branches' ? 'aria-current="page"' : ''}>${esc(name)}</button>`);
    }
    if (S.branch) parts.push('<span class="sep" aria-hidden="true">/</span>',
      `<button class="crumb mono" aria-current="page" title="${esc(S.branch)}">${esc(S.branch)}</button>`);
    return `<nav class="crumbs" aria-label="Where you are">${parts.join('')}</nav>`;
  }
  function liveText() {
    const { state, checkedAt, retryAt } = S.live;
    return state === 'live' ? `Live · checked ${checkedAt ? ago(checkedAt) : ''}`
      : state === 'paused' ? 'Paused while hidden'
      : state === 'unavailable' ? (retryAt ? `GitHub did not answer · again in ${Math.max(1, Math.round((retryAt - Date.now()) / 1000))} s` : 'Not available')
      : 'Checking…';
  }
  function header() {
    const count = S.view === 'repos' && S.repos ? `<span class="count">${S.repos.length}</span>`
      : S.view === 'branches' && S.branches ? `<span class="count">${S.total} ${S.total === 1 ? 'branch' : 'branches'}</span>` : '';
    const live = S.view === 'commits' ? `<span class="live" role="status" data-state="${S.live.state}"><span class="dot" aria-hidden="true"></span><span class="live-text">${esc(liveText())}</span></span>` : '';
    const expand = canExpand() ? '<button class="btn btn--icon" id="expand" aria-label="Expand" title="Expand">⤢</button>' : '';
    return `<header class="head">${crumbs()}${count}${live}${expand}</header>`;
  }

  function repoTile(r) {
    const [owner, name] = r.repo.split('/');
    const badges = [r.private ? '<span class="badge">Private</span>' : '', r.archived ? '<span class="badge">Archived</span>' : ''].join('');
    const foot = [r.language ? esc(r.language) : '', r.defaultBranch ? `<span class="mono">${esc(r.defaultBranch)}</span>` : '',
                  r.pushedAt ? `pushed ${when(r.pushedAt)}` : ''].filter(Boolean).join(' · ');
    return `<li><button class="tile tile--repo" data-repo="${esc(r.repo)}">
      <span class="tile-title"><span class="name"><span class="owner">${esc(owner)}/</span>${esc(name)}</span></span>
      <span class="tile-text">${esc(r.description ?? '')}</span>
      <span class="tile-foot">${badges}${foot}</span></button></li>`;
  }
  function branchTile(b) {
    const badge = b.name === S.defaultBranch ? '<span class="badge badge--accent">Default</span>' : '';
    const foot = [b.sha ? `<span class="mono">${esc(b.sha.slice(0, 7))}</span>` : '', b.author ? esc(b.author) : '', when(b.at)].filter(Boolean).join(' · ');
    return `<li><button class="tile tile--branch" data-branch="${esc(b.name)}">
      <span class="tile-title"><span class="name" title="${esc(b.name)}">${esc(b.name)}</span></span>
      <span class="tile-text">${esc(b.message)}</span>
      <span class="tile-foot">${badge}${foot}</span></button></li>`;
  }
  const skeletons = (n) => `<ul class="tiles" aria-busy="true">${'<li class="skeleton"></li>'.repeat(n)}</ul>`;

  function reposBody() {
    if (S.reposError) return `<p class="error">${esc(S.reposError)}</p>`;
    if (!S.repos) return skeletons(6);
    if (!S.repos.length) return '<p class="empty">No repositories.</p>';
    return `<ul class="tiles">${S.repos.map(repoTile).join('')}</ul>`;
  }
  function branchesBody() {
    if (S.branchesError) return `<p class="error">${esc(S.branchesError)}</p>`;
    if (!S.branches) return skeletons(FIRST_BRANCHES);
    if (!S.branches.length) return '<p class="empty">No branches.</p>';
    const first = S.branches.slice(0, FIRST_BRANCHES), rest = S.branches.slice(FIRST_BRANCHES);
    const recent = `<h2 class="label">Recently active</h2><ul class="tiles" id="recent">${first.map(branchTile).join('')}</ul>`;
    if (!rest.length) return recent;
    if (!S.showAll) {
      return `${recent}<div class="more"><button class="btn btn--secondary" id="see-more" aria-expanded="false">See more (${rest.length})</button></div>`;
    }
    const wanted = S.branchFilter.trim().toLowerCase();
    const shown = wanted ? rest.filter((b) => b.name.toLowerCase().includes(wanted)) : rest;
    const filter = rest.length + FIRST_BRANCHES >= FILTER_FROM
      ? `<label class="filter"><input id="branch-filter" type="search" placeholder="Filter branches" aria-label="Filter branches" value="${esc(S.branchFilter)}"></label>` : '';
    const capped = S.total > S.branches.length ? `<p class="note">The ${S.branches.length} most recently committed of ${S.total}.</p>` : '';
    return `${recent}<div class="more"><h2 class="label">Other branches</h2><span class="spacer" style="flex:1"></span>${filter}
      <button class="btn" id="see-less" aria-expanded="true">See less</button></div>
      <ul class="tiles" id="rest">${shown.map(branchTile).join('') || '<li class="empty">No branch matches.</li>'}</ul>${capped}`;
  }
  function commitRow(c) {
    const row = document.createElement('li');
    row.className = 'commit';
    row.dataset.sha = c.sha;
    row.innerHTML = `<button class="sha" data-url="${esc(c.url)}" title="Open ${esc(c.sha)} on GitHub">${esc(c.sha.slice(0, 7))}</button>
      <span class="message" title="${esc(c.message)}">${esc(c.message)}</span>
      <span class="who">${c.author ? `${esc(c.author)} · ` : ''}${when(c.at)}</span>`;
    if (S.arrived.has(c.sha)) { row.classList.add('arrived'); row.addEventListener('animationend', () => row.classList.remove('arrived'), { once: true }); }
    return row;
  }
  // The commit list is kept, not drawn again: a commit that arrives is put
  // above the ones shown, so their marks keep running.
  function commitsBody(body) {
    if (S.commitsError && !S.commits) { body.innerHTML = `<p class="error">${esc(S.commitsError)}</p>`; return; }
    if (!S.commits) { body.innerHTML = '<ul class="commits" aria-busy="true"><li class="commit"><span class="who">Reading the commits…</span></li></ul>'; return; }
    if (!S.commits.length) { body.innerHTML = '<p class="empty">No commits.</p>'; return; }
    let list = body.querySelector('ul.commits:not([aria-busy])');
    const key = `${S.repo}\n${S.branch}`;
    if (!list || list.dataset.key !== key) {
      body.innerHTML = '';
      list = document.createElement('ul');
      list.className = 'commits'; list.dataset.key = key; list.setAttribute('aria-label', `Commits on ${S.branch}`);
      body.append(list);
    }
    const shown = [...list.children].map((row) => row.dataset.sha);
    const wanted = S.commits.map((c) => c.sha);
    const at = shown.length ? wanted.indexOf(shown[0]) : -1;
    if (at >= 0 && wanted.slice(at, at + shown.length).join() === shown.join()) {
      // the shown rows are still in order: the new ones go above, the oldest past KEPT go
      const first = list.firstChild;
      for (const c of S.commits.slice(0, at)) list.insertBefore(commitRow(c), first);
      while (list.children.length > wanted.length) list.lastChild.remove();
    } else {
      list.replaceChildren(...S.commits.map(commitRow));
    }
    S.arrived.clear();
  }

  let lastView = null;
  function render() {
    const active = document.activeElement;
    const focused = active?.id === 'branch-filter' ? { id: active.id, start: active.selectionStart } : null;
    let head = app.querySelector(':scope > header'), body = app.querySelector(':scope > main');
    if (!head) { app.innerHTML = '<header></header><main></main>'; head = app.firstChild; body = app.lastChild; }
    head.outerHTML = header();
    body.dataset.view = S.view;
    if (S.view === 'repos') body.innerHTML = reposBody();
    else if (S.view === 'branches') body.innerHTML = branchesBody();
    else { if (lastView !== 'commits') body.innerHTML = ''; commitsBody(body); }
    lastView = S.view;
    if (focused) { const input = document.getElementById(focused.id); input?.focus(); input?.setSelectionRange(focused.start, focused.start); }
  }
  function renderLive() {
    const live = app.querySelector('.live');
    if (!live) return;
    live.dataset.state = S.live.state;
    live.querySelector('.live-text').textContent = liveText();
  }
  // a check that answered: the dot marks it
  function tick() {
    const live = app.querySelector('.live');
    if (!live) return;
    live.classList.remove('tick'); void live.offsetWidth; live.classList.add('tick');
  }
  function focusFirst() { requestAnimationFrame(() => app.querySelector('main .tile, main .sha')?.focus({ preventScroll: true })); }
  // the times say how long ago, so they are read again as time passes
  setInterval(() => {
    for (const t of app.querySelectorAll('time[datetime]')) t.textContent = ago(t.getAttribute('datetime'));
    if (S.view === 'commits') renderLive();
  }, 1000);

  // --- what you do ---------------------------------------------------------------
  app.addEventListener('click', (e) => {
    const target = e.target.closest('button');
    if (!target) return;
    if (target.dataset.go === 'repos' && S.view !== 'repos') showRepos();
    else if (target.dataset.go === 'branches' && S.view !== 'branches') openRepo(S.repo);
    else if (target.dataset.repo) openRepo(target.dataset.repo);
    else if (target.dataset.branch) openBranch(S.repo, target.dataset.branch);
    else if (target.id === 'see-more') { S.showAll = true; render(); app.querySelector('#rest .tile, #branch-filter')?.focus(); }
    else if (target.id === 'see-less') { S.showAll = false; S.branchFilter = ''; render(); app.querySelector('#see-more')?.focus(); }
    else if (target.dataset.url) request('ui/open-link', { url: target.dataset.url }).catch(() => {});
    else if (target.id === 'expand') expand();
  });
  app.addEventListener('input', (e) => {
    if (e.target.id === 'branch-filter') { S.branchFilter = e.target.value; render(); }
  });
  document.addEventListener('keydown', (e) => {
    if (e.key === 'Escape') {
      if (e.target.id === 'branch-filter' && S.branchFilter) { S.branchFilter = ''; render(); return; }
      if (S.view !== 'repos') { e.preventDefault(); up(); }
    }
  });
  async function expand() {
    try { const result = await request('ui/request-display-mode', { mode: 'fullscreen' }); applyContext({ displayMode: result?.mode }); }
    catch { /* the host kept the view as it is */ }
    render();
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
  if (!document.documentElement.dataset.theme && window.matchMedia?.('(prefers-color-scheme: dark)').matches)
    document.documentElement.dataset.theme = 'dark';
  render();

  (async () => {
    try {
      const result = await request('ui/initialize', {
        appInfo: { name: 'tinyactors-support repositories', version: '1' },
        appCapabilities: { availableDisplayModes: ['inline', 'fullscreen'] }, protocolVersion: PROTOCOL });
      applyContext(result?.hostContext);
      notify('ui/notifications/initialized', {});
    } catch (error) { S.reposError = `The host did not start the app: ${error.message}`; render(); return; }
    render();
    // the repositories are read whatever the tool was: the way back up needs them
    if (!S.repos) loadRepos();
  })();
})();
