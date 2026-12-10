// Soak: steady-state order turnover on a fixed-capacity region.
//
// Keeps a fixed population of live named ECMAScript orders while continuously
// turning them over through payment invokes, delayed timeouts, cancellations,
// hibernation/wakes, and natural completion. Checks that region bytes never
// grow in steady state, QuickJS heap stays bounded, and neither spawn nor
// dead-session miss lookup latency degrades across many full lifetimes.

const P = bench.params;
const cfg = {
  population: Math.max(128, P.population ?? bench.scaled(4000)),
  churnRate: P.churnRate ?? Math.max(250, Math.round((P.population ?? bench.scaled(4000)) * 2)),
  hibernateShare: P.hibernateShare ?? 0.05,
  cancelShare: P.cancelShare ?? 0.15,
  terminateShare: P.terminateShare ?? 0.1,
  missProbes: P.missProbes ?? 64,
};

const MB = (bytes) => bytes / 1048576;
const fmt = (n) => String(Math.round(n)).replace(/\B(?=(\d{3})+(?!\d))/g, ',');

// Size the region up front for live orders + concurrent payment invokes + probe.
const maxActors = Math.max(cfg.population * 2 + 512, 1024);
bench.addSystem('orders', {
  charts: ['charts/order.scxml', 'charts/probe.scxml'],
  config: {
    maxActors,
    maxEvents: Math.max(maxActors * 2, 4096),
    maxTimers: Math.max(maxActors * 2, 4096),
    quantum: 400,
    tracing: P.tracing ?? 'disabled',
  },
});

const probe = bench.spawn('orders', 'probe', { name: 'health-probe' })[0];
const rng = bench.rng(2026);

// Fixed-size slot ring for active orders (zero unbounded arrays in the script).
// [0, hotCount) churn rapidly; [hotCount, population) turn over slowly so cold
// orders actually hibernate on CLOCK sweeps and wake when events arrive.
// stage: 0 = pending, 1 = paying (payment child invoked), 2 = fulfilling (shipped)
const ids = new Array(cfg.population);
const stages = new Uint8Array(cfg.population);
const hotCount = Math.max(64, Math.floor(cfg.population * 0.85));
const coldCount = cfg.population - hotCount;
let filled = 0;
let hotCursor = 0;
let coldCursor = 0;
let coldTick = 0;
let sequence = 0;

// Fixed-size ring of recently ended session IDs for miss-lookup probes.
const DEAD_RING = 256;
const deadIDs = new Array(DEAD_RING);
let deadCursor = 0;
let deadCount = 0;
const recordDead = (id) => {
  deadIDs[deadCursor] = id;
  deadCursor = (deadCursor + 1) % DEAD_RING;
  if (deadCount < DEAD_RING) deadCount++;
};

const state = {
  phase: 'ramp',
  steadyAt: 0,
  steadyRegionBytes: 0,
  steadyJSHeap: 0,
  peakJSHeap: 0,
  shipped: 0,
  completed: 0,
  cancelled: 0,
  terminated: 0,
  earlySpawnUs: [],
  lateSpawnUs: [],
  earlyMissUs: [],
  lateMissUs: [],
  probeLatMs: [],
  tickSpawnUs: [],
  tickMissUs: [],
};
globalThis.soak = state;

function orderData(seq) {
  return {
    orderID: `ord-${seq}`,
    amount: 500 + (seq % 20000),
    items: [`sku-${seq % 64}`, `sku-${(seq + 17) % 64}`],
  };
}

function spawnOrder(slot) {
  const seq = ++sequence;
  const id = bench.spawn('orders', 'order', {
    name: `order-${seq}`,
    data: orderData(seq),
  })[0];
  ids[slot] = id;
  stages[slot] = 0;
  return id;
}

function median(values) {
  if (!values.length) return 0;
  const sorted = [...values].sort((a, b) => a - b);
  return sorted[Math.floor(sorted.length / 2)];
}

function pushWindow(early, late, value) {
  if (early.length < 3) early.push(value);
  late.push(value);
  if (late.length > 5) late.shift();
}

