// The soak's public feed (docs/presence.md, "Watching the soak"). The soak
// VM ta-soak POSTs its progress here, signed with HMAC-SHA-256 under
// SOAK_WATCH_KEY (tools/soak/lib/publish.mjs); this server checks the
// signature and every field, keeps what a viewer needs to start from, and
// fans each event out to the viewers of tinyactors.dev/watch/. Nothing a
// viewer sends reaches the soak VM.
import crypto from 'node:crypto';

export const MAX_BODY = 2 * 1024 * 1024;
const WINDOW = 120_000;  // ms a push's time may differ from this server's
const RUNS = 50;         // ledger rows kept
const SERIES = 60;       // completed runs whose curves a viewer can open
const SAMPLES = 4000;    // samples of one run (a 60 minute run at 1 s)

const SAMPLE = ['t', 'actors', 'actorsCap', 'hibernated', 'storeEntries', 'lifetimes', 'spawned', 'spawnRate',
  'deliveredRate', 'regionBytes', 'allocatedBytes', 'allocatedPeak', 'rssBytes', 'jsHeapBytes', 'v8HeapBytes',
  'spawnUs', 'missUs', 'probeMs', 'faults', 'errors'];

const num = (v) => typeof v === 'number' && Number.isFinite(v);
const bool = (v) => typeof v === 'boolean';
const matches = (pattern) => (v) => typeof v === 'string' && pattern.test(v);
const text = (max) => (v) => typeof v === 'string' && v.length <= max && !/[\u0000-\u001f\u007f]/.test(v);
const isID = matches(/^[A-Za-z0-9._-]{1,80}$/);
const isSHA = matches(/^[A-Za-z0-9._-]{1,40}$/);
const isProfile = matches(/^[a-z0-9-]{1,40}$/);
const isStream = (v) => v === 'main' || v === 'release';
const isVersion = matches(/^\d{1,4}\.\d{1,4}\.\d{1,4}(?:-[0-9A-Za-z.-]{1,40})?$/);
const isTime = (v) => typeof v === 'string' && v.length <= 40 && /^\d{4}-\d\d-\d\dT[\d:.]+Z$/.test(v) && Number.isFinite(Date.parse(v));

// Only the keys of `spec`, each passing its check; null when a required key
// is missing or any present value fails. A null value counts as missing.
function shape(object, spec, required = []) {
  if (!object || typeof object !== 'object' || Array.isArray(object)) return null;
  const out = {};
  for (const [key, ok] of Object.entries(spec)) {
    const value = object[key];
    if (value === undefined || value === null) {
      if (required.includes(key)) return null;
      continue;
    }
    if (!ok(value)) return null;
    out[key] = value;
  }
  return out;
}

const list = (value, max, item) => {
  if (!Array.isArray(value) || value.length > max) return null;
  const out = value.map(item);
  return out.includes(null) ? null : out;
};

const SAMPLE_SPEC = Object.fromEntries(SAMPLE.map((key) => [key, num]));
const sample = (value) => shape(value, SAMPLE_SPEC, ['t']);
const samples = (value) => list(value, SAMPLES, sample);

const RUN_SPEC = { id: isID, sha: isSHA, stream: isStream, profile: isProfile, label: text(160), shortLabel: text(80), startedAt: isTime };
const run = (value) => shape(value, { ...RUN_SPEC, targetDuration: num, population: num }, ['id', 'sha', 'profile']);

const check = (value) => shape(value, { name: text(80), ok: bool, detail: text(200) }, ['name', 'ok']);
function record(value) {
  const out = shape(value, {
    ...RUN_SPEC, ok: bool, finishedAt: isTime,
    ...Object.fromEntries(['duration', 'lifetimes', 'spawned', 'regionMB', 'jsHeapMB', 'rssMB',
      'earlySpawnUs', 'lateSpawnUs', 'earlyMissUs', 'lateMissUs'].map((key) => [key, num])),
  }, ['id', 'sha', 'profile', 'ok']);
  if (!out) return null;
  const checks = list(value.checks ?? [], 20, check);
  return checks ? { ...out, checks } : null;
}

