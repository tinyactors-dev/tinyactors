#!/usr/bin/env node
// Steady-state soak test directly against @tinyactors/node or @tinyactors/wasm.
//
// Keeps a fixed population of live named orders while continuously turning them
// over through invoked payment charts, delayed timeouts, cancellations,
// terminations, and automatic resident-bound hibernation/wakes. Emits 1-second
// JSONL samples of core + binding + process fuel-gauge metrics and runs
// steady-state regression checks at the end.

import fs from 'node:fs';
import path from 'node:path';
import { performance } from 'node:perf_hooks';
import { fileURLToPath } from 'node:url';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const REPO = path.resolve(HERE, '../..');

function parseArgs(argv) {
  const opts = {
    runtime: 'napi',
    datamodel: 'ecmascript',
    duration: 30,
    population: 2000,
    churnRate: 0,
    interval: 1000,
    tracing: 'off',
    otlpEndpoint: '',
    otlpInterval: 10000,
    out: '',
    jsonl: false,
    quiet: false,
    seed: 2026,
  };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    const next = () => {
      if (i + 1 >= argv.length) throw new Error(`missing value for ${a}`);
      return argv[++i];
    };
    if (a === '--runtime') opts.runtime = next();
    else if (a === '--datamodel') opts.datamodel = next();
    else if (a === '--duration') opts.duration = Number(next());
    else if (a === '--population') opts.population = Math.max(128, Number(next()));
    else if (a === '--churn-rate') opts.churnRate = Number(next());
    else if (a === '--interval') opts.interval = Math.max(100, Number(next()));
    else if (a === '--tracing') opts.tracing = next();
    else if (a === '--otlp-endpoint') opts.otlpEndpoint = next();
    else if (a === '--otlp-interval') opts.otlpInterval = Math.max(1000, Number(next()));
    else if (a === '--out') opts.out = next();
    else if (a === '--jsonl') opts.jsonl = true;
    else if (a === '--quiet') opts.quiet = true;
    else if (a === '--seed') opts.seed = Number(next());
    else throw new Error(`unknown argument: ${a}`);
  }
  if (!opts.churnRate) opts.churnRate = Math.max(250, Math.round(opts.population * 2));
  return opts;
}