bench.on('order.shipped', () => { state.shipped++; });
bench.on('pong', (d) => { state.probeLatMs.push(bench.now() - d.t); });
bench.every(100, () => bench.send(probe, 'ping', { t: bench.now() }));

// Advance one order along its lifecycle, replacing finished orders in place.
function stepSlot(slot, forceEnd) {
  const id = ids[slot];
  if (!bench.alive(id)) {
    recordDead(id);
    spawnOrder(slot);
    return 1;
  }
  const st = stages[slot];
  if (forceEnd || st >= 2) {
    const roll = rng();
    if (roll < cfg.terminateShare) {
      bench.terminate(id);
      state.terminated++;
    } else if (roll < cfg.terminateShare + cfg.cancelShare) {
      bench.send(id, 'cancel');
      state.cancelled++;
    } else {
      bench.send(id, 'deliver');
      state.completed++;
    }
    recordDead(id);
    spawnOrder(slot);
    return 1;
  }
  if (st === 0) {
    if (rng() < cfg.cancelShare) {
      bench.send(id, 'cancel');
      state.cancelled++;
      recordDead(id);
      spawnOrder(slot);
      return 1;
    }
    bench.send(id, 'pay');
    stages[slot] = 1;
    return 0;
  }
  // stage 1: payment child completes in 15ms; send deliver once fulfilling
  if (rng() < cfg.cancelShare) {
    bench.send(id, 'cancel');
    state.cancelled++;
    recordDead(id);
    spawnOrder(slot);
    return 1;
  }
  bench.send(id, 'deliver');
  stages[slot] = 2;
  return 0;
}

state.churnBurst = (fraction) => {
  if (state.phase !== 'steady') return;
  const count = Math.max(1, Math.round(cfg.population * fraction));
  let replaced = 0;
  for (let i = 0; i < count; i++) {
    const slot = (hotCursor + i) % cfg.population;
    replaced += stepSlot(slot, true);
  }
  hotCursor = (hotCursor + count) % hotCount;
  bench.log(`churn burst: replaced ${fmt(replaced)} orders`);
};

state.cancelWave = (fraction) => {
  if (state.phase !== 'steady') return;
  const count = Math.max(1, Math.round(cfg.population * fraction));
  let cancelled = 0;
  for (let i = 0; i < count; i++) {
    const slot = rng.int(0, cfg.population - 1);
    if (stages[slot] === 1 && bench.alive(ids[slot])) {
      bench.send(ids[slot], 'cancel');
      recordDead(ids[slot]);
      spawnOrder(slot);
      cancelled++;
      state.cancelled++;
    }
  }
  bench.log(`cancel wave: cancelled ${fmt(cancelled)} in-flight orders`);
};

// Ramp to steady population, then continuously churn orders and probe misses.
const TICK_MS = 25;
let churnAcc = 0;
bench.every(TICK_MS, () => {
  if (state.phase === 'ramp') {
    const batch = Math.min(cfg.population - filled, 512);
    for (let i = 0; i < batch; i++) spawnOrder(filled++);
    if (filled >= cfg.population) {
      state.phase = 'steady';
      state.steadyAt = bench.now();
      bench.log(`ramp done: ${fmt(cfg.population)} orders live (maxActors ${fmt(maxActors)})`);
    }
    return;
  }

  churnAcc += (cfg.churnRate * TICK_MS) / 1000;
  const steps = Math.min(Math.floor(churnAcc), Math.max(64, Math.round(cfg.population * 0.25)));
  churnAcc -= steps;
  if (steps <= 0) return;

  let spawns = 0;
  const t0 = bench.now();
  for (let i = 0; i < steps; i++) {
    spawns += stepSlot(hotCursor, false);
    hotCursor = (hotCursor + 1) % hotCount;
  }
  if (coldCount > 0 && ++coldTick % 20 === 0) {
    const coldSteps = Math.max(1, Math.min(coldCount, Math.round(coldCount * 0.08)));
    for (let i = 0; i < coldSteps; i++) {
      spawns += stepSlot(hotCount + coldCursor, false);
      coldCursor = (coldCursor + 1) % coldCount;
    }
  }
  const dtMs = bench.now() - t0;
  if (spawns > 0) state.tickSpawnUs.push((dtMs * 1000) / spawns);

  if (deadCount > 0) {
    const probes = Math.min(cfg.missProbes, deadCount);
    const m0 = bench.now();
    for (let i = 0; i < probes; i++) bench.alive(deadIDs[i]);
    const mMs = bench.now() - m0;
    state.tickMissUs.push((mMs * 1000) / probes);
  }
});

