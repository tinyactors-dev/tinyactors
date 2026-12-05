// What the repository browser draws, as HTML strings from what the chart
// shows (machine.js, `shown`) and the time it is: no DOM, so node tests read
// them as they are. main.js puts them on the page and keeps the commit list's
// rows (a commit that arrives is put above them, so their marks keep running).
import { FIRST_BRANCHES } from './machine.js';
import { esc, inline, parts, preview, render } from './markdown.js';

const FILTER_FROM = 9;        // "See more" shows a filter from this many branches

export function ago(iso, now) {
  if (!iso) return '';
  const seconds = Math.max(0, (now - Date.parse(iso)) / 1000);
  if (seconds < 45) return 'just now';
  if (seconds < 3600) return `${Math.round(seconds / 60)} min ago`;
  if (seconds < 86400) return `${Math.round(seconds / 3600)} h ago`;
  if (seconds < 86400 * 30) return `${Math.round(seconds / 86400)} d ago`;
  if (seconds < 86400 * 365) return `${Math.round(seconds / (86400 * 30.44))} mo ago`;
  return `${Math.round(seconds / (86400 * 365.25))} y ago`;
}
const when = (iso, now) => (iso ? `<time datetime="${esc(iso)}" title="${esc(iso)}">${esc(ago(iso, now))}</time>` : '');
const retryIn = (m, now) => Math.max(1, Math.round((m.retryAt - now) / 1000));

export function liveText(m, now) {
  return m.live === 'live' ? `Live · checked ${m.checkedAt ? ago(m.checkedAt, now) : ''}`
    : m.live === 'paused' ? 'Paused while hidden'
    : m.live === 'unavailable' ? (m.retryAt ? `GitHub did not answer · again in ${retryIn(m, now)} s` : 'Not available')
    : 'Checking…';
}
export function liveShort(m, now) {
  return m.live === 'live' ? 'Live' : m.live === 'paused' ? 'Paused'
    : m.live === 'unavailable' ? (m.retryAt ? `Retry in ${retryIn(m, now)} s` : 'Not available') : 'Checking';
}

function crumbs(m) {
  const here = (level) => (m.view === level ? ' here' : '');
  const trail = [`<button class="crumb${here('repos')}" data-go="repos" ${m.view === 'repos' ? 'aria-current="page"' : ''}>Repositories</button>`];
  if (m.repo && m.view !== 'repos') {
    const name = m.repo.split('/')[1] ?? m.repo;
    trail.push('<span class="sep" aria-hidden="true">/</span>',
      `<button class="crumb${here('branches')}" data-go="branches" title="${esc(m.repo)}" ${m.view === 'branches' ? 'aria-current="page"' : ''}>${esc(name)}</button>`);
  }
  if (m.view === 'commits') {
    const branch = m.branch ?? '…';
    trail.push('<span class="sep" aria-hidden="true">/</span>',
      `<button class="crumb mono${here('commits')}" data-go="commits" title="${esc(branch)}" ${m.open ? '' : 'aria-current="page"'}>${esc(branch)}</button>`);
  }
  if (m.open) trail.push('<span class="sep" aria-hidden="true">/</span>', `<button class="crumb mono crumb-sha" aria-current="page">${esc(m.open.slice(0, 7))}</button>`);
  // on a phone the trail is a back button and the level being looked at
  const parent = m.open ? 'commits' : m.view === 'commits' ? 'branches' : 'repositories';
  const back = m.view === 'repos' ? '' : `<button class="back" data-action="up" aria-label="Back to ${parent}" title="Back to ${parent}">‹</button>`;
  return `${back}<nav class="crumbs" aria-label="Where you are">${trail.join('')}</nav>`;
}

export function header(m, { now, canExpand = false }) {
  const count = m.view === 'repos' && m.repos ? `<span class="count">${m.repos.length}</span>`
    : m.view === 'branches' && m.branches ? `<span class="count">${m.total} ${m.total === 1 ? 'branch' : 'branches'}</span>` : '';
  const live = m.view === 'commits' ? `<span class="live" role="status" data-state="${m.live}"><span class="dot" aria-hidden="true"></span><span class="live-text">${esc(liveText(m, now))}</span><span class="live-short" aria-hidden="true">${esc(liveShort(m, now))}</span></span>` : '';
  const expand = canExpand ? '<button class="btn btn--icon" id="expand" aria-label="Expand" title="Expand">⤢</button>' : '';
  return `<header class="head">${crumbs(m)}${count}${live}${expand}</header>`;
}

function repoTile(r, now) {
  const [owner, name] = r.repo.split('/');
  const badges = [r.private ? '<span class="badge">Private</span>' : '', r.archived ? '<span class="badge">Archived</span>' : ''].join('');
  const foot = [r.language ? esc(r.language) : '', r.defaultBranch ? `<span class="mono">${esc(r.defaultBranch)}</span>` : '',
                r.pushedAt ? `pushed ${when(r.pushedAt, now)}` : ''].filter(Boolean).join(' · ');
  return `<li><button class="tile tile--repo" data-repo="${esc(r.repo)}">
    <span class="tile-title"><span class="name"><span class="owner">${esc(owner)}/</span>${esc(name)}</span></span>
    <span class="tile-text">${esc(r.description ?? '')}</span>
    <span class="tile-foot">${badges}${foot}</span></button></li>`;
}
function branchTile(b, m, now) {
  const badge = b.name === m.defaultBranch ? '<span class="badge badge--accent">Default</span>' : '';
  const foot = [b.sha ? `<span class="mono">${esc(b.sha.slice(0, 7))}</span>` : '', when(b.at, now)].filter(Boolean).join(' · ');
  return `<li><button class="tile tile--branch" data-branch="${esc(b.name)}">
    <span class="tile-title"><span class="name" title="${esc(b.name)}">${esc(b.name)}</span></span>
    <span class="tile-text">${esc(b.message)}</span>
    <span class="tile-foot">${badge}${foot}</span></button></li>`;
}
const skeletons = (n) => `<ul class="tiles" aria-busy="true">${'<li class="skeleton"></li>'.repeat(n)}</ul>`;