function makeRNG(seed) {
  let s = (seed >>> 0) || 1;
  return () => {
    s ^= s << 13;
    s ^= s >>> 17;
    s ^= s << 5;
    return (s >>> 0) / 4294967296;
  };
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

const MB = (bytes) => bytes / 1048576;
const fmt = (n) => String(Math.round(n)).replace(/\B(?=(\d{3})+(?!\d))/g, ',');

function loadChartText(name, datamodel) {
  const candidates = [
    path.join(HERE, 'charts', name),
    path.join(REPO, 'tinyactors-core/tools/torture/scenarios/soak/charts', name),
  ];
  for (const file of candidates) {
    if (fs.existsSync(file)) {
      const text = fs.readFileSync(file, 'utf8');
      return datamodel === 'ecmascript'
        ? text
        : text.replaceAll('datamodel="ecmascript"', `datamodel="${datamodel}"`);
    }
  }
  throw new Error(`chart not found: ${name}`);
}

class CountedStore {
  constructor() {
    this.blobs = new Map();
    this.bytes = 0;
    this.saves = 0;
    this.loads = 0;
  }
  save(session, blob) {
    const prev = this.blobs.get(session);
    if (prev) this.bytes -= prev.byteLength;
    const copy = new Uint8Array(blob);
    this.blobs.set(session, copy);
    this.bytes += copy.byteLength;
    this.saves++;
  }
  load(session) {
    const blob = this.blobs.get(session);
    if (!blob) throw new Error(`missing hibernated blob for session ${session}`);
    this.loads++;
    return blob;
  }
  delete(session) {
    const prev = this.blobs.get(session);
    if (prev) {
      this.bytes -= prev.byteLength;
      this.blobs.delete(session);
    }
  }
}

async function main() {
  const opts = parseArgs(process.argv.slice(2));
  const pkgPath = opts.runtime === 'wasm'
    ? path.join(REPO, 'tinyactors-napi/wasm/index.mjs')
    : path.join(REPO, 'tinyactors-napi/index.mjs');
  const ta = await import(pkgPath);
  const { Host, compileCharts, StaleError } = ta;

  const profile = opts.tracing === 'on'
    ? `${opts.runtime}-${opts.datamodel}-tracing`
    : `${opts.runtime}-${opts.datamodel}`;

  const outStream = opts.out ? fs.createWriteStream(opts.out, { flags: 'w' }) : null;
  const emit = (record) => {
    const line = JSON.stringify(record);
    if (outStream) outStream.write(`${line}\n`);
    if (opts.jsonl) process.stdout.write(`${line}\n`);
  };

  const compiled = compileCharts([
    { name: 'order.scxml', text: loadChartText('order.scxml', opts.datamodel) },
    { name: 'probe.scxml', text: loadChartText('probe.scxml', opts.datamodel) },
  ]);

  const maxActors = Math.max(opts.population * 2 + 512, 1024);
  const residentBound = Math.max(64, Math.round(opts.population * 0.85));
  const store = new CountedStore();
  let shipped = 0;
  let otlpBytes = 0;
  let otlpFlushes = 0;
  let handlerErrors = 0;
  const probeLatMs = [];

  const tracingOn = opts.tracing === 'on';
  const hostConfig = {
    system: {
      maxActors,
      maxEvents: Math.max(maxActors * 2, 4096),
      maxTimers: Math.max(maxActors * 2, 4096),
      quantum: 400,
      tracing: tracingOn,
    },
    telemetry: {
      spanMetrics: tracingOn,
      flushInterval: 1e9,
      resource: {
        'service.name': 'ta-soak',
        'tinyactors.soak.profile': profile,
      },
    },
  };

  const datamodels = opts.datamodel === 'node'
    ? { node: {} }
    : { ecmascript: {} };

  const host = new Host(compiled, {
    system: 'orders',
    datamodels,
    store,
    resident: residentBound,
    config: hostConfig,
    ioProcessors: {
      bench: {
        receive(send) {
          if (send.event === 'order.shipped') {
            shipped++;
          } else if (send.event === 'pong') {
            const t = send.data && typeof send.data.t === 'number' ? send.data.t : 0;
            if (t > 0) probeLatMs.push(performance.now() - t);
          }
        },
      },
    },
    onDone(done) {
      store.delete(done.session);
    },
    onHandlerError() {
      handlerErrors++;
    },
    telemetry(signal, bytes) {
      otlpBytes += bytes.byteLength;
      otlpFlushes++;
      if (opts.otlpEndpoint && (signal === 'traces' || signal === 'logs')) {
        void fetch(`${opts.otlpEndpoint.replace(/\/$/, '')}/v1/${signal}`, {
          method: 'POST',
          headers: { 'content-type': 'application/x-protobuf' },
          body: bytes,
        }).catch(() => {});
      }
    },
  });
  compiled.close();
  if (tracingOn) {
    await host.traceConfigure({ sample: 0.05 });
  }

  const probe = host.spawn('probe', { name: 'health-probe' });
  const rng = makeRNG(opts.seed);

  const ids = new Array(opts.population);
  const stages = new Uint8Array(opts.population);
  const hotCount = Math.max(64, Math.floor(opts.population * 0.85));
  const coldCount = opts.population - hotCount;
  let filled = 0;
  let hotCursor = 0;
  let coldCursor = 0;
  let coldTick = 0;
  let sequence = 0;

  const DEAD_RING = 256;
  const deadIDs = new Array(DEAD_RING);
  let deadCursor = 0;
  let deadCount = 0;
  const recordDead = (id) => {
    if (id == null) return;
    deadIDs[deadCursor] = id;
    deadCursor = (deadCursor + 1) % DEAD_RING;
    if (deadCount < DEAD_RING) deadCount++;
  };

  const isAlive = (id) => {
    if (id == null) return false;
    try {
      host.actor(id);
      return true;
    } catch (error) {
      if (error instanceof StaleError) return false;
      throw error;
    }
  };

  const spawnOrder = (slot) => {
    const seq = ++sequence;
    const actor = host.spawn('order', {
      name: `order-${seq}`,
      params: {
        orderID: `ord-${seq}`,
        amount: 500 + (seq % 20000),
        items: [`sku-${seq % 64}`, `sku-${(seq + 17) % 64}`],
      },
    });
    ids[slot] = actor.id;
    stages[slot] = 0;
    return actor.id;
  };

  const sendSafe = (id, event, data) => {
    try {
      host.send(id, event, data);
      return true;
    } catch (error) {
      if (error instanceof StaleError) return false;
      throw error;
    }
  };

  const terminateSafe = (id) => {
    try {
      host.terminate(id);
      store.delete(id);
      return true;
    } catch (error) {
      if (error instanceof StaleError) {
        store.delete(id);
        return false;
      }
      throw error;
    }
  };

  const state = {
    phase: 'ramp',
    steadySeconds: 0,
    steadyRegionBytes: 0,
    steadyAllocatedBytes: 0,
    steadyJSHeap: 0,
    steadyRSS: 0,
    peakJSHeap: 0,
    peakRSS: 0,
    peakAllocatedBytes: 0,
    completed: 0,
    cancelled: 0,
    terminated: 0,
    earlySpawnUs: [],
    lateSpawnUs: [],
    earlyMissUs: [],
    lateMissUs: [],
    tickSpawnUs: [],
    tickMissUs: [],
  };

  const stepSlot = (slot) => {
    const id = ids[slot];
    if (!isAlive(id)) {
      recordDead(id);
      spawnOrder(slot);
      return 1;
    }
    const st = stages[slot];
    if (st >= 2) {
      const roll = rng();
      if (roll < 0.1) {
        terminateSafe(id);
        state.terminated++;
      } else if (roll < 0.25) {
        sendSafe(id, 'cancel');
        state.cancelled++;
      } else {
        sendSafe(id, 'deliver');
        state.completed++;
      }
      recordDead(id);
      spawnOrder(slot);
      return 1;
    }
    if (st === 0) {
      if (rng() < 0.15) {
        sendSafe(id, 'cancel');
        state.cancelled++;
        recordDead(id);
        spawnOrder(slot);
        return 1;
      }
      sendSafe(id, 'pay');
      stages[slot] = 1;
      return 0;
    }
    if (rng() < 0.15) {
      sendSafe(id, 'cancel');
      state.cancelled++;
      recordDead(id);
      spawnOrder(slot);
      return 1;
    }
    sendSafe(id, 'deliver');
    stages[slot] = 2;
    return 0;
  };

  const startTime = performance.now();
  const endTime = startTime + opts.duration * 1000;
  const TICK_MS = 25;
  let churnAcc = 0;
  let stopped = false;

  const pingTimer = setInterval(() => {
    if (stopped) return;
    sendSafe(probe.id, 'ping', { t: performance.now() });
  }, 100);

  const tickTimer = setInterval(() => {
    if (stopped) return;
    if (state.phase === 'ramp') {
      const batch = Math.min(opts.population - filled, 256);
      for (let i = 0; i < batch; i++) spawnOrder(filled++);
      if (filled >= opts.population) {
        state.phase = 'steady';
        if (!opts.quiet) {
          process.stderr.write(
            `[${((performance.now() - startTime) / 1000).toFixed(3).padStart(7)}] ramp done: ` +
            `${fmt(opts.population)} orders live (maxActors ${fmt(maxActors)}, profile ${profile})\n`
          );
        }
      }
      return;
    }

    churnAcc += (opts.churnRate * TICK_MS) / 1000;
    const steps = Math.min(Math.floor(churnAcc), Math.max(64, Math.round(opts.population * 0.25)));
    churnAcc -= steps;
    if (steps <= 0) return;

    let spawns = 0;
    const t0 = performance.now();
    for (let i = 0; i < steps; i++) {
      spawns += stepSlot(hotCursor);
      hotCursor = (hotCursor + 1) % hotCount;
    }
    if (coldCount > 0 && ++coldTick % 20 === 0) {
      const coldSteps = Math.max(1, Math.min(coldCount, Math.round(coldCount * 0.08)));
      for (let i = 0; i < coldSteps; i++) {
        spawns += stepSlot(hotCount + coldCursor);
        coldCursor = (coldCursor + 1) % coldCount;
      }
    }
    const dtMs = performance.now() - t0;
    if (spawns > 0) state.tickSpawnUs.push((dtMs * 1000) / spawns);

    if (deadCount > 0) {
      const probes = Math.min(64, deadCount);
      const m0 = performance.now();
      for (let i = 0; i < probes; i++) isAlive(deadIDs[i]);
      const mMs = performance.now() - m0;
      state.tickMissUs.push((mMs * 1000) / probes);
    }
  }, TICK_MS);

  let prevDelivered = 0;
  let prevSpawned = 0;
  let lastOTLPPush = 0;
  let lastSnapshot = null;

  const collectSample = async () => {
    const tSec = (performance.now() - startTime) / 1000;
    const stats = await host.hostStats();
    const mem = process.memoryUsage();
    const jsHeap = host.quickjsHeapBytes ?? 0;
    const jsHeapBlocks = host.quickjsHeapBlocks ?? 0;

    let spawnedTotal = 0;
    let faultsTotal = 0;
    let errorsTotal = 0;
    let turnsTotal = 0;
    for (const chart of stats.charts) {
      spawnedTotal += chart.spawned;
      faultsTotal += chart.faults;
      errorsTotal += chart.errorsExecution + chart.errorsCommunication + chart.errorsPlatform;
      turnsTotal += chart.turns;
    }
    let actorsCap = 0;
    let eventsUsage = 0;
    let eventsCap = 0;
    let timersUsage = 0;
    let timersCap = 0;
    let slabBytes = 0;
    let slabCap = 0;
    for (const pool of stats.pools) {
      actorsCap += pool.actors.capacity;
      eventsUsage += pool.events.used;
      eventsCap += pool.events.capacity;
      timersUsage += pool.timers.used;
      timersCap += pool.timers.capacity;
      slabBytes += pool.slabBytes.used;
      slabCap += pool.slabBytes.capacity;
    }

    const deliveredRate = stats.host.delivered - prevDelivered;
    const spawnRate = spawnedTotal - prevSpawned;
    prevDelivered = stats.host.delivered;
    prevSpawned = spawnedTotal;

    const spawnUs = median(state.tickSpawnUs);
    const missUs = median(state.tickMissUs);
    const probeMs = median(probeLatMs);
    state.tickSpawnUs.length = 0;
    state.tickMissUs.length = 0;
    probeLatMs.length = 0;

    let metricsBytes = 0;
    const now = performance.now();
    if (tracingOn || (opts.otlpEndpoint && now - lastOTLPPush >= opts.otlpInterval)) {
      const pb = host.metrics();
      metricsBytes = pb.byteLength;
      if (opts.otlpEndpoint && now - lastOTLPPush >= opts.otlpInterval) {
        lastOTLPPush = now;
        void fetch(`${opts.otlpEndpoint.replace(/\/$/, '')}/v1/metrics`, {
          method: 'POST',
          headers: { 'content-type': 'application/x-protobuf' },
          body: pb,
        }).catch(() => {});
      }
    }

    if (state.phase === 'steady') {
      state.steadySeconds++;
      if (state.steadySeconds === 2) {
        state.steadyRegionBytes = stats.host.regionBytes;
        state.steadyAllocatedBytes = stats.host.allocatedBytes;
        state.steadyJSHeap = jsHeap;
        state.steadyRSS = mem.rss;
      }
      if (jsHeap > state.peakJSHeap) state.peakJSHeap = jsHeap;
      if (mem.rss > state.peakRSS) state.peakRSS = mem.rss;
      if (stats.host.allocatedBytes > state.peakAllocatedBytes) {
        state.peakAllocatedBytes = stats.host.allocatedBytes;
      }
      if (spawnUs > 0) pushWindow(state.earlySpawnUs, state.lateSpawnUs, spawnUs);
      if (missUs > 0) pushWindow(state.earlyMissUs, state.lateMissUs, missUs);
    }

    const lifetimes = spawnedTotal / opts.population;
    const sample = {
      type: 'sample',
      t: Number(tSec.toFixed(3)),
      profile,
      phase: state.phase,
      actors: stats.host.actors,
      actorsCap,
      hibernated: stats.host.hibernated,
      runnable: stats.host.runnable,
      events: eventsUsage,
      eventsCap,
      timers: timersUsage,
      timersCap,
      slabBytes,
      slabCap,
      segments: stats.host.segments,
      spawned: spawnedTotal,
      lifetimes: Number(lifetimes.toFixed(2)),
      spawnRate,
      delivered: stats.host.delivered,
      deliveredRate,
      turns: turnsTotal,
      errors: errorsTotal,
      faults: faultsTotal + handlerErrors,
      regionBytes: stats.host.regionBytes,
      allocatedBytes: stats.host.allocatedBytes,
      allocatedPeak: stats.host.allocatedPeak,
      jsHeapBytes: jsHeap,
      jsHeapBlocks,
      v8HeapBytes: mem.heapUsed,
      rssBytes: mem.rss,
      externalBytes: mem.external,
      storeEntries: store.blobs.size,
      storeBytes: store.bytes,
      hibernations: store.saves,
      wakes: store.loads,
      spawnUs: Number(spawnUs.toFixed(2)),
      missUs: Number(missUs.toFixed(2)),
      probeMs: Number(probeMs.toFixed(2)),
      shipped,
      otlpBytes,
      metricsBytes,
    };
    lastSnapshot = sample;
    emit(sample);

    if (!opts.quiet) {
      process.stderr.write(
        `[${tSec.toFixed(3).padStart(7)}] ${state.phase} · ${lifetimes.toFixed(1)}x pop (+${fmt(spawnRate)}/s) · ` +
        `live ${fmt(sample.actors)}/${fmt(actorsCap)} (hib ${fmt(sample.hibernated)}) · ` +
        `${fmt(deliveredRate)} ev/s · region ${MB(sample.regionBytes).toFixed(1)} MB · ` +
        `host ${MB(sample.allocatedBytes).toFixed(1)} MB · js ${MB(jsHeap).toFixed(1)} MB · ` +
        `v8 ${MB(mem.heapUsed).toFixed(1)} MB · rss ${MB(mem.rss).toFixed(1)} MB · ` +
        `spawn ${spawnUs.toFixed(1)}us · miss ${missUs.toFixed(1)}us\n`
      );
    }
  };

  let sampling = false;
  const sampleTimer = setInterval(() => {
    if (stopped || sampling) return;
    sampling = true;
    void collectSample().finally(() => { sampling = false; });
  }, opts.interval);

  const finish = async () => {
    if (stopped) return;
    stopped = true;
    clearInterval(tickTimer);
    clearInterval(pingTimer);
    clearInterval(sampleTimer);
    while (sampling) await new Promise((r) => setTimeout(r, 10));
    await host.idle();
    await collectSample();

    const s = lastSnapshot;
    const earlySpawn = median(state.earlySpawnUs);
    const lateSpawn = median(state.lateSpawnUs);
    const earlyMiss = median(state.earlyMissUs);
    const lateMiss = median(state.lateMissUs);

    const checks = [
      {
        name: 'multiple lifetimes turned over',
        ok: s.spawned >= opts.population * 2,
        detail: `${s.spawned} spawned (${s.lifetimes}x pop)`,
      },
      {
        name: 'no faults or handler errors',
        ok: s.faults === 0,
        detail: `faults=${s.faults}`,
      },
      {
        name: 'region stayed fixed in steady state',
        ok: state.steadyRegionBytes === 0 || s.regionBytes === state.steadyRegionBytes,
        detail: `${MB(state.steadyRegionBytes).toFixed(2)} -> ${MB(s.regionBytes).toFixed(2)} MB`,
      },
      {
        name: 'host allocator stayed bounded',
        ok: state.steadyAllocatedBytes === 0 ||
          s.allocatedBytes <= Math.max(state.steadyAllocatedBytes * 1.5, state.steadyAllocatedBytes + 4 * 1048576),
        detail: `${MB(state.steadyAllocatedBytes).toFixed(2)} -> ${MB(s.allocatedBytes).toFixed(2)} MB`,
      },
      {
        name: 'QuickJS heap stayed bounded',
        ok: opts.datamodel !== 'ecmascript' || state.steadyJSHeap === 0 ||
          s.jsHeapBytes <= Math.max(state.steadyJSHeap * 2.0, state.steadyJSHeap + 4 * 1048576),
        detail: `${MB(state.steadyJSHeap).toFixed(2)} -> ${MB(s.jsHeapBytes).toFixed(2)} MB (peak ${MB(state.peakJSHeap).toFixed(2)} MB)`,
      },
      {
        name: 'process RSS stayed bounded',
        ok: state.steadyRSS === 0 ||
          s.rssBytes <= Math.max(state.steadyRSS * 1.75, state.steadyRSS + 64 * 1048576),
        detail: `${MB(state.steadyRSS).toFixed(1)} -> ${MB(s.rssBytes).toFixed(1)} MB (peak ${MB(state.peakRSS).toFixed(1)} MB)`,
      },
      {
        name: 'hibernation store stayed bounded',
        ok: s.storeEntries <= opts.population,
        detail: `${s.storeEntries} entries (${MB(s.storeBytes).toFixed(2)} MB)`,
      },
      {
        name: 'spawn latency did not degrade',
        ok: state.earlySpawnUs.length < 2 || state.lateSpawnUs.length < 2 ||
          lateSpawn <= Math.max(earlySpawn * 4.0, 500),
        detail: `${earlySpawn.toFixed(1)} -> ${lateSpawn.toFixed(1)} us`,
      },
      {
        name: 'miss lookup latency did not degrade',
        ok: state.earlyMissUs.length < 2 || state.lateMissUs.length < 2 ||
          lateMiss <= Math.max(earlyMiss * 4.0, 200),
        detail: `${earlyMiss.toFixed(1)} -> ${lateMiss.toFixed(1)} us`,
      },
    ];

    const failures = checks.filter((c) => !c.ok);
    const summary = {
      type: 'summary',
      ok: failures.length === 0,
      profile,
      runtime: opts.runtime,
      datamodel: opts.datamodel,
      tracing: opts.tracing,
      duration: Number(((performance.now() - startTime) / 1000).toFixed(2)),
      population: opts.population,
      spawned: s.spawned,
      lifetimes: s.lifetimes,
      delivered: s.delivered,
      hibernations: s.hibernations,
      wakes: s.wakes,
      regionMB: Number(MB(s.regionBytes).toFixed(2)),
      hostAllocatedMB: Number(MB(s.allocatedBytes).toFixed(2)),
      jsHeapMB: Number(MB(s.jsHeapBytes).toFixed(2)),
      peakJSHeapMB: Number(MB(state.peakJSHeap).toFixed(2)),
      rssMB: Number(MB(s.rssBytes).toFixed(1)),
      peakRSSMB: Number(MB(state.peakRSS).toFixed(1)),
      earlySpawnUs: Number(earlySpawn.toFixed(1)),
      lateSpawnUs: Number(lateSpawn.toFixed(1)),
      earlyMissUs: Number(earlyMiss.toFixed(1)),
      lateMissUs: Number(lateMiss.toFixed(1)),
      faults: s.faults,
      otlpFlushes,
      otlpBytes,
      checks,
      failures: failures.map((f) => `${f.name}: ${f.detail}`),
    };

    emit(summary);
    if (!opts.jsonl) process.stdout.write(`${JSON.stringify(summary)}\n`);
    host.close();
    if (outStream) await new Promise((r) => outStream.end(r));
    process.exitCode = summary.ok ? 0 : 1;
  };

  process.on('SIGINT', () => { void finish(); });
  process.on('SIGTERM', () => { void finish(); });

  const remaining = Math.max(0, endTime - performance.now());
  setTimeout(() => { void finish(); }, remaining);
}

main().catch((error) => {
  process.stderr.write(`soak fatal: ${error && error.stack ? error.stack : error}\n`);
  process.exit(2);
});
