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
  const deepPath = 'built-ins/Array/prototype/map/15.4.4.19-8-1.js';
  const url = `http://127.0.0.1:${port}/compatibility/#test=${encodeURIComponent(deepPath)}`;
  ab('open', url);
  ab('set', 'viewport', '1440', '900', '2');
  ab('wait', '.compat__test-path');

  // 1. Deep-link opens exact test, renders non-collapsed sidebar list row, and auto-runs across all 4 engines
  const passStatus = abJSON(`(async () => {
    const start = Date.now();
    while (Date.now() - start < 25000) {
      const txt = document.querySelector(".compat__run-status")?.textContent || "";
      if (txt.startsWith("Completed")) return txt;
      await new Promise(r => setTimeout(r, 200));
    }
    throw new Error("Timed out waiting for passing test: " + (document.querySelector(".compat__run-status")?.textContent || ""));
  })()`);

  const deepCheck = abJSON(`(() => {
    const activeRow = document.querySelector(".compat__drill-row--active");
    const firstRow = document.querySelector(".compat__drill-row");
    return {
      activePath: activeRow?.dataset.path || null,
      activeHeight: activeRow ? Math.round(activeRow.getBoundingClientRect().height) : 0,
      firstHeight: firstRow ? Math.round(firstRow.getBoundingClientRect().height) : 0,
      scrollY: Math.round(window.scrollY),
    };
  })()`);
  if (deepCheck.activePath !== deepPath || deepCheck.activeHeight < 24 || deepCheck.firstHeight < 24) {
    throw new Error(`Deep-link sidebar row broken: ${JSON.stringify(deepCheck)}`);
  }
  if (deepCheck.scrollY > 120) {
    throw new Error(`Deep-link scrolled page unexpectedly to y=${deepCheck.scrollY}`);
  }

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

  // 2. Click curated Temporal quick-pick chip and verify it runs
  ab('click', '.compat__pick');
  const pickStatus = abJSON(`(async () => {
    const start = Date.now();
    while (Date.now() - start < 25000) {
      const hash = decodeURIComponent(window.location.hash || "");
      const txt = document.querySelector(".compat__run-status")?.textContent || "";
      if (hash.includes("Temporal") && txt.startsWith("Completed")) return txt;
      await new Promise(r => setTimeout(r, 200));
    }
    throw new Error("Timed out waiting for Temporal quick-pick: " + (document.querySelector(".compat__run-status")?.textContent || ""));
  })()`);

  // 2b. Filter to Fail (0 failures message) then Skip and open first skipped test
  ab('click', '.compat__pill[data-status="fail"]');
  ab('wait', '.compat__empty');
  ab('click', '.compat__pill[data-status="skip"]');
  ab('wait', '.compat__test-list--search .compat__test-item');
  ab('click', '.compat__test-list--search .compat__test-item');
  const skipStatus = abJSON(`(async () => {
    const start = Date.now();
    while (Date.now() - start < 25000) {
      const txt = document.querySelector(".compat__run-status")?.textContent || "";
      if (txt.startsWith("Completed")) return txt;
      await new Promise(r => setTimeout(r, 200));
    }
    throw new Error("Timed out waiting for skipped test: " + (document.querySelector(".compat__run-status")?.textContent || ""));
  })()`);

  // 3. Check hidden batch box + Run all button
  const uiChecks = abJSON(`(() => {
    const batch = document.querySelector(".compat__batch");
    const batchHidden = batch && getComputedStyle(batch).display === "none";
    const runAllText = document.querySelector(".compat__run-all-btn")?.textContent?.trim() || "";
    return { batchHidden, runAllText };
  })()`);
  if (!uiChecks.batchHidden) throw new Error('Hidden .compat__batch element is still visible');
  if (!/Run all \d[\d,]* tests/.test(uiChecks.runAllText)) {
    throw new Error(`Expected Run all tests button, got ${JSON.stringify(uiChecks.runAllText)}`);
  }

  // 3b. Click "Run all tests", verify streaming execution across 4 engines, then stop cleanly
  ab('scrollintoview', '.compat__run-all-btn');
  ab('click', '.compat__run-all-btn');
  ab('wait', '--fn', `(() => {
    const nums = Array.from(document.querySelectorAll(".compat__batch-nums")).map((el) => el.textContent);
    const meta = document.querySelector(".compat__batch-meta")?.textContent || "";
    return nums.length === 4 && nums.some((t) => !t.startsWith("0/")) && meta.includes("Shard 1/437");
  })()`);
  ab('scrollintoview', '.compat__batch');
  ab('click', '.compat__batch-stop');
  ab('wait', '--fn', `(document.querySelector(".compat__batch-status")?.textContent || "").startsWith("Stopped ")`);
  // Dismiss batch panel before mobile checks
  ab('click', '.compat__batch-dismiss');

  // 4. Verify prefers-reduced-motion disables bar transitions
  ab('set', 'media', 'light', 'reduced-motion');
  const reducedDur = abJSON(`getComputedStyle(document.querySelector(".compat__bar-fill")).transitionDuration`);
  if (reducedDur !== '0s') throw new Error(`Expected 0s bar transition under prefers-reduced-motion, got ${reducedDur}`);

  // 5. Verify mobile (390px) tab switcher & breadcrumb drill-down UX
  ab('set', 'viewport', '390', '844', '2');
  const mobDefault = abJSON(`(() => {
    const root = document.querySelector(".compat");
    const tabsVisible = getComputedStyle(document.querySelector(".compat__mobile-tabs")).display !== "none";
    const sidebarHidden = getComputedStyle(document.querySelector(".compat__sidebar")).display === "none";
    const cardsVisible = getComputedStyle(document.querySelector(".compat__cards")).display !== "none";
    return {
      view: root.dataset.mobileView,
      tabsVisible,
      sidebarHidden,
      cardsVisible,
      scrollW: document.documentElement.scrollWidth,
      clientW: document.documentElement.clientWidth,
    };
  })()`);
  if (!mobDefault.tabsVisible || !mobDefault.sidebarHidden || !mobDefault.cardsVisible) {
    throw new Error(`Unexpected mobile default state: ${JSON.stringify(mobDefault)}`);
  }
  if (mobDefault.scrollW > mobDefault.clientW) {
    throw new Error(`Mobile horizontal overflow: ${mobDefault.scrollW} > ${mobDefault.clientW}`);
  }

  ab('click', '.compat__tab[data-view="browse"]');
  // Clear Fail filter so breadcrumb drill-down is active
  ab('click', '.compat__pill[data-status="all"]');
  ab('wait', '.compat__drill-row--test');
  const mobBrowse = abJSON(`(() => ({
    view: document.querySelector(".compat").dataset.mobileView,
    crumbs: document.querySelectorAll(".compat__crumb").length,
    rows: document.querySelectorAll(".compat__drill-row").length,
    mainHidden: getComputedStyle(document.querySelector(".compat__main")).display === "none",
  }))()`);
  if (mobBrowse.view !== 'browse' || !mobBrowse.mainHidden || mobBrowse.crumbs < 2 || mobBrowse.rows < 1) {
    throw new Error(`Unexpected mobile browse state: ${JSON.stringify(mobBrowse)}`);
  }

  // Tapping a test in mobile Browse auto-switches back to Test & results
  ab('scrollintoview', '.compat__drill-row--test');
  ab('click', '.compat__drill-row--test');
  const mobAfterTap = abJSON(`document.querySelector(".compat").dataset.mobileView`);
  if (mobAfterTap !== 'test') throw new Error(`Expected mobile tap to switch to 'test', got ${mobAfterTap}`);

  // 5b. Verify zero vertical layout bounce on mobile (390px) while streaming Run all tests
  ab('scrollintoview', '.compat__run-all-btn');
  ab('click', '.compat__run-all-btn');
  ab('wait', '--fn', `(() => {
    const n = Array.from(document.querySelectorAll(".compat__batch-nums")).map((el) => parseInt(el.textContent.replace(/,/g, ""), 10));
    return n.length === 4 && Math.max(...n) >= 3;
  })()`);
  const mobStability = abJSON(`(async () => {
    const box = document.querySelector(".compat__batch");
    const heights = [];
    for (let i = 0; i < 12; i++) {
      await new Promise((r) => requestAnimationFrame(r));
      heights.push(Math.round(box.getBoundingClientRect().height));
    }
    return {
      minH: Math.min(...heights),
      maxH: Math.max(...heights),
      scrollW: document.documentElement.scrollWidth,
      clientW: document.documentElement.clientWidth,
    };
  })()`);
  ab('scrollintoview', '.compat__batch');
  ab('click', '.compat__batch-stop');
  if (mobStability.minH !== mobStability.maxH) {
    throw new Error(`Mobile streaming batch box bounced vertically: ${JSON.stringify(mobStability)}`);
  }
  if (mobStability.scrollW > mobStability.clientW) {
    throw new Error(`Mobile horizontal overflow during streaming: ${mobStability.scrollW} > ${mobStability.clientW}`);
  }

  // 6. Verify zero console / page errors
  const errors = ab('errors');
  if (errors && errors.trim() !== '') throw new Error(`Console/page errors:\n${errors}`);

  console.log(`compatibility-browser: PASS (${passStatus}; ${pickStatus}; ${skipStatus}; reduced-motion=${reducedDur}; mobile-drill=${mobBrowse.rows} rows; 0 errors)`);
} finally {
  try { ab('close'); } catch { /* ignore */ }
  server.kill('SIGTERM');
}
