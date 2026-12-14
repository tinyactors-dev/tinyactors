// `verify server`: one world's simulation over HTTP (AGENTS.md, "The
// server's protocol"). The UI's files at /, the packages it imports at
// /vendor/<package>/..., and /api/health, /api/world, /api/stream (server-
// sent events), /api/commands and POST /api/command.

import { createServer } from 'node:http';
import { createReadStream, existsSync, readFileSync, statSync } from 'node:fs';
import { extname, join, normalize, resolve, sep } from 'node:path';
import { fileURLToPath } from 'node:url';
import { Simulation } from './simulation.mjs';
import { actionSchemas } from './action-schemas.mjs';
import { Snapshots } from './snapshots.mjs';
import { Watch } from './watch.mjs';
import { keepSession } from './session.mjs';

const ROOT = fileURLToPath(new URL('..', import.meta.url));
const UI = join(ROOT, 'ui');
const MODULES = join(ROOT, 'node_modules');
const PACKAGES = Object.keys(JSON.parse(readFileSync(join(ROOT, 'package.json'), 'utf8')).dependencies);
const TYPES = {
  '.html': 'text/html; charset=utf-8', '.js': 'text/javascript; charset=utf-8', '.mjs': 'text/javascript; charset=utf-8',
  '.css': 'text/css; charset=utf-8', '.json': 'application/json', '.svg': 'image/svg+xml', '.png': 'image/png',
  '.wasm': 'application/wasm', '.map': 'application/json', '.txt': 'text/plain; charset=utf-8', '.glsl': 'text/plain; charset=utf-8',
};
const KEEPALIVE = 15_000;
const PROTOBUF_EMPTY = Symbol('an empty protobuf message');

export const json = (value) => JSON.stringify(value, (key, v) => (typeof v === 'bigint' ? String(v) : v));

// The file `path` names under `root`, or null when it leaves it or is none.
function fileUnder(root, path) {
  const file = resolve(root, `.${normalize(`/${decodeURIComponent(path)}`)}`);
  if (file !== root && !file.startsWith(root + sep)) return null;
  if (!existsSync(file)) return null;
  return statSync(file).isDirectory() ? (existsSync(join(file, 'index.html')) ? join(file, 'index.html') : null) : file;
}

function sendFile(response, file) {
  response.writeHead(200, { 'content-type': TYPES[extname(file)] ?? 'application/octet-stream', 'cache-control': 'no-cache' });
  createReadStream(file).pipe(response);
}

function reply(response, status, body) {
  response.writeHead(status, { 'content-type': 'application/json', 'cache-control': 'no-store' });
  response.end(json(body));
}

async function body(request) {
  const chunks = [];
  for await (const chunk of request) chunks.push(chunk);
  return chunks.length ? JSON.parse(Buffer.concat(chunks).toString('utf8')) : {};
}

// The stream's subscribers: every event of the current simulation to each.
class Stream {
  constructor() { this.clients = new Set(); }
  add(response, snapshot) {
    response.writeHead(200, { 'content-type': 'text/event-stream', 'cache-control': 'no-store', connection: 'keep-alive', 'x-accel-buffering': 'no' });
    response.write(': verify\n\n');
    const keepalive = setInterval(() => response.write(': keepalive\n\n'), KEEPALIVE);
    const client = { response, keepalive, snapshot };
    this.clients.add(client);
    response.on('close', () => { clearInterval(keepalive); this.clients.delete(client); });
    return client;
  }
  send(event, to = this.clients) {
    const line = `data: ${json(event)}\n\n`;
    let snapshot;
    for (const client of to) {
      if (client.snapshot && event.type === 'world') {
        snapshot ??= `data: ${json({ type: 'snapshot', world: client.snapshot() })}\n\n`;
        client.response.write(snapshot);
      } else client.response.write(line);
    }
  }
  close() { for (const client of this.clients) { clearInterval(client.keepalive); client.response.end(); } }
}

