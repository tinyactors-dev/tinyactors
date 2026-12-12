#!/usr/bin/env node
// Steady-state soak driver directly against @tinyactors/node or @tinyactors/wasm.
//
// Keeps a fixed population of live named orders turning over through invoked
// payment charts, delayed timeouts, cancellations, terminations, and resident-
// bound hibernation/wakes. Emits 1-second JSONL fuel-gauge samples and checks
// steady-state memory and latency invariants at the end.

import fs from 'node:fs';
import path from 'node:path';
import { performance } from 'node:perf_hooks';
import { fileURLToPath } from 'node:url';
import { evaluateChecks, median, pushWindow, toMB } from './lib/checks.mjs';
import { CountedStore, SQLiteStore } from './lib/store.mjs';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const REPO = path.resolve(HERE, '../..');

function parseArgs(argv) {
  const opts = {
    profile: '',
    runtime: 'napi',
    datamodel: 'ecmascript',
    duration: 30,
    population: 2000,
    resident: 0,
    store: 'memory',
    churnRate: 0,
    interval: 1000,
    tracing: 'off',
    otlpEndpoint: '',
    otlpInterval: 10000,
    packages: '',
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
    if (a === '--profile') opts.profile = next();
    else if (a === '--runtime') opts.runtime = next();
    else if (a === '--datamodel') opts.datamodel = next();
    else if (a === '--duration') opts.duration = Number(next());
    else if (a === '--population') opts.population = Math.max(128, Number(next()));
    else if (a === '--resident') opts.resident = Math.max(64, Number(next()));
    else if (a === '--store') opts.store = next();
    else if (a === '--churn-rate') opts.churnRate = Number(next());
    else if (a === '--interval') opts.interval = Math.max(100, Number(next()));
    else if (a === '--tracing') opts.tracing = next();
    else if (a === '--otlp-endpoint') opts.otlpEndpoint = next();
    else if (a === '--otlp-interval') opts.otlpInterval = Math.max(1000, Number(next()));
    else if (a === '--packages') opts.packages = next();
    else if (a === '--out') opts.out = next();
    else if (a === '--jsonl') opts.jsonl = true;
    else if (a === '--quiet') opts.quiet = true;
    else if (a === '--seed') opts.seed = Number(next());
    else throw new Error(`unknown argument: ${a}`);
  }
  if (!opts.resident) opts.resident = Math.max(64, Math.round(opts.population * 0.85));
  opts.resident = Math.min(opts.resident, opts.population);
  if (!opts.churnRate) {
    const workingSet = Math.min(opts.population, opts.resident);
    opts.churnRate = Math.max(250, Math.round(workingSet * 2));
  }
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

function postOTLP(endpoint, signal, bytes) {
  if (!endpoint) return;
  void fetch(`${endpoint.replace(/\/$/, '')}/v1/${signal}`, {
    method: 'POST',
    headers: { 'content-type': 'application/x-protobuf' },
    body: bytes,
  }).catch(() => {});
}

function aggregateStats(stats) {
  let spawned = 0;
  let faults = 0;
  let errors = 0;
  let turns = 0;
  for (const chart of stats.charts) {
    spawned += chart.spawned;
    faults += chart.faults;
    errors += chart.errorsExecution + chart.errorsCommunication + chart.errorsPlatform;
    turns += chart.turns;
  }
  let actorsCap = 0;
  let events = 0;
  let eventsCap = 0;
  let timers = 0;
  let timersCap = 0;
  let slabBytes = 0;
  let slabCap = 0;
  for (const pool of stats.pools) {
    actorsCap += pool.actors.capacity;
    events += pool.events.used;
    eventsCap += pool.events.capacity;
    timers += pool.timers.used;
    timersCap += pool.timers.capacity;
    slabBytes += pool.slabBytes.used;
    slabCap += pool.slabBytes.capacity;
  }
  return { spawned, faults, errors, turns, actorsCap, events, eventsCap, timers, timersCap, slabBytes, slabCap };
}

async function main() {
  const opts = parseArgs(process.argv.slice(2));
  // --packages: a node_modules directory with published @tinyactors/node and
  // @tinyactors/wasm; otherwise the packages built from this checkout.
  const pkgPath = opts.packages
    ? path.join(path.resolve(opts.packages), opts.runtime === 'wasm' ? '@tinyactors/wasm' : '@tinyactors/node', 'index.mjs')
    : path.join(REPO, opts.runtime === 'wasm' ? 'tinyactors-napi/wasm/index.mjs' : 'tinyactors-napi/index.mjs');
  const { Host, compileCharts, StaleError } = await import(pkgPath);

  const profile = opts.profile || (opts.tracing === 'on'
    ? `${opts.runtime}-${opts.datamodel}-tracing`
    : `${opts.runtime}-${opts.datamodel}`);

  const outStream = opts.out ? fs.createWriteStream(opts.out, { flags: 'w' }) : null;
  const emit = (record) => {
    const line = JSON.stringify(record);
    if (outStream) outStream.write(`${line}\n`);
    if (opts.jsonl) process.stdout.write(`${line}\n`);
  };

  const residentBound = opts.resident;
  const hibernatedMode = residentBound < opts.population * 0.5;
  const entityChart = hibernatedMode ? 'subscription.scxml' : 'order.scxml';
  const entityName = hibernatedMode ? 'subscription' : 'order';

  const compiled = compileCharts([
    { name: entityChart, text: loadChartText(entityChart, opts.datamodel) },
    { name: 'probe.scxml', text: loadChartText('probe.scxml', opts.datamodel) },
  ]);

  const maxActors = hibernatedMode
    ? opts.population + residentBound + 1024
    : Math.max(opts.population * 2 + 512, 1024);
  const workingRoom = residentBound + 2048;
  const store = opts.store === 'sqlite' ? await SQLiteStore.open() : new CountedStore();
  const tracingOn = opts.tracing === 'on';
  const probeLatMs = [];
  let shipped = 0;
  let otlpBytes = 0;
  let otlpFlushes = 0;
  let handlerErrors = 0;

  const systemConfig = hibernatedMode
    ? {
        maxActors,
        maxEvents: Math.max(workingRoom * 2, 8192),
        maxTimers: Math.max(workingRoom * 2, 8192),
        instanceBytes: 256 * workingRoom,
        stringBytes: 32768 + 64 * workingRoom,
        quantum: 400,
        tracing: tracingOn,
      }
    : {
        maxActors,
        maxEvents: Math.max(maxActors * 2, 4096),
        maxTimers: Math.max(maxActors * 2, 4096),
        quantum: 400,
        tracing: tracingOn,
      };

  const host = new Host(compiled, {
    system: hibernatedMode ? 'subscriptions' : 'orders',
    datamodels: opts.datamodel === 'node' ? { node: {} } : { ecmascript: {} },
    store,
    resident: residentBound,
    config: {
      system: systemConfig,
      telemetry: {
        spanMetrics: tracingOn,
        flushInterval: 1e9,
        resource: { 'service.name': 'ta-soak', 'tinyactors.soak.profile': profile },
      },
    },
    ioProcessors: {
      bench: {
        receive(send) {
          if (send.event === 'order.shipped') shipped++;
          else if (send.event === 'pong' && typeof send.data?.t === 'number') {
            probeLatMs.push(performance.now() - send.data.t);
          }
        },
      },
    },
    onDone(actor) { store.delete(actor.id); },
    onHandlerError(error) {
      handlerErrors++;
      if (handlerErrors <= 5 && !opts.quiet) {
        process.stderr.write(`handler error #${handlerErrors}: ${error?.stack || error}\n`);
      }
    },
    telemetry(signal, bytes) {
      otlpBytes += bytes.byteLength;
      otlpFlushes++;
      if (signal === 'traces' || signal === 'logs') postOTLP(opts.otlpEndpoint, signal, bytes);
    },
  });
  compiled.close();
  if (tracingOn) await host.traceConfigure({ sample: 0.05 });

  const probe = host.spawn('probe', { name: 'health-probe' });
  const rng = makeRNG(opts.seed);
  const ids = new BigUint64Array(opts.population);
  const stages = new Uint8Array(opts.population);
  const hotCount = Math.max(64, Math.floor(Math.min(opts.population, residentBound) * 0.85));
  const coldCount = opts.population - hotCount;
  const deadIDs = new BigUint64Array(256);
  let filled = 0;
  let hotCursor = 0;
  let coldCursor = 0;
  let coldTick = 0;
  let sequence = 0;
  let deadCursor = 0;
  let deadCount = 0;

  const recordDead = (id) => {
    if (!id) return;
    deadIDs[deadCursor] = id;
    deadCursor = (deadCursor + 1) % deadIDs.length;
    if (deadCount < deadIDs.length) deadCount++;
  };

  const isAlive = (id) => {
    if (!id) return false;
    try { host.actor(id); return true; }
    catch (error) { if (error instanceof StaleError) return false; throw error; }
  };

  const spawnEntity = (slot) => {
    const seq = ++sequence;
    const actor = hibernatedMode
      ? host.spawn(entityName, {
          params: { plan: seq % 3 === 0 ? 'team' : 'starter' },
        })
      : host.spawn(entityName, {
          name: `order-${seq}`,
          params: {
            orderID: `ord-${seq}`,
            amount: 500 + (seq % 20000),
            items: [`sku-${seq % 64}`, `sku-${(seq + 17) % 64}`],
          },
        });
    ids[slot] = BigInt(actor.id);
    stages[slot] = 0;
  };

  const sendSafe = (id, event, data) => {
    try { host.send(id, event, data); }
    catch (error) { if (!(error instanceof StaleError)) throw error; }
  };

  const terminateSafe = (id) => {
    try { host.terminate(id); }
    catch (error) { if (!(error instanceof StaleError)) throw error; }
  };

  const stepSlot = (slot) => {
    const id = ids[slot];
    if (!isAlive(id)) { recordDead(id); spawnEntity(slot); return 1; }
    const stage = stages[slot];
    if (hibernatedMode) {
      if (stage === 1) {
        if (rng() < 0.35) {
          sendSafe(id, 'cancel');
          recordDead(id);
          spawnEntity(slot);
          return 1;
        }
        sendSafe(id, 'recover');
        stages[slot] = 0;
        return 0;
      }
      const roll = rng();
      if (roll < 0.08) {
        terminateSafe(id);
        recordDead(id);
        spawnEntity(slot);
        return 1;
      }
      if (roll < 0.28) {
        sendSafe(id, 'cancel');
        recordDead(id);
        spawnEntity(slot);
        return 1;
      }
      if (roll < 0.45) {
        sendSafe(id, 'charge.failed');
        stages[slot] = 1;
        return 0;
      }
      sendSafe(id, 'renew');
      return 0;
    }

    if (stage >= 2) {
      const roll = rng();
      if (roll < 0.1) terminateSafe(id);
      else if (roll < 0.25) sendSafe(id, 'cancel');
      else sendSafe(id, 'deliver');
      recordDead(id);
      spawnEntity(slot);
      return 1;
    }
    if (rng() < 0.15) {
      sendSafe(id, 'cancel');
      recordDead(id);
      spawnEntity(slot);
      return 1;
    }
    sendSafe(id, stage === 0 ? 'pay' : 'deliver');
    stages[slot] = stage + 1;
    return 0;
  };

  const baseline = {
    phase: 'ramp',
    steadySeconds: 0,
    steadyRegionBytes: 0,
    steadyAllocatedBytes: 0,
    steadyJSHeap: 0,
    steadyRSS: 0,
    peakJSHeap: 0,
    peakRSS: 0,
    earlySpawnUs: [],
    lateSpawnUs: [],
    earlyMissUs: [],
    lateMissUs: [],
  };
  const tickSpawnUs = [];
  const tickMissUs = [];

  const startTime = performance.now();
  const TICK_MS = 25;
  let churnAcc = 0;
  let stopped = false;
  let ramping = false;

  const pingTimer = setInterval(() => {
    if (!stopped) sendSafe(probe.id, 'ping', { t: performance.now() });
  }, 100);

  if (hibernatedMode) {
    ramping = true;
    void (async () => {
      const BATCH = 256;
      while (!stopped && filled < opts.population) {
        const end = Math.min(opts.population, filled + BATCH);
        while (filled < end) spawnEntity(filled++);
        await host.idle();
      }
      if (!stopped) {
        baseline.phase = 'steady';
        if (!opts.quiet) {
          process.stderr.write(
            `[${((performance.now() - startTime) / 1000).toFixed(3).padStart(7)}] ramp done: ` +
            `${fmt(opts.population)} subscriptions (${fmt(residentBound)} resident, profile ${profile})\n`,
          );
        }
      }
      ramping = false;
    })();
  }

  const tickTimer = setInterval(() => {
    if (stopped) return;
    if (baseline.phase === 'ramp') {
      if (hibernatedMode) return;
      const batch = Math.min(opts.population - filled, 256);
      for (let i = 0; i < batch; i++) spawnEntity(filled++);
      if (filled >= opts.population) {
        baseline.phase = 'steady';
        if (!opts.quiet) {
          process.stderr.write(
            `[${((performance.now() - startTime) / 1000).toFixed(3).padStart(7)}] ramp done: ` +
            `${fmt(opts.population)} orders live (maxActors ${fmt(maxActors)}, profile ${profile})\n`,
          );
        }
      }
      return;
    }

    churnAcc += (opts.churnRate * TICK_MS) / 1000;
    const maxSteps = hibernatedMode
      ? Math.max(32, Math.round(residentBound * 0.15))
      : Math.max(64, Math.round(opts.population * 0.25));
    const steps = Math.min(Math.floor(churnAcc), maxSteps);
    churnAcc -= steps;
    if (steps <= 0) return;

    let spawns = 0;
    const t0 = performance.now();
    if (hibernatedMode) {
      for (let i = 0; i < steps; i++) {
        const slot = (coldCount > 0 && rng() < 0.6)
          ? hotCount + Math.floor(rng() * coldCount)
          : (hotCursor = (hotCursor + 1) % hotCount);
        spawns += stepSlot(slot);
      }
    } else {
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
    }
    if (spawns > 0) tickSpawnUs.push(((performance.now() - t0) * 1000) / spawns);

    if (deadCount > 0) {
      const probes = Math.min(64, deadCount);
      const m0 = performance.now();
      for (let i = 0; i < probes; i++) isAlive(deadIDs[i]);
      tickMissUs.push(((performance.now() - m0) * 1000) / probes);
    }
  }, TICK_MS);

  let prevDelivered = 0;
  let prevSpawned = 0;
  let lastOTLPPush = 0;
  let lastSnapshot = null;

  const collectSample = async () => {
    const tSec = (performance.now() - startTime) / 1000;
    const stats = await host.hostStats();
    const agg = aggregateStats(stats);
    const mem = process.memoryUsage();
    const jsHeap = host.quickjsHeapBytes ?? 0;

    const deliveredRate = stats.host.delivered - prevDelivered;
    const spawnRate = agg.spawned - prevSpawned;
    prevDelivered = stats.host.delivered;
    prevSpawned = agg.spawned;

    const spawnUs = median(tickSpawnUs);
    const missUs = median(tickMissUs);
    const probeMs = median(probeLatMs);
    tickSpawnUs.length = 0;
    tickMissUs.length = 0;
    probeLatMs.length = 0;

    let metricsBytes = 0;
    const now = performance.now();
    const pushMetrics = opts.otlpEndpoint && now - lastOTLPPush >= opts.otlpInterval;
    if (tracingOn || pushMetrics) {
      const pb = host.metrics();
      metricsBytes = pb.byteLength;
      if (pushMetrics) {
        lastOTLPPush = now;
        postOTLP(opts.otlpEndpoint, 'metrics', pb);
      }
    }

    if (baseline.phase === 'steady') {
      baseline.steadySeconds++;
      if (baseline.steadySeconds === 2) {
        baseline.steadyRegionBytes = stats.host.regionBytes;
        baseline.steadyAllocatedBytes = stats.host.allocatedBytes;
        baseline.steadyJSHeap = jsHeap;
        baseline.steadyRSS = mem.rss;
      }
      if (jsHeap > baseline.peakJSHeap) baseline.peakJSHeap = jsHeap;
      if (mem.rss > baseline.peakRSS) baseline.peakRSS = mem.rss;
      if (spawnUs > 0) pushWindow(baseline.earlySpawnUs, baseline.lateSpawnUs, spawnUs);
      if (missUs > 0) pushWindow(baseline.earlyMissUs, baseline.lateMissUs, missUs);
    }

    const lifetimes = agg.spawned / opts.population;
    const sample = {
      type: 'sample',
      t: Number(tSec.toFixed(3)),
      profile,
      phase: baseline.phase,
      actors: stats.host.actors,
      actorsCap: agg.actorsCap,
      hibernated: stats.host.hibernated,
      runnable: stats.host.runnable,
      events: agg.events,
      eventsCap: agg.eventsCap,
      timers: agg.timers,
      timersCap: agg.timersCap,
      slabBytes: agg.slabBytes,
      slabCap: agg.slabCap,
      segments: stats.host.segments,
      spawned: agg.spawned,
      lifetimes: Number(lifetimes.toFixed(2)),
      spawnRate,
      delivered: stats.host.delivered,
      deliveredRate,
      turns: agg.turns,
      errors: agg.errors,
      faults: agg.faults + handlerErrors,
      regionBytes: stats.host.regionBytes,
      allocatedBytes: stats.host.allocatedBytes,
      allocatedPeak: stats.host.allocatedPeak,
      jsHeapBytes: jsHeap,
      jsHeapBlocks: host.quickjsHeapBlocks ?? 0,
      v8HeapBytes: mem.heapUsed,
      rssBytes: mem.rss,
      externalBytes: mem.external,
      storeEntries: store.entries,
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
        `[${tSec.toFixed(3).padStart(7)}] ${baseline.phase} · ${lifetimes.toFixed(1)}x pop (+${fmt(spawnRate)}/s) · ` +
        `live ${fmt(sample.actors)}/${fmt(agg.actorsCap)} (hib ${fmt(sample.hibernated)}) · ` +
        `${fmt(deliveredRate)} ev/s · region ${toMB(sample.regionBytes).toFixed(1)} MB · ` +
        `host ${toMB(sample.allocatedBytes).toFixed(1)} MB · js ${toMB(jsHeap).toFixed(1)} MB · ` +
        `rss ${toMB(mem.rss).toFixed(1)} MB · spawn ${spawnUs.toFixed(1)}us · miss ${missUs.toFixed(1)}us\n`,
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
    clearTimeout(doneTimer);
    clearInterval(tickTimer);
    clearInterval(pingTimer);
    clearInterval(sampleTimer);
    while (sampling || ramping) await new Promise((r) => setTimeout(r, 10));
    await host.idle();
    await collectSample();

    const s = lastSnapshot;
    const verdict = evaluateChecks(s, baseline, opts);
    const summary = {
      type: 'summary',
      ok: verdict.ok,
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
      regionMB: Number(toMB(s.regionBytes).toFixed(2)),
      hostAllocatedMB: Number(toMB(s.allocatedBytes).toFixed(2)),
      jsHeapMB: Number(toMB(s.jsHeapBytes).toFixed(2)),
      peakJSHeapMB: Number(toMB(baseline.peakJSHeap).toFixed(2)),
      rssMB: Number(toMB(s.rssBytes).toFixed(1)),
      peakRSSMB: Number(toMB(baseline.peakRSS).toFixed(1)),
      earlySpawnUs: verdict.earlySpawnUs,
      lateSpawnUs: verdict.lateSpawnUs,
      earlyMissUs: verdict.earlyMissUs,
      lateMissUs: verdict.lateMissUs,
      faults: s.faults,
      otlpFlushes,
      otlpBytes,
      checks: verdict.checks,
      failures: verdict.failures,
    };

    emit(summary);
    if (!opts.jsonl) process.stdout.write(`${JSON.stringify(summary)}\n`);
    host.close();
    store.close();
    if (outStream) await new Promise((r) => outStream.end(r));
    process.exitCode = summary.ok ? 0 : 1;
  };

  process.on('SIGINT', () => { void finish(); });
  process.on('SIGTERM', () => { void finish(); });
  const doneTimer = setTimeout(() => { void finish(); }, Math.max(0, opts.duration * 1000));
}

main().catch((error) => {
  process.stderr.write(`soak fatal: ${error?.stack || error}\n`);
  process.exit(2);
});
