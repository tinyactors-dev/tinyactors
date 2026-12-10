// Pure steady-state invariant checks and latency statistics for soak runs.

export const BYTES_PER_MB = 1048576;
export const toMB = (bytes) => (bytes || 0) / BYTES_PER_MB;

export function median(values) {
  if (!values || !values.length) return 0;
  const sorted = [...values].sort((a, b) => a - b);
  return sorted[Math.floor(sorted.length / 2)];
}

export function pushWindow(early, late, value, earlyLimit = 3, lateLimit = 5) {
  if (early.length < earlyLimit) early.push(value);
  late.push(value);
  if (late.length > lateLimit) late.shift();
}

export function evaluateChecks(sample, baseline, opts) {
  const earlySpawn = median(baseline.earlySpawnUs);
  const lateSpawn = median(baseline.lateSpawnUs);
  const earlyMiss = median(baseline.earlyMissUs);
  const lateMiss = median(baseline.lateMissUs);
  const resident = opts.resident || Math.round(opts.population * 0.85);
  const hibernatedMode = resident < opts.population * 0.5;

  const checks = [
    hibernatedMode
      ? {
          name: 'population churned via hibernation',
          ok: sample.spawned >= opts.population + resident * 2 && sample.hibernations > 0 && sample.wakes > 0,
          detail: `${sample.spawned} spawned (${sample.hibernations} hib, ${sample.wakes} wakes)`,
        }
      : {
          name: 'multiple lifetimes turned over',
          ok: sample.spawned >= opts.population * 2,
          detail: `${sample.spawned} spawned (${sample.lifetimes}x pop)`,
        },
    {
      name: 'no faults or handler errors',
      ok: sample.faults === 0,
      detail: `faults=${sample.faults}`,
    },
    {
      name: 'region fixed in steady state',
      ok: baseline.steadyRegionBytes === 0 || sample.regionBytes === baseline.steadyRegionBytes,
      detail: `${toMB(baseline.steadyRegionBytes).toFixed(2)} → ${toMB(sample.regionBytes).toFixed(2)} MB`,
    },
    {
      name: 'host allocator bounded',
      ok: baseline.steadyAllocatedBytes === 0 ||
        sample.allocatedBytes <= Math.max(
          baseline.steadyAllocatedBytes * 1.5,
          baseline.steadyAllocatedBytes + 4 * BYTES_PER_MB,
        ),
      detail: `${toMB(baseline.steadyAllocatedBytes).toFixed(2)} → ${toMB(sample.allocatedBytes).toFixed(2)} MB`,
    },
    {
      name: 'QuickJS heap bounded',
      ok: opts.datamodel !== 'ecmascript' || baseline.steadyJSHeap === 0 ||
        sample.jsHeapBytes <= Math.max(
          baseline.steadyJSHeap * 2.0,
          baseline.steadyJSHeap + 4 * BYTES_PER_MB,
        ),
      detail: `${toMB(baseline.steadyJSHeap).toFixed(2)} → ${toMB(sample.jsHeapBytes).toFixed(2)} MB`,
    },
    {
      name: 'process RSS bounded',
      ok: baseline.steadyRSS === 0 ||
        sample.rssBytes <= Math.max(
          baseline.steadyRSS * 1.75,
          baseline.steadyRSS + 64 * BYTES_PER_MB,
        ),
      detail: `${toMB(baseline.steadyRSS).toFixed(1)} → ${toMB(sample.rssBytes).toFixed(1)} MB`,
    },
    {
      name: 'hibernation store bounded',
      ok: sample.storeEntries <= (hibernatedMode ? opts.population + resident : opts.population),
      detail: `${sample.storeEntries} entries (${toMB(sample.storeBytes).toFixed(2)} MB)`,
    },
    {
      name: 'spawn latency flat',
      ok: baseline.earlySpawnUs.length < 2 || baseline.lateSpawnUs.length < 2 ||
        lateSpawn <= Math.max(earlySpawn * 4.0, 500),
      detail: `${earlySpawn.toFixed(1)} → ${lateSpawn.toFixed(1)} µs`,
    },
    {
      name: 'miss lookup latency flat',
      ok: baseline.earlyMissUs.length < 2 || baseline.lateMissUs.length < 2 ||
        lateMiss <= Math.max(earlyMiss * 4.0, 200),
      detail: `${earlyMiss.toFixed(1)} → ${lateMiss.toFixed(1)} µs`,
    },
  ];

  const failures = checks.filter((c) => !c.ok).map((f) => `${f.name}: ${f.detail}`);
  return {
    ok: failures.length === 0,
    earlySpawnUs: Number(earlySpawn.toFixed(1)),
    lateSpawnUs: Number(lateSpawn.toFixed(1)),
    earlyMissUs: Number(earlyMiss.toFixed(1)),
    lateMissUs: Number(lateMiss.toFixed(1)),
    checks,
    failures,
  };
}
