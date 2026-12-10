#!/usr/bin/env node
// Continuous soak runner and live fuel-gauge dashboard for tinyactors.
//
// Rotates through bounded soak profiles directly against @tinyactors/wasm and
// @tinyactors/node (both ecmascript and node datamodels, plus tracing/OTLP),
// stores bounded run history on disk, and serves a live status dashboard on PORT.

import { execFileSync, spawn } from 'node:child_process';
import fs from 'node:fs';
import http from 'node:http';
import os from 'node:os';
import path from 'node:path';
import readline from 'node:readline';
import { fileURLToPath } from 'node:url';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const RUN_JS = path.join(HERE, 'run-js.mjs');
const DASHBOARD = path.join(HERE, 'dashboard.html');

const PORT = Number(process.env.PORT || 8000);
const HOST = process.env.HOST || '0.0.0.0';
const DATA_DIR = path.resolve(process.env.SOAK_DATA_DIR || path.join(HERE, 'data'));
const SERIES_DIR = path.join(DATA_DIR, 'series');
const RUNS_FILE = path.join(DATA_DIR, 'runs.json');
const DEFAULT_DURATION = Math.max(10, Number(process.env.SOAK_DURATION || 600));
const COOLDOWN_SEC = Math.max(1, Number(process.env.SOAK_COOLDOWN || 10));
const OTLP_ENDPOINT = (process.env.OTLP_ENDPOINT || '').trim();
const MAX_RUNS = 200;
const MAX_SERIES_FILES = 60;
const MAX_LIVE_SAMPLES = 900;

function detectSHA() {
  if (process.env.SOAK_SHA) return process.env.SOAK_SHA.trim();
  const shaFile = path.join(HERE, 'RELEASE_SHA');
  if (fs.existsSync(shaFile)) return fs.readFileSync(shaFile, 'utf8').trim();
  try {
    return execFileSync('git', ['-C', HERE, 'rev-parse', '--short', 'HEAD'], { encoding: 'utf8' }).trim();
  } catch {
    return 'unknown';
  }
}

const RELEASE_SHA = detectSHA();

const PROFILES = [
  {
    id: 'wasm-ecmascript',
    label: '@tinyactors/wasm · QuickJS',
    runtime: 'wasm',
    datamodel: 'ecmascript',
    tracing: 'off',
    population: Number(process.env.SOAK_WASM_POPULATION || 2000),
  },
  {
    id: 'napi-ecmascript',
    label: '@tinyactors/node · QuickJS',
    runtime: 'napi',
    datamodel: 'ecmascript',
    tracing: 'off',
    population: Number(process.env.SOAK_NAPI_POPULATION || 3000),
  },
  {
    id: 'napi-node',
    label: '@tinyactors/node · V8',
    runtime: 'napi',
    datamodel: 'node',
    tracing: 'off',
    population: Number(process.env.SOAK_NAPI_POPULATION || 3000),
  },
  {
    id: 'napi-ecmascript-tracing',
    label: '@tinyactors/node · QuickJS + OTLP',
    runtime: 'napi',
    datamodel: 'ecmascript',
    tracing: 'on',
    population: Number(process.env.SOAK_TRACING_POPULATION || 2000),
  },
];

fs.mkdirSync(SERIES_DIR, { recursive: true });

function loadRuns() {
  if (!fs.existsSync(RUNS_FILE)) return [];
  try {
    const parsed = JSON.parse(fs.readFileSync(RUNS_FILE, 'utf8'));
    return Array.isArray(parsed) ? parsed : [];
  } catch {
    return [];
  }
}

function saveRuns(runs) {
  const trimmed = runs.slice(0, MAX_RUNS);
  const tmp = `${RUNS_FILE}.tmp`;
  fs.writeFileSync(tmp, `${JSON.stringify(trimmed, null, 2)}\n`);
  fs.renameSync(tmp, RUNS_FILE);
}

function downsample(samples, maxPoints) {
  if (samples.length <= maxPoints) return samples;
  const out = [];
  const step = (samples.length - 1) / (maxPoints - 1);
  for (let i = 0; i < maxPoints; i++) {
    out.push(samples[Math.round(i * step)]);
  }
  return out;
}

function pruneSeries(runs) {
  const keep = new Set(runs.slice(0, MAX_SERIES_FILES).map((r) => `${r.id}.json`));
  try {
    for (const name of fs.readdirSync(SERIES_DIR)) {
      if (!keep.has(name)) fs.unlinkSync(path.join(SERIES_DIR, name));
    }
  } catch {
    // ignore cleanup races
  }
}

const state = {
  startedAt: new Date().toISOString(),
  sha: RELEASE_SHA,
  paused: false,
  profileIndex: 0,
  active: null,
  child: null,
  timer: null,
  runs: loadRuns(),
  nextTrigger: null,
};

