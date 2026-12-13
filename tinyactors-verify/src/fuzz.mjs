// `verify fuzz`: episodes of one world with the sampling chooser, a seed
// each, until a monitor reports a finding or the budget is spent. Each
// episode runs its clock deadline by deadline to its horizon, or until
// nothing is due; the episode chart changes each link's condition from
// the chooser as it goes (its weather) and ends at the first finding. A finding comes back with the steps that caused it.

import { Simulation } from './simulation.mjs';

// Answers { episodes, seed, finding, steps } (finding null when none).
export async function fuzz(world, { seed = world.seed, budget = 5000, horizon = 600_000, log = () => {} } = {}) {
  const until = Date.now() + budget;
  let episodes = 0;
  for (let s = seed; episodes === 0 || Date.now() < until; s++) {
    const simulation = await Simulation.start(world, { seed: s, fuzz: { horizon }, log });
    const steps = new Map();
    let finding = null;
    simulation.on('event', (event) => {
      if (event.type === 'step') steps.set(event.id, event);
      else if (event.type === 'finding' && !finding) finding = event;
    });
    try {
      while (!finding && simulation.clock.now < horizon && simulation.host.nextDeadline !== undefined) {
        await simulation.advance(Math.min(simulation.host.nextDeadline, horizon - simulation.clock.now) || 1);
      }
    } finally {
      simulation.close();
    }
    episodes++;
    if (finding) return { episodes, seed: s, finding, steps: chain(steps, finding.cause), names: simulation.actors };
  }
  return { episodes, seed: null, finding: null, steps: [] };
}

// The steps that led to `cause`, oldest first.
function chain(steps, cause) {
  const out = [];
  for (let id = cause; id && steps.has(id) && out.length < 200; id = steps.get(id).cause) out.unshift(steps.get(id));
  return out;
}

export function report(result) {
  if (!result.finding) return `no finding in ${result.episodes} episode${result.episodes === 1 ? '' : 's'}`;
  const f = result.finding;
  const lines = [`finding: ${f.promise}${f.key ? ` (${f.key})` : ''}: ${f.message}`,
    `  seed ${result.seed}, episode ${result.episodes}, at ${f.at} ms; replay with --seed ${result.seed}`, '  caused by:'];
  for (const step of result.steps) {
    const moved = step.exited.length || step.entered.length ? ` ${step.exited.join(',') || '-'} -> ${step.entered.join(',') || '-'}` : '';
    lines.push(`    ${String(step.at).padStart(7)} ms  ${step.chart} #${step.actor} took ${step.event?.name ?? '(start)'}${moved}`);
  }
  return lines.join('\n');
}
