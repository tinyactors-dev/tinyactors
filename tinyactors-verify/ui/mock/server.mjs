#!/usr/bin/env node
// A recorded run, served in the shapes of AGENTS.md ("The server's
// protocol") for building the UI without `verify server`: world.json is
// /api/world, stream.jsonl is /api/stream (each line one event, `t` the
// milliseconds after the start at which it was sent), replayed in a loop.
// Commands do not change the recording; they send the event the real
// server would send for them (a link's condition, a chosen answer, time).
//
//   node ui/mock/server.mjs [--port 8010]
import { readFile } from 'node:fs/promises';
import { createServer } from 'node:http';
import { extname, join, normalize } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = fileURLToPath(new URL('.', import.meta.url));
const ui = join(here, '..');
const modules = join(ui, '..', 'node_modules');
const port = Number(process.argv[process.argv.indexOf('--port') + 1]) || 8010;
const world = JSON.parse(await readFile(join(here, 'world.json'), 'utf8'));
const stream = (await readFile(join(here, 'stream.jsonl'), 'utf8')).trim().split('\n').map((l) => JSON.parse(l));
const LENGTH = stream.at(-1).t + 2000;
const ICONS = { up: 'wifi', down: 'wifi-off', slow: 'snail', failing: 'zap-off', lossy: 'mail-x', duplicating: 'copy', reordering: 'shuffle' };

const clients = new Set();
const send = (e) => { for (const res of clients) res.write(`data: ${JSON.stringify(e)}\n\n`); };
let clock = { now: 0, running: true, speed: 1 };
let played = 0; let next = 0; const open = new Map();
const conditions = {};
const restart = () => { played = 0; next = 0; open.clear(); for (const l of world.links) conditions[l.id] = l.condition; send({ type: 'world' }); };
restart();

setInterval(() => {
  if (!clock.running) return;
  played += 50 * clock.speed;
  if (played >= LENGTH) restart();
  while (next < stream.length && stream[next].t <= played) {
    const { t, ...e } = stream[next++];
    if (e.type === 'link') conditions[e.id] = e.condition;
    if (e.type === 'choice') open.set(e.id, e);
    send(e);
  }
  clock.now = Math.round(played);
  send({ type: 'clock', ...clock });
}, 50);

function commands() {
  const list = [
    { name: 'clock.run', args: {}, icon: 'play', group: 'time', title: 'Run' },
    { name: 'clock.pause', args: {}, icon: 'pause', group: 'time', title: 'Pause' },
    { name: 'clock.fast', args: {}, icon: 'fast-forward', group: 'time', title: 'Run fast' },
    { name: 'rewind', args: { at: 0 }, icon: 'rewind', group: 'time', title: 'Rewind to the start' },
  ];
  for (const l of world.links)
    for (const condition of l.conditions)
      if (condition !== conditions[l.id]) list.push({ name: 'link.condition', args: { link: l.id, condition }, icon: ICONS[condition], group: 'links', title: `${l.from} to ${l.to}: ${condition}`, target: l.actor });
  for (const q of open.values())
    for (const o of q.options) list.push({ name: 'choice.answer', args: { id: q.id, value: o.value }, icon: 'hand', group: 'choices', title: `${q.question}: ${o.value}`, target: q.actor });
  return list;
}

function run(name, args) {
  if (name === 'clock.run') clock = { ...clock, running: true, speed: 1 };
  else if (name === 'clock.fast') clock = { ...clock, running: true, speed: 4 };
  else if (name === 'clock.pause') clock = { ...clock, running: false };
  else if (name === 'rewind') restart();
  else if (name === 'link.condition') { conditions[args.link] = args.condition; send({ type: 'link', id: args.link, condition: args.condition, at: clock.now }); }
  else if (name === 'choice.answer') { if (!open.delete(args.id)) return { ok: false, error: 'no such question' }; send({ type: 'chosen', id: args.id, value: args.value, at: clock.now }); }
  else return { ok: false, error: `unknown command ${name}` };
  send({ type: 'clock', ...clock });
  return { ok: true };
}

const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.svg': 'image/svg+xml', '.json': 'application/json' };
const json = (res, value) => { res.writeHead(200, { 'content-type': 'application/json' }); res.end(JSON.stringify(value)); };
createServer(async (req, res) => {
  const path = decodeURIComponent(new URL(req.url, 'http://x').pathname);
  if (path === '/api/health') return json(res, { ok: true, world: world.name });
  if (path === '/api/world') return json(res, { ...world, links: world.links.map((l) => ({ ...l, condition: conditions[l.id] })), clock });
  if (path === '/api/commands') return json(res, commands());
  if (path === '/api/command' && req.method === 'POST') {
    let body = ''; for await (const chunk of req) body += chunk;
    const { name, args } = JSON.parse(body || '{}');
    return json(res, run(name, args ?? {}));
  }
  if (path === '/api/stream') {
    res.writeHead(200, { 'content-type': 'text/event-stream', 'cache-control': 'no-cache' });
    clients.add(res); req.on('close', () => clients.delete(res));
    return;
  }
  const file = path.startsWith('/vendor/') ? join(modules, normalize(path.slice(8))) : join(ui, normalize(path === '/' ? 'index.html' : path));
  try { const body = await readFile(file); res.writeHead(200, { 'content-type': TYPES[extname(file)] ?? 'application/octet-stream' }); res.end(body); }
  catch { res.writeHead(404); res.end('not found'); }
}).listen(port, () => console.log(`verify (recorded): http://localhost:${port}`));
