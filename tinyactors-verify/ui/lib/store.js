// The world as the server reports it (AGENTS.md, "The server's protocol"):
// /api/world once, then /api/stream?snapshot=1. Every piece of the picture reads it and
// listens to its events: `world` (read anew), `step`, `actor`, `ended`,
// `link`, `observation`, `finding`, `clock`, `choice`, `chosen`, `command`, `connection`.
import { KIND } from './colors.js';

const source = new URLSearchParams(location.search).get('source');
const prefix = ['live', 'fuzz'].includes(source) ? '/' + source : '';
const api = path => prefix + '/api/' + path;

const KEEP = 4000; // steps kept for causes and the timeline

export class Store extends EventTarget {
  parts = new Map(); // name -> { name, kind, meta, chart?, watches? }
  links = new Map(); // id -> { id, from, to, type, actor, condition, conditions }
  actors = new Map(); // id -> { id, chart, group, parent, configuration, ended, last, heat }
  charts = {};
  steps = new Map();
  stepList = [];
  findings = [];
  kept = [];
  observations = [];
  conditionChanges = [];
  choices = new Map();
  clock = { now: 0, running: false, speed: 1 };
  name = '';
  online = false;

  emit(type, detail) { this.dispatchEvent(new CustomEvent(type, { detail })); }

  async load() {
    this.#replace(await (await fetch(api('world'))).json());
  }