function status(value) {
  const out = shape(value, {
    sha: isSHA, release: isVersion, paused: bool, durationSec: num, intervalSec: num,
    nextRunAt: isTime, nextProfile: isProfile, nextStream: isStream,
  }, ['sha']);
  if (!out) return null;
  if (value.totals != null) {
    out.totals = shape(value.totals, { runs: num, passed: num, failed: num });
    if (!out.totals) return null;
  }
  if (value.host != null) {
    out.host = shape(value.host, { hostname: text(64), cpus: num, totalMemMB: num });
    if (!out.host) return null;
  }
  return out;
}

const withSeries = (value, head) => {
  if (value == null) return { ok: true, value: null };
  const first = head(value.run);
  const rest = samples(value.samples);
  return first && rest ? { ok: true, value: { run: first, samples: rest } } : { ok: false };
};

/** The message with only the fields and values the feed allows, or null. */
export function clean(message) {
  if (!message || typeof message !== 'object') return null;
  switch (message.t) {
    case 'state': {
      const s = status(message.status);
      const runs = list(message.runs, RUNS, record);
      const latest = withSeries(message.latest, record);
      const active = withSeries(message.active, run);
      return s && runs && latest.ok && active.ok ? { t: 'state', status: s, runs, latest: latest.value, active: active.value } : null;
    }
    case 'status': {
      const s = status(message.status);
      return s ? { t: 'status', status: s } : null;
    }
    case 'start': {
      const r = run(message.run);
      return r ? { t: 'start', run: r } : null;
    }
    case 'sample': {
      const s = sample(message.s);
      return isID(message.id) && s ? { t: 'sample', id: message.id, s } : null;
    }
    case 'end': {
      const r = record(message.run);
      const s = samples(message.samples);
      return r && s ? { t: 'end', run: r, samples: s } : null;
    }
    case 'abort':
      return isID(message.id) ? { t: 'abort', id: message.id } : null;
    default:
      return null;
  }
}

/**
 * The push's `{t, s}` when its signature header holds for `body`, its time
 * is within WINDOW of now, and it is not older than (or the same as) the
 * last one accepted; else null.
 */
export function verify(key, header, body, last, now = Date.now()) {
  const match = /^t=(\d{1,15}),s=([0-9a-f]{64})$/.exec(header ?? '');
  if (!match) return null;
  const t = Number(match[1]);
  const s = match[2];
  if (Math.abs(now - t) > WINDOW || t < last.t || s === last.s) return null;
  const expected = crypto.createHmac('sha256', key).update(`${t}.${body}`).digest();
  return crypto.timingSafeEqual(expected, Buffer.from(s, 'hex')) ? { t, s } : null;
}

/** What viewers start from, kept up to date by each clean message. */
export class Feed {
  constructor() {
    this.state = null;
    this.series = new Map(); // run id -> {run, samples}, the newest last
  }

  // 'fresh' when there is no state to apply it to (the publisher then sends
  // its state), 'skip' when it changes nothing (a sample already seen), else 'ok'.
  apply(message) {
    if (message.t === 'state') {
      const { status, runs, latest, active } = message;
      this.state = { status, runs, latest, active };
      if (latest) this.#keep(latest);
      return 'ok';
    }
    const state = this.state;
    if (!state) return 'fresh';
    switch (message.t) {
      case 'status':
        state.status = message.status;
        return 'ok';
      case 'start':
        state.active = { run: message.run, samples: [] };
        return 'ok';
      case 'sample': {
        const active = state.active;
        if (active?.run.id !== message.id) return 'skip';
        if (active.samples.length && active.samples.at(-1).t >= message.s.t) return 'skip';
        if (active.samples.length >= SAMPLES) return 'skip';
        active.samples.push(message.s);
        return 'ok';
      }
      case 'end':
        state.runs = [message.run, ...state.runs.filter((r) => r.id !== message.run.id)].slice(0, RUNS);
        state.latest = { run: message.run, samples: message.samples };
        state.active = null;
        this.#keep(state.latest);
        return 'ok';
      case 'abort':
        if (state.active?.run.id === message.id) state.active = null;
        return 'ok';
      default:
        return 'skip';
    }
  }

  welcome() {
    return this.state ? { t: 'state', ...this.state } : { t: 'waiting' };
  }

  lookup(id) {
    const found = this.series.get(id);
    return found ? { t: 'series', id, ...found } : { t: 'series', id, missing: true };
  }

  #keep(entry) {
    this.series.delete(entry.run.id);
    this.series.set(entry.run.id, entry);
    while (this.series.size > SERIES) this.series.delete(this.series.keys().next().value);
  }
}
