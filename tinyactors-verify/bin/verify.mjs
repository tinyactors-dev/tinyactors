#!/usr/bin/env node
// verify server <world> [--host H] [--port P] [--speed N] [--paused]
// verify fuzz <world> [--seed N] [--budget MS] [--horizon MS] [--no-keep]
// verify watch <world> [--host H] [--port P]
// verify drive <world> --target URL [--token LINK=TOKEN]... [--host H] [--port P]
// verify mcp
//
// server starts the simulation running, --speed N times as fast as real
// time (default 10), its drivers sampling; --paused starts it paused.
// fuzz replays the world's kept findings first, then searches; it exits
// with 1 for a finding, 3 for a harness error (a kept finding that no
// longer replays), 0 for none.
// <world> is a world file, or a directory holding world.xml. Before either
// runs, every <send type> of the loaded charts that no link serves is
// reported on standard error.
// watch serves the UI and the protocol for a live system: its host posts
// OTLP/HTTP traces to /v1/traces (src/watch.mjs).
// drive serves a simulation whose driven links (the world file's <drive>)
// also make each request of the live system at --target, with that link's
// test account's bearer token; the drivers hear its answers, and the
// shadow monitor holds them to the world's predictions (src/drive.mjs).
// mcp serves the tool `verify` over stdio: fuzz, its text as the result
// (src/mcp.mjs).

import { parseArgs } from 'node:util';
import { loadWorld } from '../src/world.mjs';
import { describe, unconnected } from '../src/surface.mjs';
import { serve } from '../src/server.mjs';
import { fuzzCommand } from '../src/fuzz.mjs';
import { serveMCP } from '../src/mcp.mjs';
import { Drive } from '../src/drive.mjs';

const USAGE = `usage: verify server <world> [--host H] [--port P] [--speed N] [--paused]
       verify watch <world> [--host H] [--port P]
       verify drive <world> --target URL [--token LINK=TOKEN]... [--host H] [--port P]
       verify fuzz <world> [--seed N] [--budget MS] [--horizon MS] [--no-keep]
       verify mcp`;

function fail(message, status = 2) {
  process.stderr.write(`verify: ${message}\n`);
  process.exit(status);
}

const [command, ...rest] = process.argv.slice(2);
if (command === 'mcp') {
  if (rest.length) fail(USAGE);
  await serveMCP();
} else {
  if (!['server', 'watch', 'drive', 'fuzz'].includes(command)) fail(USAGE);
  let parsed;
  try {
    parsed = parseArgs({ args: rest, allowPositionals: true, options: {
      host: { type: 'string', default: '127.0.0.1' }, port: { type: 'string', default: '8000' },
      seed: { type: 'string' }, budget: { type: 'string', default: '5000' }, horizon: { type: 'string', default: '600000' },
      verbose: { type: 'boolean', short: 'v', default: false },
      'no-keep': { type: 'boolean', default: false },
      speed: { type: 'string', default: '10' }, paused: { type: 'boolean', default: false },
      target: { type: 'string' }, token: { type: 'string', multiple: true, default: [] },
    } });
  } catch (error) { fail(`${error.message}\n${USAGE}`); }
  const { values, positionals } = parsed;
  if (positionals.length !== 1) fail(USAGE);
  const log = values.verbose || command !== 'fuzz' ? (line) => process.stderr.write(`${line}\n`) : () => {};

  if (command === 'drive' && !values.target) fail(`drive needs --target, the live system's URL\n${USAGE}`);
  if (command === 'server' || command === 'watch' || command === 'drive') {
    let world;
    try {
      world = await loadWorld(positionals[0]);
      world.unconnected = await unconnected(world);
    } catch (error) { fail(error.message, 1); }
    // a live system serves its own sends: only a simulation needs links for them
    if (command !== 'watch') for (const line of describe(world.unconnected)) process.stderr.write(`verify: no far end: ${line}\n`);
    const tokens = Object.fromEntries(values.token.map((pair) => [pair.slice(0, pair.indexOf('=')), pair.slice(pair.indexOf('=') + 1)]));
    const drive = command === 'drive' ? new Drive(world, { target: values.target, tokens }) : null;
    const server = await serve(world, { host: values.host, port: Number(values.port), watch: command === 'watch', drive, log,
      ...(command === 'server' ? { speed: Number(values.speed), paused: values.paused,
        liveWorld: process.env.VERIFY_WATCH_WORLD ? await loadWorld(process.env.VERIFY_WATCH_WORLD) : undefined,
        trustedPeer: process.env.VERIFY_EXE_PEER,
        livePort: Number(process.env.VERIFY_WATCH_PORT ?? 0) } : {}) });
    process.stderr.write(`verify: ${world.name} at ${server.url}\n`);
    if (drive) process.stderr.write(`verify: driving ${values.target} through ${world.drives.flatMap((d) => d.links).join(', ')}\n`);
    if (command === 'watch') process.stderr.write(`verify: watching: send the live host's OTLP traces to ${server.url}/v1/traces\n`);
    const stop = async () => { await server.close(); process.exit(0); };
    process.on('SIGTERM', stop);
    process.on('SIGINT', stop);
  } else {
    const { notes, text, status } = await fuzzCommand(positionals[0], {
      seed: values.seed === undefined ? undefined : Number(values.seed),
      budget: Number(values.budget), horizon: Number(values.horizon), keep: !values['no-keep'], log,
    });
    for (const line of notes) process.stderr.write(`${line}\n`);
    if (text) process.stdout.write(`${text}\n`);
    process.exit(status);
  }
}
