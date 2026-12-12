import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { describe, it } from 'node:test';
import { evaluateChecks, median, pushWindow } from '../lib/checks.mjs';
import { downsample, RunHistory } from '../lib/history.mjs';
import { resolveProfiles } from '../lib/profiles.mjs';
import { SoakScheduler } from '../lib/runner.mjs';
import { CountedStore, SQLiteStore } from '../lib/store.mjs';

describe('checks', () => {
  const baseSample = {
    spawned: 8000,
    lifetimes: 4.0,
    faults: 0,
    regionBytes: 2 * 1048576,
    allocatedBytes: 6 * 1048576,
    jsHeapBytes: 2 * 1048576,
    rssBytes: 80 * 1048576,
    storeEntries: 120,
    storeBytes: 48000,
  };
  const baseBaseline = {
    steadyRegionBytes: 2 * 1048576,
    steadyAllocatedBytes: 6 * 1048576,
    steadyJSHeap: 2 * 1048576,
    steadyRSS: 80 * 1048576,
    earlySpawnUs: [24, 26, 25],
    lateSpawnUs: [25, 27, 26, 24, 25],
    earlyMissUs: [5, 5.2, 4.9],
    lateMissUs: [5.1, 5.0, 5.2, 4.8, 5.1],
  };
  const baseOpts = { population: 2000, datamodel: 'ecmascript' };

  it('passes all 9 checks on flat steady-state metrics', () => {
    const result = evaluateChecks(baseSample, baseBaseline, baseOpts);
    assert.equal(result.ok, true);
    assert.equal(result.checks.length, 9);
    assert.deepEqual(result.failures, []);
  });

  it('catches region growth, JS heap leak, miss-lookup cliff, and store leak', () => {
    const leaked = {
      ...baseSample,
      regionBytes: baseSample.regionBytes + 4096,
      jsHeapBytes: 12 * 1048576,
      storeEntries: 2500,
      faults: 1,
    };
    const degraded = {
      ...baseBaseline,
      lateMissUs: [300, 320, 310, 340, 330],
    };
    const result = evaluateChecks(leaked, degraded, baseOpts);
    assert.equal(result.ok, false);
    const failedNames = result.checks.filter((c) => !c.ok).map((c) => c.name);
    assert.deepEqual(failedNames, [
      'no faults or handler errors',
      'region fixed in steady state',
      'QuickJS heap bounded',
      'hibernation store bounded',
      'miss lookup latency flat',
    ]);
  });

  it('computes medians and sliding windows accurately', () => {
    assert.equal(median([9, 1, 5]), 5);
    const early = [];
    const late = [];
    for (let i = 1; i <= 8; i++) pushWindow(early, late, i);
    assert.deepEqual(early, [1, 2, 3]);
    assert.deepEqual(late, [4, 5, 6, 7, 8]);
  });

  it('evaluates hibernated-mode turnover and store bounds', () => {
    const hibOpts = { population: 500000, resident: 2000, datamodel: 'ecmascript' };
    const hibSample = {
      ...baseSample,
      spawned: 505000,
      hibernations: 503000,
      wakes: 5000,
      storeEntries: 498000,
      storeBytes: 150 * 1048576,
    };
    const pass = evaluateChecks(hibSample, baseBaseline, hibOpts);
    assert.equal(pass.ok, true);

    const noWakes = evaluateChecks({ ...hibSample, wakes: 0 }, baseBaseline, hibOpts);
    assert.equal(noWakes.ok, false);
    assert.match(noWakes.failures[0], /population churned via hibernation/);
  });
});

describe('SQLiteStore', () => {
  it('handles batched save, overwrite, read-your-own-writes, delete, and cleanup', async () => {
    const store = await SQLiteStore.open();
    const dir = store.dir;
    try {
      store.save(10n, new Uint8Array([1, 2, 3]));
      store.save(20n, new Uint8Array([4, 5]));
      assert.deepEqual(Array.from(store.load(10n)), [1, 2, 3]);
      assert.equal(store.entries, 2);
      assert.ok(store.bytes > 0);

      // Overwrite existing committed row and delete another
      store.save(10n, new Uint8Array([9, 8, 7, 6]));
      store.delete(20n);
      store.delete(undefined);
      assert.equal(store.entries, 1);
      assert.deepEqual(Array.from(store.load(10n)), [9, 8, 7, 6]);
      assert.throws(() => store.load(20n), /missing hibernated blob/);
    } finally {
      store.close();
    }
    assert.equal(fs.existsSync(dir), false);
  });
});