// Periodically hibernate cold orders; they wake when coldCursor reaches them.
bench.every(350, () => {
  if (state.phase !== 'steady' || cfg.hibernateShare <= 0) return;
  const max = Math.max(8, Math.round(cfg.population * cfg.hibernateShare));
  bench.hibernate('orders', { max, scan: cfg.population });
});

// Sample steady-state metrics once a second.
let steadySeconds = 0;
let prevDelivered = 0;
let prevSpawned = 0;
bench.every(1000, () => {
  const s = bench.stats('orders');
  const rss = bench.rss();
  const lifetimes = s.spawned / cfg.population;
  const deliveredRate = s.delivered - prevDelivered;
  const spawnRate = s.spawned - prevSpawned;
  prevDelivered = s.delivered;
  prevSpawned = s.spawned;
  const spawnUs = median(state.tickSpawnUs);
  const missUs = median(state.tickMissUs);
  const probeMs = median(state.probeLatMs);
  state.tickSpawnUs.length = 0;
  state.tickMissUs.length = 0;
  state.probeLatMs.length = 0;

  if (state.phase === 'steady') {
    steadySeconds++;
    if (steadySeconds === 1) {
      state.steadyRegionBytes = s.regionBytes;
      state.steadyJSHeap = s.jsHeap;
    }
    if (s.jsHeap > state.peakJSHeap) state.peakJSHeap = s.jsHeap;
    if (spawnUs > 0) pushWindow(state.earlySpawnUs, state.lateSpawnUs, spawnUs);
    if (missUs > 0) pushWindow(state.earlyMissUs, state.lateMissUs, missUs);
  }

  bench.metric('turnover.lifetimes', lifetimes);
  bench.metric('turnover.spawned', s.spawned);
  bench.metric('memory.regionMB', MB(s.regionBytes));
  bench.metric('memory.hostMB', MB(s.hostAllocatedBytes));
  bench.metric('memory.jsHeapMB', MB(s.jsHeap));
  bench.metric('memory.jsTablesMB', MB(s.jsTableBytes));
  bench.metric('memory.rssMB', MB(rss));
  bench.metric('tables.jsInstances', s.jsInstances);
  bench.metric('tables.jsPayloads', s.jsPayloads);
  bench.metric('latencyUs.spawn', spawnUs);
  bench.metric('latencyUs.missLookup', missUs);
  bench.metric('latencyMs.probe', probeMs);

  const tracePart = s.traceRecordsTotal > 0 || s.traceRecordsLost > 0
    ? ` · trace ${fmt(s.traceRecordsTotal)} (lost ${fmt(s.traceRecordsLost)})`
    : '';
  bench.log(
    `${state.phase} · ${lifetimes.toFixed(1)}x pop (+${fmt(spawnRate)}/s) · ` +
    `live ${fmt(s.actors)}/${fmt(s.actorsCap)} (hib ${fmt(s.hibernated)}) · ` +
    `${fmt(deliveredRate)} ev/s · region ${MB(s.regionBytes).toFixed(1)} MB · ` +
    `host ${MB(s.hostAllocatedBytes).toFixed(1)} MB · ` +
    `js ${MB(s.jsHeap).toFixed(1)} MB (pay ${fmt(s.jsPayloads)}) · ` +
    `rss ${MB(rss).toFixed(1)} MB · ` +
    `spawn ${spawnUs.toFixed(1)}us · miss ${missUs.toFixed(1)}us${tracePart}`
  );
});

