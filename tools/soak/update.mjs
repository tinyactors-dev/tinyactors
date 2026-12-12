#!/usr/bin/env node
// Keeps ta-soak on the latest origin/main (ta-soak-update.timer runs it every
// ten minutes). It fetches into the VM's checkout and, when a new commit
// changes what the soak bundle is built from, builds and installs it with
// `mise run soak:install` from that commit, which switches releases only
// after the build succeeds and the new server answers its health check.
// It waits for the scheduler to be idle and holds it paused while it builds,
// so a build never runs beside a soak run. A commit that fails to build is
// left alone until main moves on, or for RETRY_FAILED_MS.
//
// It also keeps the release stream on the latest published @tinyactors/node
// and @tinyactors/wasm: a new version on npm is installed beside the current
// one, checked to load, and switched to by renaming a symlink, which the
// server reads before each release run.
//
// The timer runs the copy in the current release, so a deploy updates the
// updater too.

import { execFileSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const SRC = path.join(os.homedir(), 'soak/src');
const MISE = path.join(os.homedir(), '.local/bin/mise');
const DATA_DIR = path.resolve(process.env.SOAK_DATA_DIR || path.join(os.homedir(), 'soak/data'));
const STATE_FILE = path.join(DATA_DIR, 'update.json');
const PORT = Number(process.env.PORT || 8000);
const RELEASE_DIR = process.env.SOAK_RELEASE_DIR || path.join(os.homedir(), 'soak/published/current');
const NPM = path.join(path.dirname(process.execPath), 'npm');
// systemd's PATH has neither mise nor node (npm and the build's own mise calls need them).
const ENV = { ...process.env, PATH: `${path.dirname(MISE)}:${path.dirname(process.execPath)}:${process.env.PATH}` };
const RETRY_FAILED_MS = 6 * 3600 * 1000;

// What Soak.build_artifacts! and Soak.bundle (mise/lib/soak.rb) read: a
// commit that changes none of these builds the same release.
const SOURCES = [
  'tools/soak',
  'tinyactors-core',
  'tinyactors-napi',
  'tinyxml',
  '.agents/skills/tinyactors-design/assets',
  'mise',
  'mise.toml',
];

const git = (...args) => execFileSync('git', args, { cwd: SRC, encoding: 'utf8', stdio: ['ignore', 'pipe', 'inherit'] }).trim();

function commit(rev) {
  try {
    return rev ? git('rev-parse', '--verify', '--quiet', `${rev}^{commit}`) : null;
  } catch {
    return null;
  }
}

function changed(from, to) {
  try {
    execFileSync('git', ['diff', '--quiet', from, to, '--', ...SOURCES], { cwd: SRC, stdio: 'ignore' });
    return false;
  } catch {
    return true;
  }
}

async function api(method, route) {
  const response = await fetch(`http://127.0.0.1:${PORT}${route}`, { method });
  if (!response.ok) throw new Error(`${method} ${route}: ${response.status}`);
  return response.json();
}

function readState() {
  try {
    return JSON.parse(fs.readFileSync(STATE_FILE, 'utf8'));
  } catch {
    return {};
  }
}

const state = readState();

function save(fields) {
  Object.assign(state, fields, { checkedAt: new Date().toISOString() });
  fs.mkdirSync(DATA_DIR, { recursive: true });
  fs.writeFileSync(`${STATE_FILE}.tmp`, `${JSON.stringify(state, null, 2)}\n`);
  fs.renameSync(`${STATE_FILE}.tmp`, STATE_FILE);
  process.stdout.write(`soak-update: ${state.state} (origin ${state.origin?.slice(0, 9)}, handled ${state.handled?.slice(0, 9)})` +
    `${state.state === 'error' || state.state === 'failed' ? `: ${state.error}` : ''}; ` +
    `release v${state.release?.version}${state.release?.error ? `: ${state.release.error}` : ''}\n`);
}

function installedRelease() {
  try {
    return JSON.parse(fs.readFileSync(path.join(RELEASE_DIR, 'node_modules/@tinyactors/node/package.json'), 'utf8')).version;
  } catch {
    return null;
  }
}

function updateRelease() {
  const version = execFileSync(NPM, ['view', '@tinyactors/node', 'version'], { env: ENV, encoding: 'utf8' }).trim();
  if (version === installedRelease()) return;
  const published = path.dirname(RELEASE_DIR);
  const dir = path.join(published, version);
  fs.rmSync(dir, { recursive: true, force: true });
  fs.mkdirSync(dir, { recursive: true });
  execFileSync(NPM, ['install', '--prefix', dir, '--no-audit', '--no-fund', '--silent',
    `@tinyactors/node@${version}`, `@tinyactors/wasm@${version}`], { env: ENV, stdio: ['ignore', 'inherit', 'inherit'] });
  const entries = ['node', 'wasm'].map((name) => path.join(dir, 'node_modules/@tinyactors', name, 'index.mjs'));
  execFileSync(process.execPath, ['--input-type=module', '-e',
    entries.map((entry) => `await import(${JSON.stringify(entry)});`).join(' ')], { stdio: ['ignore', 'inherit', 'inherit'] });
  fs.rmSync(`${RELEASE_DIR}.next`, { force: true });
  fs.symlinkSync(version, `${RELEASE_DIR}.next`);
  fs.renameSync(`${RELEASE_DIR}.next`, RELEASE_DIR);
  for (const name of fs.readdirSync(published)) {
    if (name !== version && name !== path.basename(RELEASE_DIR)) fs.rmSync(path.join(published, name), { recursive: true, force: true });
  }
}

async function update() {
  git('fetch', '--quiet', 'origin', 'main');
  const origin = commit('origin/main');
  const deployed = commit(fs.readFileSync(path.join(HERE, 'RELEASE_SHA'), 'utf8').trim());
  const handled = commit(state.handled) || deployed;

  if (handled === origin) return save({ state: 'current', origin, handled, error: null });
  if (handled && !changed(handled, origin)) return save({ state: 'unchanged', origin, handled: origin, error: null });
  if (state.failed === origin && Date.now() - Date.parse(state.failedAt) < RETRY_FAILED_MS) {
    return save({ state: 'failed', origin });
  }

  const status = await api('GET', '/api/status');
  if (status.paused) return save({ state: 'paused', origin, error: null });
  if (status.active) return save({ state: 'waiting', origin, error: null });

  await api('POST', '/api/pause');
  try {
    git('checkout', '--quiet', '--force', '--detach', origin);
    git('clean', '-fdq');
    execFileSync(MISE, ['run', 'soak:install', '--duration', String(status.durationSec), '--interval', String(status.intervalSec)],
      { cwd: SRC, stdio: ['ignore', 'inherit', 'inherit'], env: ENV });
  } catch (error) {
    await api('POST', '/api/resume').catch(() => {});
    process.exitCode = 1;
    return save({ state: 'failed', origin, failed: origin, failedAt: new Date().toISOString(), error: error.message.split('\n')[0] });
  }
  return save({ state: 'deployed', origin, handled: origin, deployedAt: new Date().toISOString(), failed: null, error: null });
}

try {
  updateRelease();
  state.release = { version: installedRelease(), error: null };
} catch (error) {
  state.release = { version: installedRelease(), error: error.message.split('\n')[0] };
}

try {
  await update();
} catch (error) {
  process.exitCode = 1;
  save({ state: 'error', error: error.message.split('\n')[0] });
}
