// Publishes the soak's progress to the public watch relay: the presence
// server on ta-presence, which fans it out to tinyactors.dev/watch/
// (website/docs/presence.md, "Watching the soak"). Nothing reaches into this
// VM: it POSTs each event, signed with HMAC-SHA-256 under SOAK_WATCH_KEY,
// one at a time. Only the fields below leave it: no logs, host name, load
// or updater state. The relay checks the fields again.

import crypto from 'node:crypto';
import { downsample } from './history.mjs';

const SAMPLE = ['t', 'actors', 'actorsCap', 'hibernated', 'storeEntries', 'lifetimes', 'spawned', 'spawnRate',
  'deliveredRate', 'regionBytes', 'allocatedBytes', 'allocatedPeak', 'rssBytes', 'jsHeapBytes', 'v8HeapBytes',
  'spawnUs', 'missUs', 'probeMs', 'faults', 'errors'];
const RUN = ['id', 'sha', 'stream', 'profile', 'label', 'shortLabel', 'targetDuration', 'population', 'startedAt'];
const RECORD = ['id', 'sha', 'stream', 'profile', 'label', 'shortLabel', 'ok', 'duration', 'lifetimes', 'spawned',
  'regionMB', 'jsHeapMB', 'rssMB', 'earlySpawnUs', 'lateSpawnUs', 'earlyMissUs', 'lateMissUs', 'startedAt', 'finishedAt'];
const STATUS = ['sha', 'release', 'paused', 'durationSec', 'intervalSec', 'nextRunAt', 'nextProfile', 'nextStream', 'totals'];
const QUEUE = 30; // events kept while the relay does not answer; the oldest go first
const SERIES_POINTS = 300;

const pick = (object, keys) => Object.fromEntries(keys.filter((key) => object?.[key] !== undefined).map((key) => [key, object[key]]));
export const publicSample = (sample) => pick(sample, SAMPLE);
export const publicRun = (run) => pick(run, RUN);
export const publicRecord = (record) => ({
  ...pick(record, RECORD),
  stream: record.stream || 'main',
  checks: (record.checks || []).map((check) => pick(check, ['name', 'ok', 'detail'])),
});
const publicSeries = (samples) => downsample(samples || [], SERIES_POINTS).map(publicSample);

/** The signature header: the time in ms and the HMAC of `${time}.${body}`. */
export function sign(key, body, time = Date.now()) {
  return `t=${time},s=${crypto.createHmac('sha256', key).update(`${time}.${body}`).digest('hex')}`;
}

export class Publisher {
  constructor({ url, key, scheduler, history, host }) {
    Object.assign(this, { url, key, scheduler, history, host });
    this.queue = [];
    this.sending = false;
    this.needState = true;
    this.lastOK = null;
    this.error = null;
  }

  status() {
    return { ...pick(this.scheduler.snapshot(), STATUS), host: this.host };
  }

  // Everything a viewer needs to start from: sent first, and again whenever
  // the relay says it has nothing (it restarted) or a push failed.
  state() {
    const runs = this.history.recent(50);
    let latest = null;
    if (runs[0]) {
      try {
        const series = JSON.parse(this.history.readSeries(runs[0].id));
        latest = { run: publicRecord(series.run), samples: publicSeries(series.samples) };
      } catch {
        latest = null;
      }
    }
    const active = this.scheduler.active;
    return {
      t: 'state',
      status: this.status(),
      runs: runs.map(publicRecord),
      latest,
      active: active ? { run: publicRun(active), samples: publicSeries(active.samples) } : null,
    };
  }

  // The scheduler's events (lib/runner.mjs, onEvent).
  event(event) {
    if (event.t === 'start') this.#send({ t: 'start', run: publicRun(event.run) });
    else if (event.t === 'sample') this.#send({ t: 'sample', id: event.id, s: publicSample(event.sample) });
    else if (event.t === 'end') this.#send({ t: 'end', run: publicRecord(event.record), samples: publicSeries(event.samples) });
    else if (event.t === 'abort') this.#send({ t: 'abort', id: event.id });
    else if (event.t === 'status') this.#send({ t: 'status', status: this.status() });
  }

  snapshot() {
    return { url: this.url, lastOK: this.lastOK, error: this.error, queued: this.queue.length };
  }

  #send(message) {
    this.queue.push(message);
    if (this.queue.length > QUEUE) this.queue.splice(0, this.queue.length - QUEUE);
    this.#pump();
  }

  async #pump() {
    if (this.sending) return;
    this.sending = true;
    try {
      while (this.queue.length) {
        const message = this.needState ? this.state() : this.queue.shift();
        if (message.t === 'state') this.needState = false;
        const body = JSON.stringify(message);
        try {
          const response = await fetch(this.url, {
            method: 'POST',
            headers: { 'content-type': 'application/json', 'x-soak-signature': sign(this.key, body) },
            body,
            signal: AbortSignal.timeout(5000),
          });
          if (!response.ok) throw new Error(`${response.status} ${response.statusText}`);
          const answer = await response.json().catch(() => ({}));
          if (answer.fresh) this.needState = true;
          this.lastOK = new Date().toISOString();
          this.error = null;
        } catch (error) {
          this.error = error instanceof Error ? error.message : String(error);
          this.needState = true;
          // the relay is away: wait before the next try instead of spinning
          await new Promise((resolve) => setTimeout(resolve, 5000));
        }
      }
    } finally {
      this.sending = false;
    }
  }
}
