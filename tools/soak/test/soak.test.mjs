import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { describe, it } from 'node:test';
import { evaluateChecks, median, pushWindow } from '../lib/checks.mjs';
import { downsample, RunHistory } from '../lib/history.mjs';
import { CountedStore } from '../lib/store.mjs';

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