describe('CountedStore', () => {
  it('tracks live bytes across save, overwrite, load, and delete', () => {
    const store = new CountedStore();
    store.save(1n, new Uint8Array([1, 2, 3, 4]));
    assert.equal(store.bytes, 4);
    assert.equal(store.saves, 1);

    store.save(1n, new Uint8Array([1, 2]));
    assert.equal(store.bytes, 2);
    assert.equal(store.blobs.size, 1);

    const loaded = store.load(1n);
    assert.equal(loaded.byteLength, 2);
    assert.equal(store.loads, 1);

    store.delete(1n);
    assert.equal(store.bytes, 0);
    assert.equal(store.blobs.size, 0);
  });
});

describe('RunHistory', () => {
  it('persists bounded runs, downsamples series, and prunes old files', () => {
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'ta-soak-test-'));
    try {
      const history = new RunHistory(dir, { maxRuns: 3, maxSeriesFiles: 2, maxSeriesPoints: 5 });
      const samples = Array.from({ length: 20 }, (_, i) => ({ t: i }));
      for (let i = 1; i <= 4; i++) {
        history.record({ id: `run-${i}`, ok: i % 2 === 0 }, samples, [`line-${i}`]);
      }
      assert.deepEqual(history.recent().map((r) => r.id), ['run-4', 'run-3', 'run-2']);
      assert.deepEqual(history.totals(), { runs: 3, passed: 2, failed: 1 });
      assert.equal(history.readSeries('run-2'), null);
      const series = JSON.parse(history.readSeries('run-4'));
      assert.equal(series.samples.length, 5);
      assert.equal(series.samples[0].t, 0);
      assert.equal(series.samples[4].t, 19);
      assert.equal(downsample(samples, 5).length, 5);
    } finally {
      fs.rmSync(dir, { recursive: true, force: true });
    }
  });
});

describe('SoakScheduler', () => {
  it('keeps the cadence and the rotation across a restart', () => {
    const profiles = resolveProfiles({});
    const startedAt = new Date(Date.now() - 10 * 60 * 1000).toISOString();
    const history = { recent: () => [{ profile: profiles[1].id, startedAt }], totals: () => ({}) };
    const scheduler = new SoakScheduler({ runScript: '/nonexistent', sha: 'test', profiles, history, durationSec: 300, intervalSec: 1800 });
    try {
      scheduler.start();
      const snapshot = scheduler.snapshot();
      assert.equal(snapshot.active, null);
      assert.equal(snapshot.nextProfile, profiles[2].id);
      assert.ok(Math.abs(Date.parse(snapshot.nextRunAt) - (Date.parse(startedAt) + 1800 * 1000)) < 1000);
    } finally {
      scheduler.stop();
    }
  });

  it('runs each profile in the main stream, then in the release stream when there is one', () => {
    const profiles = resolveProfiles({});
    const startedAt = new Date().toISOString();
    const runs = [];
    const history = { recent: () => runs, totals: () => ({}) };
    let release = null;
    const scheduler = new SoakScheduler({ runScript: '/nonexistent', sha: 'test', profiles, history, release: () => release });
    const next = (last) => {
      runs[0] = { ...last, startedAt };
      scheduler.start();
      const { nextProfile, nextStream } = scheduler.snapshot();
      scheduler.stop();
      return [nextProfile, nextStream];
    };
    assert.deepEqual(next({ profile: profiles[1].id }), [profiles[2].id, 'main']);
    release = { version: '0.6.0', packages: '/nonexistent' };
    assert.deepEqual(next({ profile: profiles[1].id }), [profiles[1].id, 'release']);
    assert.deepEqual(next({ profile: profiles[1].id, stream: 'release' }), [profiles[2].id, 'main']);
    assert.deepEqual(next({ profile: profiles.at(-1).id, stream: 'release' }), [profiles[0].id, 'main']);
  });
});