  // The snapshot and subsequent changes arrive in order on one stream,
  // including after a disconnect or a change of seed.
  #replace(w) {
    if (!w.name) throw new Error(w.error || 'Source unavailable');
    this.mode = w.mode;
    this.presentation = w.presentation ?? {};
    this.readableSystems = new Set(w.readableSystems ?? []);
    this.boundary = w.boundary ?? [];
    this.sources = w.sources ?? [];
    this.seed = w.seed;
    this.episodes = w.episodes;
    this.name = w.name ?? '';
    this.parts.clear(); this.links.clear(); this.actors.clear();
    this.steps.clear(); this.stepList = []; this.findings = [...(w.findings ?? [])]; this.observations = []; this.conditionChanges = []; this.choices.clear();
    this.kept = this.mode === 'simulation' ? w.kept ?? [] : [];
    for (const q of w.choices ?? []) this.choices.set(q.id, q); // questions open before we connected
    this.taken = new Set((w.taken ?? []).map(String)); // the drivers a person acts for
    const add = (list, kind) => { for (const p of list ?? []) this.parts.set(p.name, { ...p, kind, meta: p.meta ?? {} }); };
    add(w.applications, 'application'); add(w.processors, 'processor'); add(w.drivers, 'driver'); add(w.monitors, 'monitor'); add(w.observers, 'verify'); // watch mode's observers are Verify's own machinery
    for (const l of w.links ?? []) {
      this.links.set(l.id, { ...l });
      // a link's id may be a part's name too (link `site` to processor `site`): its part is keyed apart
      this.parts.set(`link:${l.id}`, { name: l.id, kind: 'link', meta: l.meta ?? {}, link: l.id });
    }
    this.charts = w.charts ?? {};
    for (const a of w.recentActors ?? []) this.#actor(a);
    for (const a of w.actors ?? []) this.#actor(a);
    for (const step of w.recent ?? []) {
      this.steps.set(step.id, step);
      this.stepList.push(step);
      const actor = this.actors.get(step.actor);
      if (actor) actor.last = step;
    }
    this.observations = w.observations ?? [];
    if (w.clock) this.clock = w.clock;
    this.emit('world');
  }

  #actor(a) {
    // a link's actor (the link's `actor`) has the link's id as its group; it belongs to the link's part
    const link = [...this.links.values()].find((l) => String(l.actor) === String(a.id));
    if (link) a = { ...a, group: `link:${link.id}` };
    if (!this.parts.has(a.group)) this.parts.set(a.group, { name: a.group, kind: a.group === 'verify' ? 'verify' : 'application', meta: {} });
    const known = this.actors.get(a.id);
    const actor = Object.assign(known ?? { heat: 0, born: performance.now() }, a, { configuration: a.configuration ?? known?.configuration ?? [] });
    this.actors.set(a.id, actor);
    return actor;
  }

  connect() {
    this.source?.close();
    this.source = new EventSource(api('stream?snapshot=1'));
    this.source.onerror = () => { this.online = false; this.emit('connection', false); };
    this.source.onmessage = (e) => { try { this.#on(JSON.parse(e.data)); } catch (error) { console.error('verify: stream', error); } };
  }

  #on(m) {
    switch (m.type) {
      case 'step': {
        this.steps.set(m.id, m);
        this.stepList.push(m);
        if (this.stepList.length > KEEP) this.steps.delete(this.stepList.shift().id);
        const actor = this.actors.get(m.actor) ?? this.#actor({ id: m.actor, chart: m.chart, group: 'verify' });
        // the step that ends an actor leaves it in no state: it stays in the final state it entered
        if (m.configuration) actor.configuration = m.configuration.length ? m.configuration : (m.entered ?? []).slice(-1);
        actor.last = m; // the picture warms it when it shows the step (theater.js)
        if (m.at !== undefined && m.at > this.clock.now) this.clock.now = m.at;
        return this.emit('step', m);
      }
      case 'actor': return this.emit('actor', this.#actor(m));
      case 'ended': { const a = this.actors.get(m.id); if (a) a.ended = m.at ?? this.clock.now; return this.emit('ended', m); }
      case 'link': {
        const link = this.links.get(m.id);
        if (link) link.condition = m.condition;
        this.conditionChanges.push(m);
        return this.emit('link', m);
      }
      case 'observation': this.observations.push(m); if (this.observations.length > KEEP) this.observations.shift(); return this.emit('observation', m);
      case 'finding': this.findings.push(m); return this.emit('finding', m);
      case 'data': {
        // an actor's data model, streamed when a step changed it; `changed` remembers when each variable did
        const actor = this.actors.get(m.actor);
        if (!actor) return;
        actor.variables = m.variables;
        actor.changed ??= {};
        for (const name of m.changed ?? []) actor.changed[name] = { at: performance.now(), step: m.step };
        return this.emit('data', m);
      }
      case 'clock': this.clock = { ...this.clock, ...m }; return this.emit('clock', this.clock);
      case 'choice': this.choices.set(m.id, m); return this.emit('choice', m);
      case 'chosen': this.choices.delete(m.id); return this.emit('chosen', m);
      case 'turn': return this.emit('turn', m); // `clock.step`'s turn has streamed all its steps
      case 'snapshot':
        this.#replace(m.world);
        if (!this.online) { this.online = true; this.emit('connection', true); }
        return;
    }
  }

  // What part an actor, a link or a name belongs to, and how it looks.
  part(name) { return this.parts.get(name); }
  look(part) {
    const kind = KIND[part?.kind] ?? KIND.verify;
    return { fill: part?.meta?.['svg:fill'] ?? kind.fill, icon: part?.meta?.['v:icon'] ?? kind.icon, title: part?.meta?.['html:title'] ?? part?.name };
  }

  async commands() {
    try { return await (await fetch(api('commands'))).json(); } catch { return []; }
  }
  // A chart's SCXML source, fetched once by its hash (the server says the browser may keep it for good).
  #sources = new Map();
  chartSource(name) {
    const hash = this.charts[name]?.hash;
    if (!hash) return Promise.reject(new Error(`no chart ${name}`));
    if (!this.#sources.has(hash)) this.#sources.set(hash, fetch(`${prefix}/api/charts/${hash}`).then((r) => (r.ok ? r.json() : Promise.reject(new Error(r.statusText)))).then((c) => c.source));
    return this.#sources.get(hash);
  }
  // A finding whole (its path, explanation and story): /api/world lists summaries, a live one streams whole.
  async finding(i = this.findings.length - 1) {
    const f = this.findings[i];
    if (!f || f.story) return f;
    const whole = await fetch(`${prefix}/api/findings/${i}`).then((r) => (r.ok ? r.json() : f)).catch(() => f);
    if (this.findings[i] === f) this.findings[i] = whole;
    return whole;
  }

  async replayFinding(id) {
    if (this.mode !== 'simulation') throw new Error('Replay is available in Simulation only');
    // The stream can deliver the replacement world before the HTTP response.
    const controller = new AbortController();
    const world = new Promise(resolve => this.addEventListener('world', resolve, { once: true, signal: controller.signal }));
    let timer;
    try {
      const answer = await this.run('finding.open', { id });
      if (!answer.ok) throw new Error(answer.error || 'Could not replay this finding');
      await Promise.race([world, new Promise((_, reject) => {
        timer = setTimeout(() => reject(new Error('Waiting for replay timed out. Reconnect and try again.')), 15000);
      })]);
    } finally {
      clearTimeout(timer);
      controller.abort();
    }
  }

  async run(name, args = {}) {
    const res = await fetch(api('command'), { method: 'POST', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ name, args }) });
    const answer = await res.json().catch(() => ({ ok: false, error: res.statusText }));
    if (answer.ok && /^(driver|processor)\.(take|release)$/.test(name)) {
      if (name.endsWith('.take')) this.taken.add(String(args.actor));
      else this.taken.delete(String(args.actor));
    }
    this.emit('command', { name, args, answer });
    return answer;
  }
}
