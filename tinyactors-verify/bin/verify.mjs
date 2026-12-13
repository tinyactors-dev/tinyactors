#!/usr/bin/env node
// verify server <world> [--host H] [--port P]
// verify fuzz <world> [--seed N] [--budget MS] [--horizon MS]
//
// <world> is a world file, or a directory holding world.xml. Before either
// runs, every <send type> of the loaded charts that no link serves is
// reported on standard error.

import { parseArgs } from 'node:util';
import { loadWorld } from '../src/world.mjs';
import { describe, unconnected } from '../src/surface.mjs';
import { serve } from '../src/server.mjs';
import { fuzz, report } from '../src/fuzz.mjs';

const USAGE = `usage: verify server <world> [--host H] [--port P]
       verify fuzz <world> [--seed N] [--budget MS] [--horizon MS]`;

function fail(message, status = 2) {
  process.stderr.write(`verify: ${message}\n`);
  process.exit(status);
}

const [command, ...rest] = process.argv.slice(2);
if (command !== 'server' && command !== 'fuzz') fail(USAGE);
let parsed;
try {
  parsed = parseArgs({ args: rest, allowPositionals: true, options: {
    host: { type: 'string', default: '127.0.0.1' }, port: { type: 'string', default: '8000' },
    seed: { type: 'string' }, budget: { type: 'string', default: '5000' }, horizon: { type: 'string', default: '600000' },
    verbose: { type: 'boolean', short: 'v', default: false },
  } });
} catch (error) { fail(`${error.message}\n${USAGE}`); }
const { values, positionals } = parsed;
if (positionals.length !== 1) fail(USAGE);
const log = values.verbose || command === 'server' ? (line) => process.stderr.write(`${line}\n`) : () => {};

let world;
try {
  world = await loadWorld(positionals[0]);
  world.unconnected = await unconnected(world);
} catch (error) { fail(error.message, 1); }
for (const line of describe(world.unconnected)) process.stderr.write(`verify: no far end: ${line}\n`);

if (command === 'server') {
  const server = await serve(world, { host: values.host, port: Number(values.port), log });
  process.stderr.write(`verify: ${world.name} at ${server.url}\n`);
  const stop = async () => { await server.close(); process.exit(0); };
  process.on('SIGTERM', stop);
  process.on('SIGINT', stop);
} else {
  const result = await fuzz(world, {
    seed: values.seed === undefined ? world.seed : Number(values.seed),
    budget: Number(values.budget), horizon: Number(values.horizon), log,
  });
  process.stdout.write(`${report(result)}\n`);
  process.exit(result.finding ? 1 : 0);
}
