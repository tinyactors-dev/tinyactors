import './verify-icon.js';
import { present, text } from '../lib/presentation.js';
import { chartModel } from '../lib/charts.js';
import { CONDITION } from '../lib/colors.js';
import { placeOf } from '../lib/scene.js';

// <verify-story>: a broken promise as a person reads it. Its order follows
// the questions they open it with:
//   1. the contradiction: the two facts the promise judged, side by side, each with who saw it;
//   2. the decision: the step that drew the wrong conclusion, its guard and the value that drove it, beside what
//      the other transitions out of that state needed;
//   3. the story: one lane per place (phone, desktop, server, site), one item per exchange between parts, the
//      chosen faults loudest; steps of one moment fold into that moment.
// Tapping a moment or item moves the canvas there; play tells the story moment by moment; a person's own
// choice offers to act in that person's place. Event data expands in place.
// It reads the finding's `story` (the server's; see AGENTS.md, "finding").
//   tell(finding, store)   close()   Events: `step` { step, actor }, `close`, `take` { actor }.
const PACE = 1400;

// mm:ss of simulated time, the way a person reads a clock
const clock = (ms) => `${Math.floor(ms / 60000)}:${String(Math.floor((ms % 60000) / 1000)).padStart(2, '0')}`;
const later = (ms) => (ms >= 60000 ? `${Math.round(ms / 60000)} min` : `${Math.round(ms / 1000)} s`);
// keys that only route a message: they become the arrow, not fields
const ENVELOPE = new Set(['via', 'sender', 'from', 'id', 'ref', 'caller', 'address', 'sid', 'sendid']);
const plumbing = (v) => typeof v === 'string' && /^(tinyactors|https?):\/\//.test(v);
// what a monitor promises, in its chart's own words: its first comment of some length
async function promised(store, name) {
  const source = await store.chartSource(name).catch(() => '');
  const doc = new DOMParser().parseFromString(source, 'application/xml');
  const walker = doc.createTreeWalker(doc, NodeFilter.SHOW_COMMENT);
  for (let n = walker.nextNode(); n; n = walker.nextNode()) if (n.data.trim().length > 60) return n.data.replace(/\s+/g, ' ').trim();
  return '';
}
const el = (tag, cls, text) => { const e = document.createElement(tag); if (cls) e.className = cls; if (text !== undefined) e.textContent = text; return e; };
const icon = (name, cls) => { const i = document.createElement('verify-icon'); i.setAttribute('name', name); if (cls) i.className = cls; return i; };