// world: loadWorld's. Answers { url, close(), simulation() }.
// `watch`: a live system's traces instead of a simulation (src/watch.mjs):
// `POST /v1/traces` takes its OTLP/HTTP requests, and a person has no
// commands (the live system is not Verify's to drive).
// A simulation starts running at `speed` (simulated milliseconds per real
// one), its drivers sampling, so a person who opens the page sees the world
// at work; `paused` starts it paused.
// `drive`: a Drive (src/drive.mjs): the driven links' requests go to the
// live system too, on a clock that runs in real time; no rewind, since the
// live system does not go back.
export async function serve(world, { host = '127.0.0.1', port = 8000, watch = false, liveWorld, livePort = 0, trustedPeer, sampling = false, drive = null, speed = 1, paused = false, log = () => {} } = {}) {
  // Each source has its own clock, state, stream and command boundary.
  // Only the private loopback listener accepts production telemetry.
  const sources = new Map();
  if (liveWorld) sources.set('live', await serve(liveWorld, { port: livePort, watch: true, log }));
  if (!watch && !drive && !sampling) sources.set('fuzz', await serve(world, { port: 0, sampling: true, paused: true, log }));
  const stream = new Stream();
  const snapshots = liveWorld && trustedPeer ? new Snapshots() : null;
  const readable = snapshots ? liveWorld.applications.filter(a => a.meta?.['v:readable'] === 'true').map(a => a.system) : [];
  const canRead = actor => typeof actor === 'string' && readable.some(system =>
    actor.startsWith(system + '/') && /^[1-9]\d*$/.test(actor.slice(system.length + 1)));
  if (snapshots) {
    const live = sources.get('live').simulation();
    live.readableSystems = readable;
    live.liveReading = actor => canRead(actor) && live.actors.has(actor) ? snapshots.request(actor) : undefined;
  }
  const fuzz = sampling ? { horizon: 600_000 } : null;
  let episodes = 1;
  async function nextSeed(current, speed) {
    if (current !== simulation || current.closed) return;
    const next = await Simulation.start(world, { data: true, seed: current.seed + 1, fuzz, log });
    current.close();
    episodes++;
    attach(next);
    stream.send({ type: 'world' });
    if (speed) next.time.run(speed);
  }
  let simulation;
  const attach = (next) => {
    simulation = next;
    simulation.on('event', (event) => {
      stream.send(event);
      if (!sampling || !next.time.running) return;
      if (event.type === 'finding') next.time.pause();
      if (event.type === 'clock' && next.clock.now >= fuzz.horizon) {
        const speed = next.time.speed;
        next.time.pause();
        if (episodes % 20) next.exclusive(() => nextSeed(next, speed)).catch(error => log(error.message));
      }
    });
  };
  const watcher = watch ? await Watch.start(world, { log, speed }) : null;
  if (drive) await drive.seed();
  attach(watcher ? watcher.simulation : await Simulation.start(world, { data: true, fuzz, drive, log }));
  const schemas = !watch && actionSchemas(world);
  if (drive) simulation.time.run(1);
  else if (!watcher && !paused) simulation.time.run(speed);

  const api = {
    'GET /api/health': () => ({ ok: true, world: world.name, ...(watcher ? { watching: true, spans: watcher.spans } : {}), ...(drive ? { driving: drive.target } : {}) }),
    'GET /api/schemas': () => schemas ? schemas.catalog : {},
    'GET /api/sources': () => [...sources.keys()],
    'GET /api/world': () => ({
      ...simulation.describe(), sources: [...sources.keys()], episodes,
      mode: watcher ? 'live' : sampling ? 'fuzz' : drive ? 'drive' : 'simulation',
      // Recent history also lets a person join an already running source.
      recent: simulation.history.slice(-1500),
      recentActors: [...new Set(simulation.history.slice(-1500).map(step => step.actor))]
        .filter(id => !simulation.actors.has(id) && simulation.known.has(id))
        .map(id => {
          const { name, chart, group, ended } = simulation.known.get(id);
          return { id, name, chart, group, ended: ended ?? simulation.clock.now };
        }),
      observations: simulation.observations.slice(-300),
    }),
    // beside the simulation's own: keeping a person's session that found something
    'GET /api/commands': () => (watcher ? [] : sampling ? simulation.commands().filter(c => ['clock.run', 'clock.pause'].includes(c.name)) : [...simulation.commands(), ...(!simulation.found.length ? [] : [
      { name: 'finding.keep', args: {}, icon: 'save', group: 'findings', title: `Keep this run: ${simulation.found[0].promise}: ${simulation.found[0].message}` }])]).map(c => schemas.describe(simulation,c)),
    'POST /v1/traces': async (request) => {
      if (!watcher) throw new Error('not watching: verify watch takes traces');
      const chunks = [];
      let size = 0;
      for await (const chunk of request) {
        size += chunk.length;
        if (size > 8388608) throw new Error('trace batch exceeds 8 MiB');
        chunks.push(chunk);
      }
      await watcher.receive(new Uint8Array(Buffer.concat(chunks)));
      return PROTOBUF_EMPTY;
    },
    'POST /api/command': async (request) => {
      const { name, args = {} } = await body(request);
      if (watcher) throw new Error('a live system takes no commands from Verify');
      const validate = () => {
        const issues = schemas.validate(simulation,name,args);
        if (!issues) return;
        const first = issues[0];
        const error = new Error((first.instancePath || 'Input')+' '+first.message);
        error.issues = issues;
        throw error;
      };
      if (name !== 'driver.send' && name !== 'processor.send') validate();
      if (sampling) {
        if (name === 'fuzz.next') {
          const current = simulation;
          await current.exclusive(() => nextSeed(current));
          return { ok: true };
        }
        if (!['clock.pause', 'clock.run', 'finding.keep'].includes(name)) throw new Error('the fuzzer controls its drivers and links');
        if (name === 'clock.run' && simulation.clock.now >= fuzz.horizon) throw new Error('advance to the next seed');
      }
      // a new simulation in place of the current one: a rewind, or a kept finding replayed to its finding
      if (drive && (name === 'rewind' || name === 'finding.open')) throw new Error('a driven live system does not go back: no rewind in drive mode');
      if (name === 'rewind' || name === 'finding.open') {
        const current = simulation;
        await current.exclusive(async () => {
          const next = name === 'rewind' ? await current.replay({ at: Number(args.at ?? 0), before: args.before }) : await current.openFinding(String(args.id));
          current.close();
          attach(next);
        });
        stream.send({ type: 'world' });
        stream.send({ type: 'clock', ...simulation.time.state() });
        return { ok: true };
      }
      if (name === 'finding.keep') {
        const { file, kept } = await simulation.exclusive(() => keepSession(simulation, { log }));
        stream.send({ type: 'world' });
        return { ok: true, file, kept };
      }
      await simulation.exclusive(() => {
        if (name === 'driver.send' || name === 'processor.send') validate();
        return simulation.apply(name, args);
      });
      return { ok: true };
    },
  };

  const server = createServer(async (request, response) => {
    const url = new URL(request.url, 'http://verify');
    try {
      // Only enable this on a private exe.dev VM behind its HTTPS proxy.
      // The proxy strips caller-supplied headers and attests the peer.
      // The peer can send traces and answer targeted snapshot requests.
      const peer = request.headers['x-exedev-source-vm'];
      if (snapshots && peer === trustedPeer && url.pathname === '/live/snapshots') {
        if (request.method === 'GET') return reply(response, 200, await snapshots.poll());
        if (request.method === 'POST') {
          const chunks = [];
          let size = 0;
          for await (const chunk of request) {
            size += chunk.length;
            if (size > 65536) return reply(response, 413, { ok: false });
            chunks.push(chunk);
          }
          let result;
          try { result = snapshots.receive(JSON.parse(Buffer.concat(chunks).toString())); }
          catch { return reply(response, 400, { ok: false }); }
          return reply(response, 200, result);
        }
      }
      if (peer && trustedPeer) {
        if (peer !== trustedPeer || request.method !== 'POST' || url.pathname !== '/live/v1/traces' || !sources.has('live')) {
          return reply(response, 403, { ok: false });
        }
        request.url = '/v1/traces';
        return sources.get('live').handle(request, response);
      }
      if (request.method === 'POST' && url.pathname === '/live/v1/traces' && sources.has('live')) {
        const key = process.env.VERIFY_INGEST_KEY;
        if (!key || request.headers.authorization !== 'Bearer ' + key) return reply(response, 403, { ok: false });
        request.url = '/v1/traces';
        return sources.get('live').handle(request, response);
      }
      if (snapshots && request.method === 'GET' && url.pathname === '/live/api/snapshot') {
        const actor = url.searchParams.get('actor');
        const live = sources.get('live').simulation();
        if (!canRead(actor) || !live.actors.has(actor)) return reply(response, 404, { error: 'Actor is no longer active' });
        let pending;
        try { pending = snapshots.request(actor); }
        catch { return reply(response, 429, { error: 'Too many readings in progress' }); }
        return reply(response, 200, await pending);
      }
      const source = /^\/(live|fuzz)(\/api\/.*)$/.exec(url.pathname);
      if (source && sources.has(source[1])) {
        if (source[1] === 'live' && request.method !== 'GET') return reply(response, 405, { ok: false, error: 'read only' });
        request.url = source[2] + url.search;
        return sources.get(source[1]).handle(request, response);
      }
      // a chart's source by its hash, cached for good; a finding in full by its index
      const chart = request.method === 'GET' && /^\/api\/charts\/([0-9a-f]{64})$/.exec(url.pathname);
      if (chart) {
        const found = simulation.chart(chart[1]);
        if (!found) return reply(response, 404, { ok: false, error: 'no chart of that hash' });
        response.writeHead(200, { 'content-type': 'application/json; charset=utf-8', 'cache-control': 'public, max-age=31536000, immutable' });
        return response.end(JSON.stringify(found));
      }
      const finding = request.method === 'GET' && /^\/api\/findings\/(\d+)$/.exec(url.pathname);
      if (finding) {
        const found = simulation.finding(Number(finding[1]));
        return found ? reply(response, 200, found) : reply(response, 404, { ok: false, error: 'no finding of that index' });
      }
      const route = api[`${request.method} ${url.pathname}`];
      if (route) {
        try {
          const answer = await route(request);
          if (answer === PROTOBUF_EMPTY) {
            // OTLP/HTTP's answer: an empty ExportTraceServiceResponse
            response.writeHead(200, { 'content-type': 'application/x-protobuf' });
            response.end();
          } else reply(response, 200, answer);
        } catch (error) {
          reply(response, request.method === 'POST' ? 400 : 500, { ok: false, error: error.message, issues:error.issues });
        }
        return;
      }
      if (request.method === 'GET' && url.pathname === '/api/stream') {
        // First message after every (re)connection is an atomic snapshot.
        // Existing trace clients continue to receive the clock alone.
        const snapshot = url.searchParams.get('snapshot') === '1' ? api['GET /api/world'] : null;
        const client = stream.add(response, snapshot);
        stream.send(snapshot ? { type: 'world' } : { type: 'clock', ...simulation.time.state() }, [client]);
        return;
      }
      if (request.method !== 'GET' && request.method !== 'HEAD') return reply(response, 405, { ok: false, error: 'method not allowed' });
      if (url.pathname.startsWith('/vendor/')) {
        const rest = url.pathname.slice('/vendor/'.length);
        const name = PACKAGES.find((p) => rest === p || rest.startsWith(`${p}/`));
        const file = name && fileUnder(join(MODULES, name), rest.slice(name.length));
        return file ? sendFile(response, file) : reply(response, 404, { ok: false, error: 'no such file' });
      }
      const file = fileUnder(UI, url.pathname);
      if (file) return sendFile(response, file);
      return reply(response, 404, { ok: false, error: existsSync(UI) ? 'no such file' : 'the UI is not here yet (ui/)' });
    } catch (error) {
      log(`${request.method} ${url.pathname}: ${error.stack}`);
      if (!response.headersSent) reply(response, 500, { ok: false, error: error.message });
    }
  });
  await new Promise((done, failed) => { server.once('error', failed); server.listen(port, host, done); });
  const { port: bound } = server.address();
  return {
    url: `http://${host === '0.0.0.0' ? '127.0.0.1' : host}:${bound}`,
    simulation: () => simulation,
    handle: server.listeners('request')[0],
    async close() {
      snapshots?.close();
      for (const child of sources.values()) await child.close();
      clearTimeout(watcher?.late);
      simulation.close();
      stream.close();
      await new Promise((done) => server.close(done));
    },
  };
}
