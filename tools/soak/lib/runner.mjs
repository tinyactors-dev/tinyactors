// Scheduled soak runner: rotates profiles on a respectful cadence so the host
// stays mostly idle between bounded runs instead of burning CPU 24/7.
//
// Each profile runs in two streams, one after the other: `main`, the bindings
// built from the deployed commit, and `release`, the published
// @tinyactors/node and @tinyactors/wasm that `release()` names (null until
// tools/soak/update.mjs has installed them).

import { spawn } from 'node:child_process';
import readline from 'node:readline';
import { downsample } from './history.mjs';
import { DEFAULT_DURATION_SEC, DEFAULT_INTERVAL_SEC, findProfile } from './profiles.mjs';

const MAX_LIVE_SAMPLES = 900;

export class SoakScheduler {
  constructor({
    runScript,
    sha,
    profiles,
    history,
    durationSec = DEFAULT_DURATION_SEC,
    intervalSec = DEFAULT_INTERVAL_SEC,
    otlpEndpoint = '',
    release = () => null,
    onEvent = () => {},
  }) {
    this.runScript = runScript;
    this.sha = sha;
    this.profiles = profiles;
    this.history = history;
    this.durationSec = Math.max(10, durationSec);
    // Minimum gap between start of consecutive scheduled runs.
    this.intervalSec = Math.max(this.durationSec + 5, intervalSec);
    this.otlpEndpoint = otlpEndpoint;
    this.release = release;
    // start, sample, end and abort of each run, and status when the
    // schedule changes: what tools/soak/lib/publish.mjs sends to viewers.
    this.onEvent = onEvent;

    this.startedAt = new Date().toISOString();
    this.paused = false;
    this.last = null;
    this.active = null;
    this.child = null;
    this.timer = null;
    this.nextRunAt = null;
    this.pendingTrigger = null;
  }

  // A restart (a deploy or an automatic update) keeps the cadence and the
  // rotation: the next run is the slot after the last recorded one, one
  // interval after that run started, or now if that time has passed.
  start() {
    const last = this.history.recent(1)[0];
    this.last = last ? { profile: last.profile, stream: last.stream || 'main' } : null;
    const delayMs = this.#dueInMs();
    if (delayMs > 0) {
      this.#scheduleNext(delayMs);
    } else {
      this.#launch();
    }
  }

  pause() {
    this.paused = true;
    this.#clearTimer();
    this.onEvent({ t: 'status' });
  }

  resume() {
    this.paused = false;
    if (!this.child && !this.timer) {
      this.#scheduleNext(Math.max(5000, this.#dueInMs()));
    }
  }

  trigger({ profile, stream, duration }) {
    const chosen = findProfile(profile, this.profiles) || this.profiles[0];
    const requestedDuration = Number.isFinite(duration) && duration > 0
      ? Math.max(10, Math.min(14400, Math.round(duration)))
      : this.durationSec;
    const request = { profile: chosen.id, stream: stream === 'release' && this.release() ? 'release' : 'main', duration: requestedDuration };
    this.paused = false;
    this.#clearTimer();
    if (this.child && this.active) {
      this.active.aborted = true;
      this.pendingTrigger = request;
      this.child.kill('SIGTERM');
    } else {
      this.#launch(request);
    }
    return request;
  }

  stop() {
    this.paused = true;
    this.#clearTimer();
    if (this.child && this.active) {
      this.active.aborted = true;
      this.child.kill('SIGTERM');
    }
  }

  snapshot() {
    const next = this.#nextSlot();
    return {
      sha: this.sha,
      startedAt: this.startedAt,
      paused: this.paused,
      durationSec: this.durationSec,
      intervalSec: this.intervalSec,
      nextRunAt: this.nextRunAt,
      nextProfile: next.profile.id,
      nextStream: next.stream,
      release: this.release()?.version ?? null,
      otlpEnabled: Boolean(this.otlpEndpoint),
      profiles: this.profiles,
      totals: this.history.totals(),
      active: this.active
        ? {
            id: this.active.id,
            profile: this.active.profile,
            stream: this.active.stream,
            label: this.active.label,
            shortLabel: this.active.shortLabel,
            startedAt: this.active.startedAt,
            targetDuration: this.active.targetDuration,
            population: this.active.population,
            samples: this.active.samples,
            latest: this.active.samples.at(-1) || null,
            logs: this.active.logs.slice(-24),
          }
        : null,
      runs: this.history.recent(50),
    };
  }