export function repos(m, { now }) {
  if (m.reposError && !m.repos) return `<p class="error">${esc(m.reposError)}</p>`;
  if (!m.repos) return skeletons(6);
  if (!m.repos.length) return '<p class="empty">No repositories.</p>';
  return `<ul class="tiles">${m.repos.map((r) => repoTile(r, now)).join('')}</ul>`;
}

export function branches(m, { now }) {
  if (m.branchesError) return `<p class="error">${esc(m.branchesError)}</p>`;
  if (!m.branches) return skeletons(FIRST_BRANCHES);
  if (!m.branches.length) return '<p class="empty">No branches.</p>';
  const tile = (b) => branchTile(b, m, now);
  const first = m.branches.slice(0, FIRST_BRANCHES), rest = m.branches.slice(FIRST_BRANCHES);
  const recent = `<h2 class="label">Recently active</h2><ul class="tiles" id="recent">${first.map(tile).join('')}</ul>`;
  if (!rest.length) return recent;
  if (!m.showAll) return `${recent}<div class="more"><button class="btn btn--secondary" id="see-more" aria-expanded="false">See more (${rest.length})</button></div>`;
  const wanted = m.branchFilter.trim().toLowerCase();
  const shownRest = wanted ? rest.filter((b) => b.name.toLowerCase().includes(wanted)) : rest;
  const filter = m.branches.length >= FILTER_FROM
    ? `<label class="filter"><input id="branch-filter" type="search" placeholder="Filter branches" aria-label="Filter branches" value="${esc(m.branchFilter)}"></label>` : '';
  const capped = m.total > m.branches.length ? `<p class="note">The ${m.branches.length} most recently committed of ${m.total}.</p>` : '';
  return `${recent}<div class="more"><h2 class="label">Other branches</h2><span class="spacer"></span>${filter}
    <button class="btn" id="see-less" aria-expanded="true">See less</button></div>
    <ul class="tiles" id="rest">${shownRest.map(tile).join('') || '<li class="empty">No branch matches.</li>'}</ul>${capped}`;
}

// A row: the whole subject, the start of the body, how long ago; all of it
// one button, the height of a finger at least.
export function commitRow(c, { now }) {
  const start = preview(c.body);
  return `<button class="commit" data-sha="${esc(c.sha)}">
    <span class="subject">${inline(c.subject)}</span>
    <span class="when">${when(c.at, now)}</span>
    ${start ? `<span class="preview">${esc(start)}</span>` : ''}</button>`;
}

// The commits' place before there is a list: reading, refused, empty.
export function commitsPlaceholder(m) {
  if (m.commitsError && !m.commits) return `<p class="error">${esc(m.commitsError)}</p>`;
  if (!m.commits) return '<p class="empty" aria-busy="true">Reading the commits…</p>';
  if (!m.commits.length) return '<p class="empty">No commits.</p>';
  return null;
}

// One commit whole: its subject, when, its body as Markdown, its trailers
// as git wrote them; the newer and older ones a tap away.
export function detail(m, { now }) {
  const at = m.commits.findIndex((c) => c.sha === m.open);
  const c = m.commits[at];
  if (!c) return '';
  const { prose, trailers } = parts(c.body);
  const newer = m.commits[at - 1], older = m.commits[at + 1];
  const utc = c.at ? `${esc(new Date(c.at).toISOString().replace('T', ' ').slice(0, 16))} UTC` : '';
  return `<article class="detail" aria-label="Commit ${esc(c.sha.slice(0, 7))}">
    <div class="detail-nav">
      <button class="btn detail-back" data-action="back">← Commits</button>
      <button class="btn btn--secondary detail-github" data-url="${esc(c.url)}">Open on GitHub</button><span class="spacer"></span>
      <button class="btn" data-action="newer" ${newer ? '' : 'disabled'}>Newer</button>
      <button class="btn" data-action="older" ${older ? '' : 'disabled'}>Older</button>
    </div>
    <h2 class="detail-subject">${inline(c.subject)}</h2>
    <p class="detail-meta">${[when(c.at, now), utc, `<span class="mono detail-sha" title="${esc(c.sha)}">${esc(c.sha.slice(0, 7))}</span>`].filter(Boolean).join(' · ')}</p>
    ${prose ? `<div class="markdown">${render(prose)}</div>` : '<p class="empty">No body.</p>'}
    ${trailers.length ? `<dl class="trailers">${trailers.map(([k, v]) => `<dt>${esc(k)}</dt><dd>${esc(v)}</dd>`).join('')}</dl>` : ''}
  </article>`;
}
