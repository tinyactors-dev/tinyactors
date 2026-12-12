#!/usr/bin/env node
// HTTP server and scheduled soak daemon for tinyactors (tools/soak).

import { execFileSync } from 'node:child_process';
import fs from 'node:fs';
import http from 'node:http';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { RunHistory } from './lib/history.mjs';
import { DEFAULT_DURATION_SEC, DEFAULT_INTERVAL_SEC, resolveProfiles } from './lib/profiles.mjs';
import { Publisher } from './lib/publish.mjs';
import { SoakScheduler } from './lib/runner.mjs';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const REPO = path.resolve(HERE, '../..');
const WEB_DIR = path.join(HERE, 'web');
const ASSET_ROOTS = [
  path.join(HERE, 'assets'),
  path.join(REPO, '.agents/skills/tinyactors-design/assets'),
];

const MIME_TYPES = {
  '.html': 'text/html; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.svg': 'image/svg+xml',
  '.woff2': 'font/woff2',
  '.ico': 'image/x-icon',
  '.json': 'application/json; charset=utf-8',
};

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

// What tools/soak/update.mjs last did, or null before its first run.
function readUpdateState() {
  try {
    return JSON.parse(fs.readFileSync(UPDATE_STATE, 'utf8'));
  } catch {
    return null;
  }
}

// The published packages tools/soak/update.mjs installed for the release
// stream, read at each run so a new release needs no restart.
function release() {
  if (!RELEASE_DIR) return null;
  try {
    const packages = fs.realpathSync(path.join(RELEASE_DIR, 'node_modules'));
    const { version } = JSON.parse(fs.readFileSync(path.join(packages, '@tinyactors/node/package.json'), 'utf8'));
    return { version, packages };
  } catch {
    return null;
  }
}

function readJSONBody(req) {
  return new Promise((resolve, reject) => {
    let raw = '';
    req.on('data', (chunk) => {
      raw += chunk;
      if (raw.length > 65536) reject(new Error('body too large'));
    });
    req.on('end', () => {
      if (!raw.trim()) return resolve({});
      try { resolve(JSON.parse(raw)); }
      catch (error) { reject(error); }
    });
    req.on('error', reject);
  });
}

function sendJSON(res, code, data) {
  res.writeHead(code, { 'content-type': 'application/json; charset=utf-8', 'cache-control': 'no-store' });
  res.end(JSON.stringify(data));
}

function serveStatic(res, roots, relativePath, cacheControl) {
  const safe = path.posix.normalize(`/${relativePath}`).slice(1);
  if (!safe || safe.includes('..')) {
    res.writeHead(400);
    res.end('bad path');
    return;
  }
  for (const root of roots) {
    const candidate = path.resolve(root, safe);
    if (!candidate.startsWith(root + path.sep)) continue;
    if (fs.existsSync(candidate) && fs.statSync(candidate).isFile()) {
      const ext = path.extname(candidate).toLowerCase();
      res.writeHead(200, {
        'content-type': MIME_TYPES[ext] || 'application/octet-stream',
        'cache-control': cacheControl,
      });
      res.end(fs.readFileSync(candidate));
      return;
    }
  }
  res.writeHead(404);
  res.end('not found');
}

const PORT = Number(process.env.PORT || 8000);
const HOST = process.env.HOST || '0.0.0.0';
const DATA_DIR = path.resolve(process.env.SOAK_DATA_DIR || path.join(HERE, 'data'));
const DURATION_SEC = Math.max(10, Number(process.env.SOAK_DURATION || DEFAULT_DURATION_SEC));
const INTERVAL_SEC = Math.max(DURATION_SEC + 5, Number(process.env.SOAK_INTERVAL || DEFAULT_INTERVAL_SEC));
const UPDATE_STATE = path.join(DATA_DIR, 'update.json');
const RELEASE_DIR = process.env.SOAK_RELEASE_DIR || '';

const history = new RunHistory(DATA_DIR);
const scheduler = new SoakScheduler({
  runScript: path.join(HERE, 'run-js.mjs'),
  sha: detectSHA(),
  profiles: resolveProfiles(process.env),
  history,
  durationSec: DURATION_SEC,
  intervalSec: INTERVAL_SEC,
  otlpEndpoint: (process.env.OTLP_ENDPOINT || '').trim(),
  release,
  onEvent: (event) => publisher?.event(event),
});
// The public watch page's feed (lib/publish.mjs): on when both are set
// (~/soak/watch.env, written by `mise run soak:watch-key`).
const publisher = process.env.SOAK_WATCH_URL && process.env.SOAK_WATCH_KEY
  ? new Publisher({
      url: process.env.SOAK_WATCH_URL,
      key: process.env.SOAK_WATCH_KEY,
      scheduler,
      history,
      host: { hostname: os.hostname(), cpus: os.cpus().length, totalMemMB: Math.round(os.totalmem() / 1048576) },
    })
  : null;