class VerifyStory extends HTMLElement {
  connectedCallback() {
    this.hidden = true;
    this.innerHTML = `<header><verify-icon name="shield-alert" class="mark"></verify-icon><b class="promise"></b>
      <button type="button" class="again" title="Play the story" aria-label="Play the story"><verify-icon name="play"></verify-icon></button>
      <button type="button" class="x" title="Close" aria-label="Close"><verify-icon name="x"></verify-icon></button></header>
      <div class="body"><p class="promises"></p><section class="facts"></section><section class="decision"></section><section class="lanes"></section><ol class="moments"></ol></div>`;
    this.querySelector('.x').addEventListener('click', () => this.close());
    this.addEventListener('wheel', (e) => e.stopPropagation(), { passive: true });
    for (const t of ['pointerdown', 'pointermove', 'pointerup']) this.addEventListener(t, (e) => e.stopPropagation());
    this.querySelector('.again').addEventListener('click', () => (this.timer ? this.#stop() : this.#play(0)));
  }
  get isOpen() { return !this.hidden; }

  tell(finding, store) {
    this.finding = finding; this.store = store;
    const story = finding.story;
    this.querySelector('.promise').textContent = finding.promise;
    const promises = this.querySelector('.promises'); promises.textContent = '';
    promised(store, finding.promise).then((text) => { if (this.finding === finding) promises.textContent = text; });
    if (!story) { this.querySelector('.facts').replaceChildren(el('p', 'message', finding.message ?? '')); this.hidden = false; return; }
    this.story = story;
    this.exchanges = new Map(story.exchanges.map((e) => [e.id, e]));
    this.#lanes();
    this.#facts();
    this.#decision();
    this.#moments();
    this.hidden = false;
    this.#go(0, { quiet: true });
  }
  close() { this.#stop(); if (!this.hidden) { this.hidden = true; this.dispatchEvent(new CustomEvent('close')); } }

  // ── names and entities ──
  #actor(id) { return this.store.actors.get(String(id)); }
  #name(id) { return this.#actor(id)?.name ?? this.story.participants.find((p) => p.actor === id)?.name ?? `#${id}`; }
  #iconOf(id) {
    const a = this.#actor(id);
    const group = a?.group ?? this.story.participants.find((p) => p.actor === id)?.group;
    return this.store.look(this.store.part(group)).icon;
  }
  // the lane a participant runs in: the place its name says (phone, desktop), else its part
  #lane(id) {
    const p = this.story.participants.find((x) => x.actor === id);
    const name = p?.name ?? this.#name(id);
    return placeOf(name) || p?.group || name;
  }
  #who(id) {
    const c = el('span', 'who');
    c.append(icon(this.#iconOf(id)), el('span', '', this.#name(id)));
    c.title = this.#name(id);
    return c;
  }
  // a revision as the version a device pressed; a slug as the post it names; anything else as itself
  #value(v) {
    if (typeof v === 'string') {
      const e = this.story.entities?.[v];
      if (e && !e.device) { const c = el('span', 'entity made'); c.append(icon('server'), el('span', '', `${e.key} as the server made it${e.text ? ` from ${e.text}'s text` : ''}`), el('code', 'hash', v.slice(0, 7))); c.title = v; return c; }
      if (e) {
        const c = el('span', 'entity');
        c.append(icon(e.device === 'phone' ? 'smartphone' : e.device === 'desktop' ? 'laptop' : 'git-commit-horizontal'), el('span', '', `${e.key} as ${e.device} pressed it at ${clock(e.at)}`), el('code', 'hash', v.slice(0, 7)));
        c.title = v;
        return c;
      }
      if (/^[0-9a-f]{12,}$/i.test(v)) { const c = el('span', 'entity', v.slice(0, 7)); c.title = v; return c; }
      return el('span', 'val', v.length > 60 ? `${v.slice(0, 57)}…` : v);
    }
    if (v === null || v === undefined) return el('span', 'val dim', 'nothing');
    if (typeof v !== 'object') return el('span', 'val', String(v));
    if (Array.isArray(v) && v.length <= 4 && v.every((x) => typeof x !== 'object')) { const box = el('span', 'list'); for (const x of v) box.append(this.#value(x)); return box; }
    const n = Array.isArray(v) ? v.length : Object.keys(v).length;
    return el('span', 'val dim', Array.isArray(v) ? `${n} item${n === 1 ? '' : 's'}` : `${n} field${n === 1 ? '' : 's'}`);
  }
  // an event's data as named fields, its envelope left out; nested values open on demand
  #fields(data, depth = 0) {
    const box = el('span', 'fields');
    if (data === null || typeof data !== 'object') { if (data !== undefined) box.append(this.#value(data)); return box; }
    for (const [k, v] of Object.entries(data)) {
      if (ENVELOPE.has(k) || plumbing(v) || k === 'markdown' || k === 'body' && depth > 0) continue;
      const f = el('span', 'field');
      f.append(el('i', '', k));
      if (v && typeof v === 'object' && !Array.isArray(v) && depth < 1 && Object.keys(v).length && Object.keys(v).length <= 6) f.append(this.#fields(v, depth + 1));
      else f.append(this.#value(v));
      box.append(f);
    }
    return box;
  }
  // the identities a step's data carries (revisions, commits), so a moment says which version it moves
  #identities(data) {
    const out = new Set();
    const walk = (v, k, depth) => {
      if (depth > 3 || out.size >= 3) return;
      if (typeof v === 'string' && (/^[0-9a-f]{12,}$/i.test(v) || /^(revision|commit|publishedRevision)$/.test(k ?? '') && v.length < 40)) out.add(v);
      else if (v && typeof v === 'object') for (const [kk, x] of Object.entries(v)) if (kk !== 'markdown' && !ENVELOPE.has(kk)) walk(x, kk, depth + 1);
    };
    walk(data, '', 0);
    return [...out];
  }
  #payload(value, actor) {
    const d = el('details', 'payload');
    d.append(el('summary', '', 'Event data'));
    // A long story can contain many copies of the same event.
    // Build each field tree only if somebody opens it.
    d.addEventListener('toggle', () => {
      if (!d.open || d.childElementCount > 1) return;
      const group = this.#actor(actor)?.group ?? this.story.participants.find(p => p.actor === actor)?.group;
      d.insertAdjacentHTML('beforeend', present(value, this.store.part(group)?.meta));
    });
    return d;
  }

  // ── 1. the contradiction ──
  // what the site serves of one post: its revision, whose text that is and whose pictures it shows
  // ("orders at e7a466d, desktop's text with phone's image"), from the revisions the devices pressed
  #serves(slug, rev, images) {
    const line = el('div', 'serves');
    line.append(el('span', '', `serves ${slug} at`), el('code', 'hash', rev.slice(0, 7)));
    const entities = Object.values(this.story.entities ?? {});
    const text = this.story.entities?.[rev]?.device ?? this.story.entities?.[rev]?.text;
    const pictures = [...new Set(Object.values(images ?? {}).map((i) => entities.find((e) => Object.values(e.images ?? {}).includes(i?.sha256))?.device ?? '?'))];
    if (text || pictures.length) {
      const whose = [text ? `${text}'s text` : 'text nobody pressed', ...pictures.map((d) => d === '?' ? 'an image nobody pressed' : `${d}'s image`)];
      line.append(el('span', `origin${pictures.some((d) => d !== text) ? ' mixed' : ''}`, `(${whose[0]}${whose.length > 1 ? ` with ${whose.slice(1).join(', ')}` : ''})`));
    }
    line.title = rev;
    return line;
  }
  #facts() {
    const box = this.querySelector('.facts');
    const cards = this.story.facts.map((f) => {
      const card = el('div', `fact ${f.told ? 'told' : 'true'}`);
      // what a person was told (an outcome, a message), what they asked for themselves, or what is so
      card.append(el('span', 'tag', f.told ? (f.data.outcome || f.data.message ? 'was told' : 'asked for') : 'is true'));
      if (f.actor) card.append(this.#who(f.actor));
      const what = el('div', 'what');
      const { outcome, message, revision, device, status, ...rest } = f.data;
      if (outcome) what.append(el('b', `outcome ${outcome}`, outcome));
      if (message) what.append(el('span', 'quote', `“${message}”`));
      if (f.kind === 'live') what.append(el('span', '', `serves ${f.key}`));
      else if (f.kind === 'commit' && rest.revisions) for (const [slug, rev] of Object.entries(rest.revisions)) what.append(this.#serves(slug, rev, rest.images?.[slug]));
      else if (!outcome) what.append(el('span', '', `${f.kind} ${f.key ?? ''}`));
      if (revision) { what.append(el('span', 'dim', 'at')); what.append(this.#value(revision)); }
      const shown = Object.fromEntries(Object.entries(rest).filter(([k]) => k !== 'images' && k !== 'author' && !(f.kind === 'commit' && ['revisions', 'slugs', 'by'].includes(k))));
      if (Object.keys(shown).length) what.append(this.#fields(shown));
      card.append(what, el('time', '', clock(f.at)));
      card.addEventListener('click', () => this.#show(f.step, f.actor));
      return card;
    });
    const vs = el('span', 'vs'); vs.append(icon('equal-not'));
    box.replaceChildren(...(cards.length === 2 ? [cards[0], vs, cards[1]] : cards));
  }

  // ── 2. the decision ──
  #decision() {
    const box = this.querySelector('.decision');
    const d = this.story.decisive;
    if (!d) { box.replaceChildren(); return; }
    const render = () => {
      const t = d.transitions?.[0];
      const head = el('div', 'head');
      head.append(icon('git-branch', 'mark'), el('span', 'tag', 'decided here'), this.#who(d.actor));
      const move = el('div', 'move');
      move.append(el('span', 'state', t?.source ?? '?'), icon('arrow-right'), el('span', 'state wrong', (t?.targets ?? []).join(' ') || t?.source), el('span', 'dim', 'on'), el('code', 'event', d.event ?? ''));
      const parts = [head, move];
      const model = chartModel(this.store, d.chart, render);
      const node = model?.byId.get(t?.source);
      const all = (node?.transitions ?? []).filter((x) => x.events?.includes(d.event));
      const ids = (x) => (x.targets ?? []).map((n) => n.id ?? n).join(' '); // a model's targets are its state nodes
      const want = (t?.targets ?? []).join(' ');
      const taken = all.find((x) => ids(x) === want && x.cond) ?? all.find((x) => ids(x) === want);
      if (taken && !taken.cond) { const g = el('div', 'guard'); g.append(el('span', 'tag', 'because'), el('span', 'dim', `it takes every ${d.event} in ${t?.source}, whatever it carries`)); parts.push(g); }
      if (taken?.cond) {
        const g = el('div', 'guard');
        g.append(el('span', 'tag', 'because'), el('code', '', taken.cond));
        parts.push(g);
        // the values the guard read: each `_event.data.x.y` it names, as it was
        const read = el('div', 'read');
        for (const path of [...new Set(taken.cond.match(/_event\.data(?:\.\w+)+/g) ?? [])]) {
          let v = d.data; for (const k of path.split('.').slice(2)) v = v?.[k];
          const f = el('div', 'field'); f.append(el('i', '', path.replace('_event.data.', '')));
          f.append(v && typeof v === 'object' ? this.#fields(v) : this.#value(v));
          read.append(f);
        }
        if (read.children.length) parts.push(read);
      }
      // what the chart would have needed to see: the other ways out of that state on the same event
      const others = all.filter((x) => x !== taken && x.cond && (x.targets ?? []).length);
      if (others.length) {
        const alt = el('div', 'alt');
        alt.append(el('span', 'tag', 'other ways out'));
        for (const x of others.slice(0, 4)) { const r = el('div', 'way'); r.append(icon('corner-down-right'), el('span', 'state', ids(x)), el('span', 'dim', 'if'), el('code', '', x.cond)); alt.append(r); }
        parts.push(alt);
      }
      if (d.changed) parts.push(this.#diff(d.changed));
      if (d.data !== undefined) parts.push(this.#payload(d.data, d.actor));
      box.replaceChildren(...parts);
    };
    render();
    box.onclick = (e) => { if (!e.target.closest('details')) this.#show(d.step, d.actor); };
  }

  // the variables a step changed, before → after
  #diff(changed) {
    const box = el('div', 'diff');
    for (const [k, c] of Object.entries(changed)) {
      const r = el('span', 'change');
      r.append(el('i', '', k));
      if ('before' in c) r.append(this.#value(c.before), icon('arrow-right'));
      else r.append(el('span', 'dim', '='));
      r.append(this.#value(c.after));
      box.append(r);
    }
    return box;
  }

  // ── 3. the story ──
  #lanes() {
    const order = [];
    const add = (id) => { const l = this.#lane(id); if (!order.includes(l)) order.push(l); };
    for (const p of this.story.participants) if (p.kind === 'driver') add(p.actor);
    for (const p of this.story.participants) if (p.kind === 'application') add(p.actor);
    for (const p of this.story.participants) add(p.actor);
    this.laneOrder = order;
    const head = this.querySelector('.lanes');
    head.replaceChildren(...order.map((l) => { const s = el('span', 'lane'); const who = this.story.participants.find((p) => this.#lane(p.actor) === l); s.append(icon(who ? this.#iconOf(who.actor) : 'circle')); s.title = l; return s; }),
      el('span', 'legend', order.join(' · ')));
    head.style.setProperty('--lanes', order.length);
  }
  #laneX(id) { return this.laneOrder.indexOf(this.#lane(id)); }
  // the lanes' strip for one item: a dot on its actor's lane, an arrow to each part it asked
  #strip(row) {
    const n = this.laneOrder.length; const w = 20;
    const svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
    svg.setAttribute('viewBox', `0 0 ${n * w} 20`); svg.setAttribute('width', n * w); svg.setAttribute('height', 20); svg.classList.add('strip');
    const x = (i) => i * w + w / 2;
    for (let i = 0; i < n; i++) { const l = document.createElementNS(svg.namespaceURI, 'line'); Object.entries({ x1: x(i), x2: x(i), y1: 0, y2: 20, class: 'rail' }).forEach(([k, v]) => l.setAttribute(k, v)); svg.append(l); }
    const at = row.actor ? this.#laneX(row.actor) : -1;
    for (const id of row.exchanges ?? []) {
      const e = this.exchanges.get(id); if (!e?.to) continue;
      const to = this.#laneX(e.to); if (to < 0 || to === at) continue;
      const l = document.createElementNS(svg.namespaceURI, 'line');
      Object.entries({ x1: x(at), x2: x(to), y1: 10, y2: 10, class: `arrow${e.faults || e.failed ? ' loud' : ''}` }).forEach(([k, v]) => l.setAttribute(k, v));
      svg.append(l);
    }
    if (at >= 0) { const c = document.createElementNS(svg.namespaceURI, 'circle'); Object.entries({ cx: x(at), cy: 10, r: 4, class: `dot ${row.type}` }).forEach(([k, v]) => c.setAttribute(k, v)); svg.append(c); }
    return svg;
  }

  // one exchange: what was asked of whom, what came back, and what bent it
  #exchange(e, depth = 0) {
    const x = el('div', `exchange${e.faults || e.failed ? ' loud' : ''}`);
    const line = el('div', 'ask');
    line.append(icon('arrow-right', 'dir'), el('code', 'event', e.request.event ?? '?'));
    if (e.to) { line.append(el('span', 'dim', 'to')); line.append(this.#who(e.to)); }
    if (e.answer) {
      line.append(icon('arrow-left', 'dir back'), el('code', `event${e.failed ? ' failed' : ''}`, e.answer.event ?? 'answer'));
      const late = e.answer.at - e.request.at;
      if (late >= 1000) line.append(el('span', 'late', `+${later(late)}`));
    } else if (!e.failed) line.append(el('span', 'dim', 'no answer'));
    for (const f of e.faults ?? []) { const m = el('span', 'fault'); m.append(icon(f === 'refuse' ? 'ban' : f === 'late' ? 'snail' : f === 'lose' ? 'mail-x' : 'zap'), el('span', '', `${e.link} ${f === 'refuse' ? 'refused it' : f === 'late' ? 'held it' : f === 'lose' ? 'lost it' : f}`)); line.append(m); }
    if (e.failed && !e.faults) { const m = el('span', 'fault'); m.append(icon('ban'), el('span', '', `${e.link} refused it`)); line.append(m); }
    x.append(line);
    const data = e.request.data;
    if (data && typeof data === 'object' && Object.keys(data).some((k) => !ENVELOPE.has(k))) x.append(this.#fields(data));
    if (e.delivered?.changed) { const w = el('div', 'there'); w.append(el('span', 'dim', 'there:'), this.#diff(e.delivered.changed)); x.append(w); }
    if (e.answer?.transitions?.length) { const m = el('div', 'moved'); const t = e.answer.transitions[0]; m.append(el('span', 'state', t.source), icon('arrow-right'), el('span', 'state', t.targets.join(' ') || t.source)); x.append(m); }
    if (e.answer?.changed) x.append(this.#diff(e.answer.changed));
    if (e.effects?.length) { const w = el('div', 'there'); w.append(icon('corner-down-right', 'dir'), el('span', 'dim', 'reached')); for (const f of e.effects) { w.append(this.#who(f.actor), el('code', 'event', f.event ?? '?')); } x.append(w); }
    for (const n of e.then ?? []) if (depth < 4 && this.exchanges.get(n)) x.append(this.#exchange(this.exchanges.get(n), depth + 1));
    return x;
  }

  #row(row) {
    const li = el('li', `row ${row.type}${row.step === this.story.decisive?.step ? ' decisive' : ''}${row.within ? ' within' : ''}`);
    li.dataset.step = row.step;
    if ((row.exchanges ?? []).some((id) => { const e = this.exchanges.get(id); return e?.faults || e?.failed || (e?.then ?? []).some((n) => this.exchanges.get(n)?.faults || this.exchanges.get(n)?.failed); })) li.classList.add('bent');
    li.append(this.#strip(row));
    const body = el('div', 'text');
    if (row.type === 'fault') {
      const c = CONDITION[row.value];
      body.append(icon(c?.icon ?? 'zap', 'loud'), el('b', 'loud', `${row.link} turns ${row.value}`));
    } else if (row.type === 'act') {
      body.append(this.#who(row.actor), el('span', 'dim', 'chose'));
      const v = row.choice;
      if (v && typeof v === 'object') { body.append(el('b', '', v.action ?? text(v))); for (const [k, x] of Object.entries(v)) if (k !== 'action') body.append(this.#value(x)); } else body.append(el('b', '', String(v)));
      const take = el('button', 'take'); take.type = 'button'; take.append(icon('hand'), el('span', '', 'do something else')); take.title = `Act in ${this.#name(row.actor)}'s place`;
      take.addEventListener('click', (e) => { e.stopPropagation(); this.dispatchEvent(new CustomEvent('take', { detail: { actor: row.actor, at: row.at } })); });
      if (this.store.mode === 'simulation') body.append(take);
    } else if (row.type === 'operator') {
      body.append(icon('wrench', 'loud'), el('b', 'loud', `${row.application} ${row.action === 'crash' ? 'crashed' : row.action}`), el('span', 'dim', row.from === null || row.from === undefined ? 'with nothing kept' : `back to its snapshot of ${clock(row.from)}`));
    } else if (row.type === 'arrival') {
      const e = this.exchanges.get(row.exchange);
      body.append(this.#who(row.actor), el('span', 'dim', row.delivery ? 'finally gets' : 'finally hears back on'), el('code', 'event', e?.request.event ?? '?'));
      if (e) body.append(el('span', 'late', `+${later(row.at - e.request.at)}`));
    } else {
      body.append(this.#who(row.actor));
      if (row.event) body.append(el('span', 'dim', 'takes'), el('code', 'event', row.event));
      for (const v of this.#identities(row.data)) body.append(this.#value(v));
      const t = row.transitions?.find((x) => x.targets?.length && !x.targets.includes(x.source));
      if (t) { const m = el('span', 'moved'); m.append(el('span', 'state', t.source ?? 'start'), icon('arrow-right'), el('span', 'state', t.targets.join(' '))); body.append(m); }
    }
    li.append(body);
    if (row.type === 'step' || row.type === 'arrival') {
      const more = el('div', 'more');
      if (row.data && typeof row.data === 'object' && !row.exchanges?.length) more.append(this.#fields(row.data));
      for (const id of row.exchanges ?? []) more.append(this.#exchange(this.exchanges.get(id)));
      if (row.changed) more.append(this.#diff(row.changed));
      if (row.quiet?.length) more.append(el('span', 'quiet', `also told ${row.quiet.map((id) => this.exchanges.get(id)?.to).filter(Boolean).map((id) => this.#name(id)).join(', ')}`));
      if (row.data !== undefined) more.append(this.#payload(row.data, row.actor));
      if (more.children.length) li.append(more);
    }
    li.addEventListener('click', (e) => { if (e.target.closest('details, button')) return; e.stopPropagation(); this.#stop(); this.#show(row.step, row.actor); this.#mark(li, true); });
    return li;
  }

  // moments: the rows of one instant, folded to their loudest unless they matter
  #moments() {
    const groups = [];
    for (const row of this.story.rows) { const g = groups.at(-1); if (g && g.at === row.at) g.rows.push(row); else groups.push({ at: row.at, rows: [row] }); }
    this.groups = groups;
    const facts = new Set(this.story.facts.map((f) => f.at));
    const ol = this.querySelector('.moments');
    let before = 0;
    ol.replaceChildren(...groups.map((g, i) => {
      const li = el('li', 'moment');
      li.dataset.i = i;
      const d = el('details');
      const loud = g.rows.some((r) => r.type === 'fault' || r.type === 'operator' || r.step === this.story.decisive?.step || [...(r.exchanges ?? [])].some((id) => this.exchanges.get(id)?.faults || this.exchanges.get(id)?.failed));
      d.open = loud || facts.has(g.at);
      if (loud) li.classList.add('loud');
      const s = el('summary');
      s.append(el('time', '', clock(g.at)));
      if (before && g.at - before >= 60000) s.append(el('span', 'gap', `+${later(g.at - before)}`));
      before = g.at;
      const lead = g.rows.find((r) => r.type === 'fault') ?? g.rows.find((r) => r.type === 'act') ?? g.rows.find((r) => r.type === 'operator') ?? g.rows[0];
      s.append(el('span', 'lead', this.#summary(lead)));
      if (g.rows.length > 1) { const c = el('span', 'count', `+${g.rows.length - 1}`); c.title = `${g.rows.length - 1} more steps in this moment`; s.append(c); }
      s.addEventListener('click', () => { this.#stop(); this.#go(i, { open: false }); });
      const list = el('ol', 'rows');
      // a moment of one fault says it all in its heading
      list.append(...g.rows.filter((r) => !(g.rows.length === 1 && r.type === 'fault')).map((r) => this.#row(r)));
      d.append(s, list);
      li.append(d);
      return li;
    }));
  }
  #summary(r) {
    if (r.type === 'fault') return `${r.link} turns ${r.value}`;
    if (r.type === 'act') {
      const v = r.choice; const what = v && typeof v === 'object' ? Object.values(v).map(text).join(' ') : v;
      const same = this.groups?.find((g) => g.rows.includes(r))?.rows.filter((x) => x.type === 'act' && JSON.stringify(x.choice) === JSON.stringify(v)) ?? [r];
      return `${same.map((x) => this.#name(x.actor)).join(' and ')} chose ${what}`;
    }
    if (r.type === 'operator') return `${r.application} ${r.action}`;
    if (r.type === 'arrival') return `${this.#name(r.actor)} finally hears back`;
    const e = r.exchanges?.length && this.exchanges.get(r.exchanges[0]);
    return e ? `${this.#name(r.actor)} asks ${e.to ? this.#name(e.to) : e.link} ${e.request.event}` : `${this.#name(r.actor)} takes ${r.event ?? 'its start'}`;
  }

  // ── acting on it ──
  #show(step, actor) { if (step) this.dispatchEvent(new CustomEvent('step', { detail: { step, actor } })); }
  // the row being told: its details open; a second tap closes them
  #mark(li, toggle = false) {
    const again = toggle && li?.hasAttribute('now');
    for (const x of this.querySelectorAll('li.row[now]')) x.removeAttribute('now');
    if (li && !again) li.setAttribute('now', '');
  }
  #play(from) {
    this.#stop();
    this.querySelector('.again verify-icon').setAttribute('name', 'pause');
    this.#go(from);
    const next = () => { if (this.index + 1 >= this.groups.length) return this.#stop(); this.#go(this.index + 1); this.timer = setTimeout(next, PACE); };
    this.timer = setTimeout(next, PACE);
  }
  #stop() { clearTimeout(this.timer); this.timer = undefined; this.querySelector('.again verify-icon')?.setAttribute('name', 'play'); }
  #go(i, { quiet = false, open = true } = {}) {
    this.index = i;
    const moments = this.querySelectorAll('.moment');
    moments.forEach((m, n) => { m.toggleAttribute('now', n === i); m.toggleAttribute('told', n <= i); });
    const m = moments[i];
    if (!m) return;
    if (open && !quiet) m.querySelector('details').open = true;
    if (!quiet) m.scrollIntoView({ block: 'nearest', behavior: 'smooth' });
    const g = this.groups[i];
    const lead = g.rows.findLast((r) => r.actor) ?? g.rows.at(-1);
    if (!quiet) { this.#show(lead.step, lead.actor); this.#mark(m.querySelector(`li.row[data-step="${lead.step}"]`)); }
  }
}
customElements.define('verify-story', VerifyStory);
