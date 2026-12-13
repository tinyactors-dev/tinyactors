// `verify server`: one world's simulation over HTTP (AGENTS.md, "The
// server's protocol"). The UI's files at /, the packages it imports at
// /vendor/<package>/..., and /api/health, /api/world, /api/stream (server-
// sent events), /api/commands and POST /api/command.

import { createServer } from 'node:http';
import { createReadStream, existsSync, readFileSync, statSync } from 'node:fs';
import { extname, join, normalize, resolve, sep } from 'node:path';
import { fileURLToPath } from 'node:url';
import { Simulation } from './simulation.mjs';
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
  add(response) {
    response.writeHead(200, { 'content-type': 'text/event-stream', 'cache-control': 'no-store', connection: 'keep-alive', 'x-accel-buffering': 'no' });
    response.write(': verify\n\n');
    const keepalive = setInterval(() => response.write(': keepalive\n\n'), KEEPALIVE);
    const client = { response, keepalive };
    this.clients.add(client);
    response.on('close', () => { clearInterval(keepalive); this.clients.delete(client); });
    return client;
  }
  send(event, to = this.clients) {
    const line = `data: ${json(event)}\n\n`;
    for (const client of to) client.response.write(line);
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
export async function serve(world, { host = '127.0.0.1', port = 8000, watch = false, drive = null, speed = 1, paused = false, log = () => {} } = {}) {
  const stream = new Stream();
  let simulation;
  const attach = (next) => {
    simulation = next;
    simulation.on('event', (event) => stream.send(event));
  };
  const watcher = watch ? await Watch.start(world, { log, speed }) : null;
  if (drive) await drive.seed();
  attach(watcher ? watcher.simulation : await Simulation.start(world, { data: true, drive, log }));
  if (drive) simulation.time.run(1);
  else if (!watcher && !paused) simulation.time.run(speed);

  const api = {
    'GET /api/health': () => ({ ok: true, world: world.name, ...(watcher ? { watching: true, spans: watcher.spans } : {}), ...(drive ? { driving: drive.target } : {}) }),
    'GET /api/world': () => simulation.describe(),
    // beside the simulation's own: keeping a person's session that found something
    'GET /api/commands': () => (watcher ? [] : [...simulation.commands(), ...(!simulation.found.length ? [] : [
      { name: 'finding.keep', args: {}, icon: 'save', group: 'findings', title: `Keep this run: ${simulation.found[0].promise}: ${simulation.found[0].message}` }])]),
    'POST /v1/traces': async (request) => {
      if (!watcher) throw new Error('not watching: verify watch takes traces');
      const chunks = [];
      for await (const chunk of request) chunks.push(chunk);
      await watcher.receive(new Uint8Array(Buffer.concat(chunks)));
      return PROTOBUF_EMPTY;
    },
    'POST /api/command': async (request) => {
      const { name, args = {} } = await body(request);
      if (watcher) throw new Error('a live system takes no commands from Verify');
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
      await simulation.exclusive(() => simulation.apply(name, args));
      return { ok: true };
    },
  };

  const server = createServer(async (request, response) => {
    const url = new URL(request.url, 'http://verify');
    try {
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
          reply(response, request.method === 'POST' ? 400 : 500, { ok: false, error: error.message });
        }
        return;
      }
      if (request.method === 'GET' && url.pathname === '/api/stream') {
        const client = stream.add(response);
        stream.send({ type: 'clock', ...simulation.time.state() }, [client]);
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
    async close() {
      clearTimeout(watcher?.late);
      simulation.close();
      stream.close();
      await new Promise((done) => server.close(done));
    },
  };
}
