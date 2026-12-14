// Only actors present in the current run belong in the overview. Never
// derive a live label from actor names, which can contain account IDs.
export { identity } from './domain.js';
import { human, important, chartOf } from './domain.js';
import { senderOf } from './layout.js';

// Resolve links in either direction. A part shared across systems shouldn't
// get attached arbitrarily to the first one that happens to call it.
function owners(store, applications) {
  const neighbors = new Map();
  for (const link of store.links?.values() ?? []) {
    const from = senderOf(store, link), to = link.to;
    if (!from) continue;
    for (const [part, other] of [[from, to], [to, from]]) {
      if (!applications.has(other)) continue;
      if (!neighbors.has(part)) neighbors.set(part, new Set());
      neighbors.get(part).add(other);
    }
  }
  return part => {
    if (applications.has(part)) return part;
    const nearby = neighbors.get(part);
    if (nearby?.size === 1) return nearby.values().next().value;
    const device = part?.split('.')[0];
    const same = [...applications].filter(name => name.split('.')[0] === device);
    if (same.length === 1) return same[0];
    return applications.size === 1 ? applications.values().next().value : ':shared';
  };
}

export function galaxies(store) {
  const live = store.mode === 'live';
  const relays = new Set([...store.links?.values() ?? []].map(link => link.actor));
  const actors = [...store.actors.values()].filter(a => a.ended == null && !relays.has(a.id) && important(store, a));
  const applications = new Set(actors.filter(a => store.part(a.group).kind === 'application').map(a => a.group));
  const owner = live ? null : owners(store, applications);
  const systems = new Map(), groups = new Map();
  for (const actor of actors) {
    const part = store.part(actor.group);
    const id = live ? /^([^/]+)\/[0-9]+$/.exec(actor.id)?.[1] : owner(actor.group);
    if (!id || (live && part.kind !== 'application')) continue;
    if (!systems.has(id)) {
      const label = id === ':shared' ? 'Other participants' : human(id);
      systems.set(id, { id, label, groups: [] });
    }
    const chart = chartOf(actor);
    const kind = part.kind;
    const group = [id, kind, kind === 'processor' ? actor.group : chart].join('/');
    if (!groups.has(group)) {
      const title = kind === 'processor' && part.meta?.['html:title'];
      const label = title || store.presentation?.charts?.[chart]?.title || human(chart);
      const cluster = { id: group, label, actors: [] };
      groups.set(group, cluster);
      systems.get(id).groups.push(cluster);
    }
    const cluster = groups.get(group);
    cluster.actors.push(actor);
    if (cluster.actors.length === 2) cluster.label = store.presentation?.charts?.[chart]?.plural || cluster.label;
  }
  return [...systems.values()].sort((a, b) => Number(a.id === ':shared') - Number(b.id === ':shared'));
}