  // Every profile in the main stream, each followed by the release stream
  // when there is one; the slot after the last one launched.
  #nextSlot() {
    const streams = this.release() ? ['main', 'release'] : ['main'];
    const slots = this.profiles.flatMap((profile) => streams.map((stream) => ({ profile, stream })));
    const index = slots.findIndex(({ profile, stream }) => profile.id === this.last?.profile && stream === this.last?.stream);
    return slots[(index + 1) % slots.length];
  }

  #dueInMs() {
    const started = Date.parse(this.history.recent(1)[0]?.startedAt);
    return Number.isFinite(started) ? started + this.intervalSec * 1000 - Date.now() : 0;
  }

  #clearTimer() {
    clearTimeout(this.timer);
    this.timer = null;
    this.nextRunAt = null;
  }

  #scheduleNext(delayMs) {
    this.#clearTimer();
    if (this.paused) return;
    const clamped = Math.max(1000, delayMs);
    this.nextRunAt = new Date(Date.now() + clamped).toISOString();
    this.timer = setTimeout(() => {
      this.timer = null;
      this.nextRunAt = null;
      this.#launch();
    }, clamped);
    this.onEvent({ t: 'status' });
  }

  #launch(override = null) {
    if (this.child || this.paused) return;
    this.#clearTimer();

    let profile;
    let stream;
    let duration = this.durationSec;
    if (override) {
      profile = findProfile(override.profile, this.profiles) || this.profiles[0];
      stream = override.stream;
      duration = override.duration;
    } else {
      ({ profile, stream } = this.#nextSlot());
      this.last = { profile: profile.id, stream };
    }
    const release = stream === 'release' ? this.release() : null;
    if (stream === 'release' && !release) stream = 'main';

    const startedMs = Date.now();
    const startedAt = new Date(startedMs).toISOString();
    const id = `${startedAt.replace(/[-:]/g, '').slice(0, 15)}-${profile.id}${release ? '-release' : ''}`;
    const run = {
      id,
      sha: release ? `v${release.version}` : this.sha,
      stream,
      profile: profile.id,
      label: release ? `${profile.label} · release v${release.version}` : profile.label,
      shortLabel: release ? `${profile.shortLabel} · v${release.version}` : profile.shortLabel,
      runtime: profile.runtime,
      datamodel: profile.datamodel,
      tracing: profile.tracing,
      population: profile.population,
      targetDuration: duration,
      startedAt,
      samples: [],
      logs: [],
      summary: null,
      aborted: false,
    };
    this.active = run;

    const nodeArgs = [];
    if (profile.store === 'sqlite') nodeArgs.push('--disable-warning=ExperimentalWarning');
    if (profile.runtime === 'wasm') nodeArgs.push('--conditions=tinyactors-wasm');
    nodeArgs.push(
      this.runScript,
      '--profile', profile.id,
      '--runtime', profile.runtime,
      '--datamodel', profile.datamodel,
      '--tracing', profile.tracing,
      '--duration', String(duration),
      '--population', String(profile.population),
      '--interval', '1000',
      '--jsonl',
    );
    if (profile.resident) nodeArgs.push('--resident', String(profile.resident));
    if (profile.store) nodeArgs.push('--store', profile.store);
    if (this.otlpEndpoint) nodeArgs.push('--otlp-endpoint', this.otlpEndpoint);
    if (release) nodeArgs.push('--packages', release.packages);

    const child = spawn(process.execPath, nodeArgs, { stdio: ['ignore', 'pipe', 'pipe'] });
    this.child = child;
    this.onEvent({ t: 'start', run });

    readline.createInterface({ input: child.stdout }).on('line', (line) => {
      if (!line.trim()) return;
      try {
        const msg = JSON.parse(line);
        if (msg.type === 'sample') {
          run.samples.push(msg);
          this.onEvent({ t: 'sample', id: run.id, sample: msg });
          if (run.samples.length > MAX_LIVE_SAMPLES) {
            run.samples = downsample(run.samples, Math.floor(MAX_LIVE_SAMPLES * 0.75));
          }
        } else if (msg.type === 'summary') {
          run.summary = msg;
        }
      } catch {
        // ignore non-JSON output
      }
    });

    readline.createInterface({ input: child.stderr }).on('line', (line) => {
      if (!line.trim()) return;
      run.logs.push(line);
      if (run.logs.length > 80) run.logs.shift();
    });

    child.on('close', (code, signal) => {
      this.child = null;
      const finishedAt = new Date().toISOString();
      if (!run.aborted) {
        const summary = run.summary || this.#unexpectedExitSummary(run, code, signal);
        const record = {
          id: run.id,
          sha: run.sha,
          stream: run.stream,
          profile: run.profile,
          label: run.label,
          shortLabel: run.shortLabel,
          startedAt: run.startedAt,
          finishedAt,
          exitCode: code,
          ...summary,
        };
        delete record.type;
        this.history.record(record, run.samples, run.logs);
        this.onEvent({ t: 'end', record, samples: run.samples });
      } else {
        this.onEvent({ t: 'abort', id: run.id });
      }
      this.active = null;

      if (this.pendingTrigger) {
        const next = this.pendingTrigger;
        this.pendingTrigger = null;
        this.#launch(next);
        return;
      }
      if (!this.paused) {
        const elapsedMs = Date.now() - startedMs;
        const waitMs = Math.max(15000, this.intervalSec * 1000 - elapsedMs);
        this.#scheduleNext(waitMs);
      }
    });
  }

  #unexpectedExitSummary(run, code, signal) {
    const last = run.samples.at(-1);
    return {
      ok: false,
      profile: run.profile,
      runtime: run.runtime,
      datamodel: run.datamodel,
      tracing: run.tracing,
      duration: run.samples.length,
      population: run.population,
      spawned: last?.spawned ?? 0,
      lifetimes: last?.lifetimes ?? 0,
      delivered: last?.delivered ?? 0,
      hibernations: last?.hibernations ?? 0,
      wakes: last?.wakes ?? 0,
      regionMB: 0,
      hostAllocatedMB: 0,
      jsHeapMB: 0,
      peakJSHeapMB: 0,
      rssMB: 0,
      peakRSSMB: 0,
      earlySpawnUs: 0,
      lateSpawnUs: 0,
      earlyMissUs: 0,
      lateMissUs: 0,
      faults: 1,
      checks: [],
      failures: [`process exited unexpectedly (code=${code}, signal=${signal})`],
    };
  }
}