function startNext(override = null) {
  if (state.child || state.paused) return;
  clearTimeout(state.timer);
  state.timer = null;

  let profile;
  let duration = DEFAULT_DURATION;
  if (override) {
    profile = PROFILES.find((p) => p.id === override.profile) || PROFILES[0];
    if (override.duration && Number.isFinite(override.duration)) {
      duration = Math.max(10, Math.min(14400, Math.round(override.duration)));
    }
  } else {
    profile = PROFILES[state.profileIndex % PROFILES.length];
    state.profileIndex = (state.profileIndex + 1) % PROFILES.length;
  }

  const startedAt = new Date().toISOString();
  const id = `${startedAt.replace(/[-:]/g, '').slice(0, 15)}-${profile.id}`;
  const run = {
    id,
    sha: RELEASE_SHA,
    profile: profile.id,
    label: profile.label,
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
  state.active = run;

  const nodeArgs = [];
  if (profile.runtime === 'wasm') nodeArgs.push('--conditions=tinyactors-wasm');
  nodeArgs.push(
    RUN_JS,
    '--runtime', profile.runtime,
    '--datamodel', profile.datamodel,
    '--tracing', profile.tracing,
    '--duration', String(duration),
    '--population', String(profile.population),
    '--interval', '1000',
    '--jsonl',
  );
  if (OTLP_ENDPOINT) nodeArgs.push('--otlp-endpoint', OTLP_ENDPOINT);

  const child = spawn(process.execPath, nodeArgs, {
    stdio: ['ignore', 'pipe', 'pipe'],
  });
  state.child = child;

  const outRL = readline.createInterface({ input: child.stdout });
  outRL.on('line', (line) => {
    if (!line.trim()) return;
    try {
      const msg = JSON.parse(line);
      if (msg.type === 'sample') {
        run.samples.push(msg);
        if (run.samples.length > MAX_LIVE_SAMPLES) {
          run.samples = downsample(run.samples, Math.floor(MAX_LIVE_SAMPLES * 0.75));
        }
      } else if (msg.type === 'summary') {
        run.summary = msg;
      }
    } catch {
      // ignore non-JSON lines
    }
  });

  const errRL = readline.createInterface({ input: child.stderr });
  errRL.on('line', (line) => {
    if (!line.trim()) return;
    run.logs.push(line);
    if (run.logs.length > 80) run.logs.shift();
  });

  child.on('close', (code, signal) => {
    state.child = null;
    const finishedAt = new Date().toISOString();
    if (!run.aborted) {
      const summary = run.summary || {
        ok: false,
        profile: run.profile,
        runtime: run.runtime,
        datamodel: run.datamodel,
        tracing: run.tracing,
        duration: run.samples.length,
        population: run.population,
        spawned: run.samples.at(-1)?.spawned ?? 0,
        lifetimes: run.samples.at(-1)?.lifetimes ?? 0,
        delivered: run.samples.at(-1)?.delivered ?? 0,
        hibernations: run.samples.at(-1)?.hibernations ?? 0,
        wakes: run.samples.at(-1)?.wakes ?? 0,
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
      const record = {
        id: run.id,
        sha: run.sha,
        profile: run.profile,
        label: run.label,
        startedAt: run.startedAt,
        finishedAt,
        exitCode: code,
        ...summary,
      };
      delete record.type;
      state.runs.unshift(record);
      if (state.runs.length > MAX_RUNS) state.runs.length = MAX_RUNS;
      saveRuns(state.runs);
      try {
        const seriesPath = path.join(SERIES_DIR, `${run.id}.json`);
        fs.writeFileSync(seriesPath, JSON.stringify({
          run: record,
          samples: downsample(run.samples, 300),
          logs: run.logs,
        }));
        pruneSeries(state.runs);
      } catch {
        // non-fatal
      }
    }
    state.active = null;

    if (state.nextTrigger) {
      const pending = state.nextTrigger;
      state.nextTrigger = null;
      startNext(pending);
      return;
    }
    if (!state.paused) {
      state.timer = setTimeout(() => startNext(), COOLDOWN_SEC * 1000);
    }
  });
}

function readBody(req) {
  return new Promise((resolve, reject) => {
    let raw = '';
    req.on('data', (chunk) => {
      raw += chunk;
      if (raw.length > 65536) reject(new Error('body too large'));
    });
    req.on('end', () => {
      if (!raw.trim()) return resolve({});
      try {
        resolve(JSON.parse(raw));
      } catch (error) {
        reject(error);
      }
    });
    req.on('error', reject);
  });
}

function sendJSON(res, code, data) {
  const body = JSON.stringify(data);
  res.writeHead(code, {
    'content-type': 'application/json; charset=utf-8',
    'cache-control': 'no-store',
  });
  res.end(body);
}

const server = http.createServer(async (req, res) => {
  const url = new URL(req.url || '/', `http://${req.headers.host || 'localhost'}`);
  try {
    if (req.method === 'GET' && url.pathname === '/health') {
      const passed = state.runs.filter((r) => r.ok).length;
      const failed = state.runs.length - passed;
      return sendJSON(res, 200, {
        ok: true,
        sha: state.sha,
        paused: state.paused,
        active: state.active ? state.active.profile : null,
        runs: state.runs.length,
        passed,
        failed,
        uptimeSec: Math.round(process.uptime()),
      });
    }

    if (req.method === 'GET' && url.pathname === '/') {
      const html = fs.readFileSync(DASHBOARD, 'utf8');
      res.writeHead(200, {
        'content-type': 'text/html; charset=utf-8',
        'cache-control': 'no-store',
      });
      return res.end(html);
    }

    if (req.method === 'GET' && url.pathname === '/api/status') {
      const passed = state.runs.filter((r) => r.ok).length;
      const failed = state.runs.length - passed;
      return sendJSON(res, 200, {
        sha: state.sha,
        startedAt: state.startedAt,
        paused: state.paused,
        defaultDuration: DEFAULT_DURATION,
        cooldownSec: COOLDOWN_SEC,
        otlpEnabled: Boolean(OTLP_ENDPOINT),
        host: {
          hostname: os.hostname(),
          cpus: os.cpus().length,
          totalMemMB: Math.round(os.totalmem() / 1048576),
          freeMemMB: Math.round(os.freemem() / 1048576),
          node: process.version,
          uptimeSec: Math.round(process.uptime()),
        },
        profiles: PROFILES,
        totals: { runs: state.runs.length, passed, failed },
        active: state.active
          ? {
              id: state.active.id,
              profile: state.active.profile,
              label: state.active.label,
              startedAt: state.active.startedAt,
              targetDuration: state.active.targetDuration,
              population: state.active.population,
              samples: state.active.samples,
              latest: state.active.samples.at(-1) || null,
              logs: state.active.logs.slice(-20),
            }
          : null,
        runs: state.runs.slice(0, 50),
      });
    }

    if (req.method === 'GET' && url.pathname.startsWith('/api/runs/')) {
      const id = decodeURIComponent(url.pathname.slice('/api/runs/'.length));
      if (!/^[A-Za-z0-9._-]+$/.test(id)) return sendJSON(res, 400, { error: 'invalid run id' });
      const file = path.join(SERIES_DIR, `${id}.json`);
      if (!fs.existsSync(file)) return sendJSON(res, 404, { error: 'run series not found' });
      res.writeHead(200, {
        'content-type': 'application/json; charset=utf-8',
        'cache-control': 'no-store',
      });
      return res.end(fs.readFileSync(file));
    }

    if (req.method === 'POST' && url.pathname === '/api/pause') {
      state.paused = true;
      clearTimeout(state.timer);
      state.timer = null;
      return sendJSON(res, 200, { ok: true, paused: true });
    }

    if (req.method === 'POST' && url.pathname === '/api/resume') {
      state.paused = false;
      if (!state.child) startNext();
      return sendJSON(res, 200, { ok: true, paused: false });
    }

    if (req.method === 'POST' && url.pathname === '/api/trigger') {
      const body = await readBody(req);
      const request = {
        profile: typeof body.profile === 'string' ? body.profile : PROFILES[0].id,
        duration: Number(body.duration) || DEFAULT_DURATION,
      };
      state.paused = false;
      if (state.child && state.active) {
        state.active.aborted = true;
        state.nextTrigger = request;
        state.child.kill('SIGTERM');
      } else {
        startNext(request);
      }
      return sendJSON(res, 200, { ok: true, triggered: request });
    }

    return sendJSON(res, 404, { error: 'not found' });
  } catch (error) {
    return sendJSON(res, 500, { error: error instanceof Error ? error.message : String(error) });
  }
});

function shutdown() {
  state.paused = true;
  clearTimeout(state.timer);
  if (state.child && state.active) {
    state.active.aborted = true;
    state.child.kill('SIGTERM');
  }
  server.close(() => process.exit(0));
  setTimeout(() => process.exit(0), 3000).unref();
}

process.on('SIGTERM', shutdown);
process.on('SIGINT', shutdown);

server.listen(PORT, HOST, () => {
  process.stderr.write(
    `ta-soak listening on http://${HOST}:${PORT} (sha=${RELEASE_SHA}, duration=${DEFAULT_DURATION}s)\n`
  );
  startNext();
});
