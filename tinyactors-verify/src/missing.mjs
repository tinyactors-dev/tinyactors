// Missing pieces a search names after its episodes. Before them, the
// core's lint (`tinyactors lint`, rule `unsent-event`, tinyactors-core/
// docs/cli.md) reads each application's charts on their own: an event a
// chart handles that none of the application's charts sends, so only the
// world can. After them: each such event that never arrived in any
// episode (the world lacks a piece, or no episode reached it), and each
// observation kind no monitor's transition reads (a promise nobody
// checks).
//
// The world's charts are not linted with the application's: a link
// answers with an event its far end names at run time, so lint would not
// know what arrives. The run does.

import { execFile } from 'node:child_process';
import { mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { promisify } from 'node:util';
import { command, readImage } from './surface.mjs';
import { monitorSubscriptions } from './world.mjs';

const run = promisify(execFile);

// The events each application waits for that only the world can send:
// [{ application, chart, state, event }]. An application loaded from a
// .tai image has no charts to lint. Lint checks `unsent-event` only for
// charts compiled together, so a one-chart application is linted beside
// an empty chart.
export async function awaited(world) {
  const out = [];
  const dir = mkdtempSync(join(tmpdir(), 'verify-lint-'));
  const none = join(dir, 'none.scxml');
  writeFileSync(none, '<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0" name="verify.none"><final id="none"/></scxml>');
  try {
    for (const application of world.applications) {
      if (!application.files?.length) continue;
      const files = application.files.length === 1 ? [...application.files, none] : application.files;
      let stdout;
      try {
        ({ stdout } = await run(command(), ['lint', '-f', 'json', ...files], { maxBuffer: 64 << 20 }));
      } catch (error) {
        if (error.code === 'ENOENT') throw new Error('the tinyactors command is needed to lint the charts (mise install in tinyactors-verify, or TINYACTORS=<path>)');
        ({ stdout } = error); // lint exits 1 for a denied rule; its findings are still on stdout
      }
      for (const f of JSON.parse(stdout).findings) {
        if (f.rule === 'unsent-event') out.push({ application: application.name, chart: f.chart, state: f.state ?? null, event: f.event });
      }
    }
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
  return out;
}

// Reading a kind requires both a subscription to its source and a native
// SCXML transition. A guard may be false on any particular occurrence.
export async function readers(world) {
  const read = new Set(['condition', ...(world.picture ?? []).flatMap(p => p.observations)]);
  const handlers = new Map();
  for (const image of [world.runtimeImage, world.worldImage].filter(Boolean)) {
    for (const chart of await readImage(image, 'transitions')) {
      handlers.set(chart.name, chart.transitions.flatMap(t => t.events?.split(/\s+/) ?? []));
    }
  }
  const boundary = ['unanswered', 'answers', 'errors', 'shadow'];
  for (const {name, subscriptions} of monitorSubscriptions(world, boundary)) {
    const chart = world.monitors.find(m => m.name === name)?.chart ?? name;
    const patterns = handlers.get(chart) ?? [];
    const all = world.monitors.find(m => m.name === name)?.subscriptions ?? subscriptions;
    for (const {from, events, as} of all) {
      for (const event of as ? [as] : events) {
        if (patterns.some(p => p === '*' || event === p || event.startsWith(p.replace(/\.\*?$/, '') + '.'))) {
          read.add(from === '*' ? event : from + ' ' + event);
        }
      }
    }
  }
  return read;
}

// Count each observation once at the episode, including those nobody reads.
export function tally(seen, run) {
  for (const step of run.steps) {
    if (step.type !== 'step' || !step.event) continue;
    const group = run.actors.get(step.actor)?.group;
    if (group) seen.arrived.add(`${group} ${step.event.name}`);
    if (step.chart !== 'episode' || step.event.name !== 'observation') continue;
    const {source, kind} = step.event.data ?? {};
    if (!kind) continue;
    const key = source ? source + ' ' + kind : kind;
    seen.observed.set(key, (seen.observed.get(key) ?? 0) + 1);
  }
  return seen;
}

export const seen = () => ({ arrived: new Set(), observed: new Map() });

// { never: the awaited events no episode delivered, unread: [{ kind, count }] }.
export function missing({ awaited = [], read = new Set() }, seen) {
  const counts = new Map();
  for (const [key, count] of seen.observed) {
    const kind = key.slice(key.indexOf(' ') + 1);
    if (!read.has(key) && !read.has(kind)) counts.set(kind, (counts.get(kind) ?? 0) + count);
  }
  return {
    never: awaited.filter((w) => !seen.arrived.has(`${w.application} ${w.event}`)),
    unread: [...counts].map(([kind, count]) => ({ kind, count })),
  };
}

export function describe({ never, unread }, episodes) {
  const lines = [];
  const n = `${episodes} episode${episodes === 1 ? '' : 's'}`;
  if (never.length) {
    lines.push(`waited for and never sent in ${n} (only the world sends these: lint's unsent-event):`);
    for (const w of never) lines.push(`  ${w.application}: ${w.chart}${w.state ? ` in ${w.state}` : ''} waits for ${w.event}`);
  }
  if (unread.length) {
    lines.push(`observed and read by no monitor in ${n}:`);
    for (const u of unread) lines.push(`  ${u.kind} (${u.count} time${u.count === 1 ? '' : 's'})`);
  }
  return lines;
}
