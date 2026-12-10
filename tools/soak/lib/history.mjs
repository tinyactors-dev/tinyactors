// Bounded on-disk persistence for soak run summaries and downsampled time series.

import fs from 'node:fs';
import path from 'node:path';

export function downsample(samples, maxPoints) {
  if (samples.length <= maxPoints) return samples;
  if (maxPoints <= 1) return samples.slice(-1);
  const out = [];
  const step = (samples.length - 1) / (maxPoints - 1);
  for (let i = 0; i < maxPoints; i++) {
    out.push(samples[Math.round(i * step)]);
  }
  return out;
}

export class RunHistory {
  constructor(dataDir, { maxRuns = 200, maxSeriesFiles = 60, maxSeriesPoints = 300 } = {}) {
    this.dataDir = path.resolve(dataDir);
    this.seriesDir = path.join(this.dataDir, 'series');
    this.runsFile = path.join(this.dataDir, 'runs.json');
    this.maxRuns = maxRuns;
    this.maxSeriesFiles = maxSeriesFiles;
    this.maxSeriesPoints = maxSeriesPoints;
    fs.mkdirSync(this.seriesDir, { recursive: true });
    this.runs = this.#load();
  }

  #load() {
    if (!fs.existsSync(this.runsFile)) return [];
    try {
      const parsed = JSON.parse(fs.readFileSync(this.runsFile, 'utf8'));
      return Array.isArray(parsed) ? parsed : [];
    } catch {
      return [];
    }
  }

  #saveRuns() {
    const trimmed = this.runs.slice(0, this.maxRuns);
    const tmp = `${this.runsFile}.tmp`;
    fs.writeFileSync(tmp, `${JSON.stringify(trimmed, null, 2)}\n`);
    fs.renameSync(tmp, this.runsFile);
  }

  #pruneSeries() {
    const keep = new Set(this.runs.slice(0, this.maxSeriesFiles).map((r) => `${r.id}.json`));
    try {
      for (const name of fs.readdirSync(this.seriesDir)) {
        if (!keep.has(name)) fs.unlinkSync(path.join(this.seriesDir, name));
      }
    } catch {
      // ignore concurrent cleanup
    }
  }

  record(summary, samples, logs) {
    this.runs.unshift(summary);
    if (this.runs.length > this.maxRuns) this.runs.length = this.maxRuns;
    this.#saveRuns();
    try {
      const file = path.join(this.seriesDir, `${summary.id}.json`);
      fs.writeFileSync(file, JSON.stringify({
        run: summary,
        samples: downsample(samples, this.maxSeriesPoints),
        logs: logs.slice(-80),
      }));
      this.#pruneSeries();
    } catch {
      // non-fatal disk write
    }
  }

  readSeries(id) {
    if (!/^[A-Za-z0-9._-]+$/.test(id)) return null;
    const file = path.join(this.seriesDir, `${id}.json`);
    if (!fs.existsSync(file)) return null;
    return fs.readFileSync(file, 'utf8');
  }

  totals() {
    let passed = 0;
    for (const run of this.runs) {
      if (run.ok) passed++;
    }
    return { runs: this.runs.length, passed, failed: this.runs.length - passed };
  }

  recent(limit = 50) {
    return this.runs.slice(0, limit);
  }
}