const server = http.createServer(async (req, res) => {
  const url = new URL(req.url || '/', `http://${req.headers.host || 'localhost'}`);
  try {
    if (req.method === 'GET' && url.pathname === '/health') {
      const totals = history.totals();
      return sendJSON(res, 200, {
        ok: true,
        sha: scheduler.sha,
        paused: scheduler.paused,
        active: scheduler.active ? scheduler.active.profile : null,
        nextRunAt: scheduler.nextRunAt,
        intervalSec: scheduler.intervalSec,
        durationSec: scheduler.durationSec,
        ...totals,
        uptimeSec: Math.round(process.uptime()),
      });
    }

    if (req.method === 'GET' && url.pathname === '/') {
      return serveStatic(res, [WEB_DIR], 'index.html', 'no-store');
    }
    if (req.method === 'GET' && url.pathname === '/favicon.svg') {
      return serveStatic(res, ASSET_ROOTS, 'brand/favicon/favicon.svg', 'public, max-age=86400');
    }
    if (req.method === 'GET' && url.pathname.startsWith('/web/')) {
      return serveStatic(res, [WEB_DIR], url.pathname.slice(5), 'no-store');
    }
    if (req.method === 'GET' && url.pathname.startsWith('/assets/')) {
      return serveStatic(res, ASSET_ROOTS, url.pathname.slice(8), 'public, max-age=86400');
    }

    if (req.method === 'GET' && url.pathname === '/api/status') {
      return sendJSON(res, 200, {
        ...scheduler.snapshot(),
        update: readUpdateState(),
        watch: publisher?.snapshot() ?? null,
        host: {
          hostname: os.hostname(),
          cpus: os.cpus().length,
          load1m: Number(os.loadavg()[0].toFixed(2)),
          totalMemMB: Math.round(os.totalmem() / 1048576),
          freeMemMB: Math.round(os.freemem() / 1048576),
          node: process.version,
          uptimeSec: Math.round(process.uptime()),
        },
      });
    }

    if (req.method === 'GET' && url.pathname.startsWith('/api/runs/')) {
      const id = decodeURIComponent(url.pathname.slice('/api/runs/'.length));
      const payload = history.readSeries(id);
      if (!payload) return sendJSON(res, 404, { error: 'run series not found' });
      res.writeHead(200, { 'content-type': 'application/json; charset=utf-8', 'cache-control': 'no-store' });
      return res.end(payload);
    }

    if (req.method === 'POST' && url.pathname === '/api/pause') {
      scheduler.pause();
      return sendJSON(res, 200, { ok: true, paused: true });
    }
    if (req.method === 'POST' && url.pathname === '/api/resume') {
      scheduler.resume();
      return sendJSON(res, 200, { ok: true, paused: false, nextRunAt: scheduler.nextRunAt });
    }
    if (req.method === 'POST' && url.pathname === '/api/trigger') {
      const body = await readJSONBody(req);
      const triggered = scheduler.trigger({
        profile: typeof body.profile === 'string' ? body.profile : undefined,
        stream: body.stream,
        duration: Number(body.duration),
      });
      return sendJSON(res, 200, { ok: true, triggered });
    }

    return sendJSON(res, 404, { error: 'not found' });
  } catch (error) {
    return sendJSON(res, 500, { error: error instanceof Error ? error.message : String(error) });
  }
});

function shutdown() {
  scheduler.stop();
  server.close(() => process.exit(0));
  setTimeout(() => process.exit(0), 3000).unref();
}

process.on('SIGTERM', shutdown);
process.on('SIGINT', shutdown);

server.listen(PORT, HOST, () => {
  process.stderr.write(
    `ta-soak listening on http://${HOST}:${PORT} (sha=${scheduler.sha}, ` +
    `duration=${DURATION_SEC}s, interval=${INTERVAL_SEC}s)\n`,
  );
  scheduler.start();
  if (publisher) {
    publisher.event({ t: 'status' });
    // a heartbeat while idle, so a relay that restarted asks for the state again
    setInterval(() => publisher.event({ t: 'status' }), 60_000).unref();
  }
});
