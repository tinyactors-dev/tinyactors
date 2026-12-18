// What a population of the memory program's counter chart takes, in whole
// bytes, from costs.json: the sizes and rules `mise run layout -- --costs`
// in tinyactors-core reads from the debug information of a build and checks
// against a run. Memory comes in whole records, slots and pages, and on
// QuickJS in whole blocks and arenas, so every number here counts them.

/** The smallest power of two, from 16, that is at least `least`. */
function powerOfTwo(least) {
  let n = 16;
  while (n < least) n *= 2;
  return n;
}

const ceilDivide = (a, b) => Math.floor((a + b - 1) / b);

/** The core's pools for `actors` actors (maxActors), part by part. */
export function core(costs, actors) {
  const c = costs.core;
  const perPage = Math.floor(c.page / c.slabSlot);
  const pages = ceilDivide(actors, perPage);
  const stringPages = ceilDivide(c.stringBase + c.stringsPerActor * actors, c.page);
  const parts = [
    { part: 'records', bytes: c.record * actors, rule: `${c.record} B each` },
    { part: 'links', bytes: c.links * actors, rule: `${c.links} B each` },
    { part: 'generations', bytes: c.generation * actors, rule: `${c.generation} B each` },
    { part: 'session index', bytes: c.indexSlot * powerOfTwo(2 * actors), rule: `${powerOfTwo(2 * actors).toLocaleString('en')} slots of ${c.indexSlot} B` },
    { part: 'name index', bytes: c.indexSlot * powerOfTwo(actors + Math.floor(actors / 4)), rule: `${powerOfTwo(actors + Math.floor(actors / 4)).toLocaleString('en')} slots of ${c.indexSlot} B` },
    { part: 'instances', bytes: pages * (c.page + c.pageRecord), rule: `${pages.toLocaleString('en')} pages of ${c.page} B and a ${c.pageRecord} B record, ${perPage} instances of ${c.instance} B in ${c.slabSlot} B slots to a page` },
    { part: 'strings', bytes: stringPages * (c.page + c.pageRecord), rule: `${stringPages.toLocaleString('en')} pages of ${c.page} B and a ${c.pageRecord} B record, for ${c.stringBase.toLocaleString('en')} B and ${c.stringsPerActor} B an actor` },
  ];
  return { parts, total: parts.reduce((sum, { bytes }) => sum + bytes, 0) };
}

/** The arena a block of `bytes` goes to: its class, how many share an arena, the arena's bytes; null for a block of its own. */
export function arenaOf(costs, bytes) {
  const q = costs.quickjs;
  const withHeader = ceilDivide(bytes, q.align) * q.align + q.blockHeader;
  const block = q.classes.find((size) => size >= withHeader);
  if (block === undefined) return null;
  const perArena = Math.floor((q.arena - q.arenaHeader) / block);
  return { block, perArena, arena: q.arenaHeader + perArena * block + q.mallocHeader };
}

/**
 * What QuickJS holds for `actors` sessions with serials 1 to `actors`, each
 * started, or each after one event (`handled`): their blocks by class, in
 * whole arenas.
 */
export function quickjs(costs, actors, { handled = false } = {}) {
  const q = costs.quickjs;
  const blocks = handled ? q.handled : q.started;
  const classes = new Map();
  let alone = 0;
  for (let digits = 1; 10 ** (digits - 1) <= actors; digits++) {
    const count = Math.min(10 ** digits - 1, actors) - 10 ** (digits - 1) + 1;
    for (const { part, bytes, digits: perDigit } of blocks) {
      const size = bytes + perDigit * digits;
      const arena = arenaOf(costs, size);
      if (!arena) {
        alone += count * (size + q.blockHeader + q.mallocHeader);
        continue;
      }
      const entry = classes.get(arena.block) ?? { ...arena, blocks: 0, parts: new Set() };
      entry.blocks += count;
      entry.parts.add(part);
      classes.set(arena.block, entry);
    }
  }
  const rows = [...classes.values()].sort((a, b) => a.block - b.block).map((entry) => {
    const arenas = ceilDivide(entry.blocks, entry.perArena);
    return { ...entry, parts: [...entry.parts], arenas, bytes: arenas * entry.arena };
  });
  return { classes: rows, alone, total: rows.reduce((sum, { bytes }) => sum + bytes, 0) + alone };
}

/** `bytes` in the largest decimal unit it reaches: "195.8 MB". */
export function inUnits(bytes) {
  const units = [['GB', 1e9], ['MB', 1e6], ['KB', 1e3]];
  for (const [unit, size] of units)
    if (bytes >= size) return `${(bytes / size).toLocaleString('en', { maximumFractionDigits: 1 })} ${unit}`;
  return `${bytes} B`;
}

/** `bytes` with its digits grouped: "195,765,968 B". */
export const exactly = (bytes) => `${bytes.toLocaleString('en')} B`;
