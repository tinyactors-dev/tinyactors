// The surface to the outside world, read from the images by the core's
// command (`tinyactors disassemble -f json`, tinyactors-core/docs/cli.md):
// every `<send type>` of every loaded chart, and which of them no link,
// built-in processor or Verify itself serves. Reported before a run.
//
// A send whose type is computed (`typeexpr`) is not in the disassembly with
// its type, so it cannot be checked here; it fails at run time.

import { execFile } from 'node:child_process';
import { mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { promisify } from 'node:util';

const run = promisify(execFile);
// The SCXML processor: a send between actors, never a far end.
const INTERNAL = new Set(['inspect', 'publish', 'verify', 'scxml', 'http://www.w3.org/TR/scxml/#SCXMLEventProcessor']);
import { RELAY_TYPE } from './relay.mjs';

export const command = () => process.env.TINYACTORS || 'tinyactors';

// Each `<send type>` of an image: [{ chart, type, events: [...] }].
export async function sendTypes(image) {
  const dir = mkdtempSync(join(tmpdir(), 'verify-surface-'));
  try {
    const path = join(dir, 'image.tai');
    writeFileSync(path, image);
    let stdout;
    try {
      ({ stdout } = await run(command(), ['disassemble', '-f', 'json', path], { maxBuffer: 64 << 20 }));
    } catch (error) {
      if (error.code === 'ENOENT') throw new Error(`the tinyactors command is needed to read the images (tinyactors-core 0.7.0: mise install in tinyactors-verify, or TINYACTORS=<path>)`);
      throw new Error(`tinyactors disassemble failed: ${error.stderr || error.message}`);
    }
    const sends = new Map();
    for (const chart of JSON.parse(stdout).charts) {
      for (const instruction of chart.instructions) {
        if (instruction.opcode !== 'send') continue;
        const type = /\btype (\S+)/.exec(instruction.operands)?.[1];
        if (!type || INTERNAL.has(type)) continue;
        const event = /^event (\S+)/.exec(instruction.operands)?.[1] ?? /^eventexpr (`[^`]*`)/.exec(instruction.operands)?.[1] ?? '?';
        const key = `${chart.name}\u0000${type}`;
        if (!sends.has(key)) sends.set(key, { chart: chart.name, type, events: [] });
        const entry = sends.get(key);
        if (!entry.events.includes(event)) entry.events.push(event);
      }
    }
    return [...sends.values()];
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
}

// The sends no far end serves: [{ part, chart, type, events }]. A send is
// served when it is the relay's own (`relay`), a built-in processor has its type,
// or a link of its type starts at its part (or at any part). A link from
// actors' names (`phone.*`) serves every part: only a run tells which
// actors it matches.
export async function unconnected(world) {
  const parts = new Set([...world.applications, ...world.processors, ...world.drivers, ...world.monitors].map((part) => part.name));
  const served = (part, type) => type === RELAY_TYPE
    || world.builtins.some((builtin) => builtin.type === type)
    || world.links.some((link) => link.type === type && (link.from === null || link.from === part || !parts.has(link.from)));
  const missing = [];
  const check = (part, chart, send) => {
    if (!served(part, send.type)) missing.push({ part, chart, type: send.type, events: send.events });
  };
  for (const application of world.applications) {
    for (const send of await sendTypes(application.image)) check(application.name, send.chart, send);
  }
  if (world.worldImage) {
    const parts = [...world.processors, ...world.drivers, ...world.monitors];
    for (const send of await sendTypes(world.worldImage)) {
      const users = parts.filter((part) => part.chart === send.chart).map((part) => part.name);
      for (const part of users) check(part, send.chart, send);
    }
  }
  return missing;
}

// What each chart of an image accepts, for the buttons of a driver:
// { chart: { parents: { state: parent }, transitions: [{ source, events }] } },
// from `tinyactors states` and `transitions`.
export async function acceptance(image) {
  const read = (what) => readImage(image, what);
  const charts = {};
  for (const chart of await read('states')) {
    charts[chart.name] = { parents: Object.fromEntries(chart.states.map((s) => [s.id, s.parent])), transitions: [] };
  }
  for (const chart of await read('transitions')) {
    charts[chart.name].transitions = chart.transitions
      .filter((t) => t.kind === 'transition' && t.events)
      .map((t) => ({ source: t.source, events: t.events.split(/\s+/) }));
  }
  return charts;
}

// The charts of an image as one of the core command's JSON reports
// (`states`, `transitions`, ...).
export async function readImage(image, what) {
  const dir = mkdtempSync(join(tmpdir(), 'verify-surface-'));
  try {
    const path = join(dir, 'image.tai');
    writeFileSync(path, image);
    return JSON.parse((await run(command(), [what, '-f', 'json', path], { maxBuffer: 64 << 20 })).stdout).charts;
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
}

// The events an actor in `configuration` (its active states) can take by name.
export function accepted(chart, configuration) {
  if (!chart) return [];
  const active = new Set();
  for (let state of configuration) {
    while (state && !active.has(state)) { active.add(state); state = chart.parents[state]; }
  }
  const events = new Set();
  for (const t of chart.transitions) {
    if (!active.has(t.source)) continue;
    for (const event of t.events) if (!/^(done|error)\.|\*/.test(event)) events.add(event.replace(/\.$/, ''));
  }
  return [...events];
}

export function describe(missing) {
  return missing.map((m) => `${m.part}: chart ${m.chart} sends type ${m.type} (${m.events.join(', ')}), which no link serves`);
}
