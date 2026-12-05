// Automated Chromium test for /compatibility/ (p3-conformance-page):
// loads the built site, opens one passing and one failing test262 test,
// runs both across all 4 Web Worker engines (tinyscript, djs, quickjs-wasi,
// Psychoscript), checks the result cards, reduced-motion behaviour, and zero
// console/page errors. Uses the local Chromium installed with agent-browser.

import { execFileSync, spawn } from 'node:child_process';
import { createServer } from 'node:http';
import { readFile } from 'node:fs/promises';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const siteRoot = path.resolve(__dirname, '..');
const buildDir = path.join(siteRoot, 'build', 'site');
const serveScript = path.resolve(siteRoot, '../../kit/tools/serve.mjs');

const session = `compat-test-${process.pid}`;
const env = { ...process.env, AGENT_BROWSER_NAMESPACE: 'compat-ci' };

function ab(...args) {
  return execFileSync('agent-browser', ['--session', session, ...args], {
    env,
    encoding: 'utf8',
    timeout: 45_000,
  }).trim();
}

function abJSON(expr) {
  const raw = ab('eval', expr);
  return JSON.parse(raw);
}

// Start an ephemeral local server on port 0 (or pick a free port via net).
const port = await new Promise((resolve, reject) => {
  const srv = createServer();
  srv.listen(0, '127.0.0.1', () => {
    const addr = srv.address();
    srv.close(() => resolve(addr.port));
  });
  srv.on('error', reject);
});

const server = spawn(process.execPath, [serveScript, buildDir, String(port)], {
  stdio: ['ignore', 'pipe', 'pipe'],
});

await new Promise((resolve, reject) => {
  const timer = setTimeout(() => reject(new Error('local server failed to start')), 5000);
  server.stdout.on('data', (chunk) => {
    if (String(chunk).includes('serves')) {
      clearTimeout(timer);
      resolve();
    }
  });
  server.on('exit', (code) => {
    clearTimeout(timer);
    reject(new Error(`local server exited with ${code}`));
  });
});

try {
  const url = `http://127.0.0.1:${port}/compatibility/`;
  ab('open', url);
  ab('set', 'viewport', '1280', '960', '2');
  ab('wait', '.compat__test-path');

  // 1. Run default passing test across all 4 engines
  ab('click', '.compat__controls .ta-btn--primary');
  const passStatus = abJSON(`(async () => {
    const start = Date.now();
    while (Date.now() - start < 25000) {
      const txt = document.querySelector(".compat__run-status")?.textContent || "";
      if (txt.startsWith("Completed")) return txt;
      await new Promise(r => setTimeout(r, 200));
    }
    throw new Error("Timed out waiting for passing test: " + (document.querySelector(".compat__run-status")?.textContent || ""));
  })()`);

  const passCards = abJSON(`(() => [...document.querySelectorAll(".compat__card")].map(c => ({
    engine: c.dataset.engine,
    verdict: c.dataset.verdict,
    dots: c.querySelectorAll(".compat__strip-dot").length,
    median: c.querySelector(".compat__card-median")?.textContent || "",
  })))()`);

  if (passCards.length !== 4) throw new Error(`Expected 4 engine cards, got ${passCards.length}`);
  for (const id of ['tinyscript', 'djs', 'quickjs-wasi']) {
    const card = passCards.find((c) => c.engine === id);
    if (!card || card.verdict !== 'pass') throw new Error(`Expected ${id} to pass default test, got ${JSON.stringify(card)}`);
    if (card.dots !== 10) throw new Error(`Expected 10 distribution dots for ${id}, got ${card.dots}`);
  }
  const psCard = passCards.find((c) => c.engine === 'psychoscript');
  if (!psCard || psCard.dots !== 10) throw new Error(`Expected Psychoscript card to run 10 iterations, got ${JSON.stringify(psCard)}`);

  // 2. Filter to Fail, open first failing test, run across all 4 engines
  ab('click', '.compat__pill[data-status="fail"]');
  ab('wait', '.compat__test-list--search .compat__test-item');
  ab('click', '.compat__test-list--search .compat__test-item');
  const failStatus = abJSON(`(async () => {
    const start = Date.now();
    while (Date.now() - start < 25000) {
      const txt = document.querySelector(".compat__run-status")?.textContent || "";
      if (txt.startsWith("Completed")) return txt;
      await new Promise(r => setTimeout(r, 200));
    }
    throw new Error("Timed out waiting for failing test: " + (document.querySelector(".compat__run-status")?.textContent || ""));
  })()`);

  const failCards = abJSON(`(() => [...document.querySelectorAll(".compat__card")].map(c => ({
    engine: c.dataset.engine,
    verdict: c.dataset.verdict,
    detail: c.querySelector(".compat__card-detail")?.textContent || "",
  })))()`);
  const tsFail = failCards.find((c) => c.engine === 'tinyscript');
  if (!tsFail || (tsFail.verdict !== 'fail' && tsFail.verdict !== 'refused')) {
    throw new Error(`Expected tinyscript to fail or refuse expected-failure test, got ${JSON.stringify(tsFail)}`);
  }

  // 3. Check reduced motion CSS rule + no empty hidden batch box visible
  const uiChecks = abJSON(`(() => {
    const batch = document.querySelector(".compat__batch");
    const batchHidden = batch && getComputedStyle(batch).display === "none";
    const hasTree = Boolean(document.querySelector("[role='tree'] [role='treeitem']"));
    return { batchHidden, hasTree };
  })()`);
  if (!uiChecks.batchHidden) throw new Error('Hidden .compat__batch element is still visible');

  // 4. Verify prefers-reduced-motion disables bar transitions
  ab('set', 'media', 'light', 'reduced-motion');
  const reducedDur = abJSON(`getComputedStyle(document.querySelector(".compat__bar-fill")).transitionDuration`);
  if (reducedDur !== '0s') throw new Error(`Expected 0s bar transition under prefers-reduced-motion, got ${reducedDur}`);

  // 5. Verify zero console / page errors
  const errors = ab('errors');
  if (errors && errors.trim() !== '') throw new Error(`Console/page errors:\n${errors}`);

  console.log(`compatibility-browser: PASS (${passStatus}; ${failStatus}; reduced-motion=${reducedDur}; 0 errors)`);
} finally {
  try { ab('close'); } catch { /* ignore */ }
  server.kill('SIGTERM');
}