bench.describeMetric('turnover', { title: 'Turnover', unit: 'lifetimes and total spawned' });
bench.describeMetric('memory', { title: 'Memory', unit: 'MB (region, host, QuickJS heap/tables, RSS)' });
bench.describeMetric('tables', { title: 'Datamodel tables', unit: 'live instances and payloads' });
bench.describeMetric('latencyUs', { title: 'Spawn and miss lookup', unit: 'µs per call (median)' });
bench.describeMetric('latencyMs', { title: 'Health probe latency', unit: 'ms (median)' });

bench.onFinish(() => {
  const s = bench.stats('orders');
  const earlySpawn = median(state.earlySpawnUs);
  const lateSpawn = median(state.lateSpawnUs);
  const earlyMiss = median(state.earlyMissUs);
  const lateMiss = median(state.lateMissUs);
  const row = {
    population: cfg.population,
    spawned: s.spawned,
    lifetimes: Math.round((s.spawned / cfg.population) * 10) / 10,
    liveActors: s.actors,
    regionMB: Math.round(MB(s.regionBytes) * 10) / 10,
    hostAllocatedMB: Math.round(MB(s.hostAllocatedBytes) * 10) / 10,
    steadyJSHeapMB: Math.round(MB(state.steadyJSHeap) * 10) / 10,
    finalJSHeapMB: Math.round(MB(s.jsHeap) * 10) / 10,
    peakJSHeapMB: Math.round(MB(state.peakJSHeap) * 10) / 10,
    jsPayloads: s.jsPayloads,
    earlySpawnUs: Math.round(earlySpawn * 10) / 10,
    lateSpawnUs: Math.round(lateSpawn * 10) / 10,
    earlyMissUs: Math.round(earlyMiss * 10) / 10,
    lateMissUs: Math.round(lateMiss * 10) / 10,
    hibernations: s.hibernations,
    wakes: s.wakes,
    droppedErrors: s.droppedErrors,
    faults: s.faults,
  };
  bench.result(row);
  bench.log(
    `${fmt(s.spawned)} spawned (${row.lifetimes}x pop) · region ${row.regionMB} MB · ` +
    `host ${row.hostAllocatedMB} MB · ` +
    `JS heap ${row.steadyJSHeapMB} -> ${row.finalJSHeapMB} MB (peak ${row.peakJSHeapMB} MB) · ` +
    `spawn ${row.earlySpawnUs} -> ${row.lateSpawnUs} us · miss ${row.earlyMissUs} -> ${row.lateMissUs} us`
  );
});

bench.check('multiple lifetimes turned over', () => bench.stats('orders').spawned >= cfg.population * 2);
bench.check('no faults', () => bench.stats('orders').faults === 0);
bench.check('no dropped platform errors', () => bench.stats('orders').droppedErrors === 0);
bench.check('region stayed fixed in steady state', () => (
  state.steadyRegionBytes === 0 || bench.stats('orders').regionBytes === state.steadyRegionBytes
));
bench.check('QuickJS heap stayed bounded in steady state', () => {
  if (state.steadyJSHeap === 0) return true;
  const s = bench.stats('orders');
  return s.jsHeap <= Math.max(state.steadyJSHeap * 2.0, state.steadyJSHeap + 4 * 1024 * 1024);
});
bench.check('JS payloads stayed bounded', () => bench.stats('orders').jsPayloads <= cfg.population * 2);
bench.check('spawn latency did not degrade', () => {
  if (state.earlySpawnUs.length < 2 || state.lateSpawnUs.length < 2) return true;
  return median(state.lateSpawnUs) <= Math.max(median(state.earlySpawnUs) * 4.0, 500);
});
bench.check('miss lookup latency did not degrade', () => {
  if (state.earlyMissUs.length < 2 || state.lateMissUs.length < 2) return true;
  return median(state.lateMissUs) <= Math.max(median(state.earlyMissUs) * 4.0, 200);
});
