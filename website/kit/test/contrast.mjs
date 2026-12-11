#!/usr/bin/env node
// Automated WCAG 2.1 AA contrast audit for a built kit site across both
// `prefers-color-scheme: light` and `prefers-color-scheme: dark`.
//
// Zero npm dependencies: serves the static output directory on an ephemeral
// localhost port and drives headless Chrome/Chromium over the DevTools
// Protocol using Node 22's built-in WebSocket.
//
// Usage:
//   node website/kit/test/contrast.mjs <site-out-dir> [--require-browser]

import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { createInterface } from 'node:readline';

const args = process.argv.slice(2);
const requireBrowser = args.includes('--require-browser');
const dirArg = args.find((a) => !a.startsWith('--'));
if (!dirArg) {
  console.error('Usage: node website/kit/test/contrast.mjs <site-out-dir> [--require-browser]');
  process.exit(2);
}
const siteDir = path.resolve(dirArg);

function findChrome() {
  if (process.env.CHROME && fs.existsSync(process.env.CHROME)) return process.env.CHROME;
  const home = process.env.HOME || '';
  const abDir = path.join(home, '.agent-browser', 'browsers');
  if (fs.existsSync(abDir)) {
    for (const entry of fs.readdirSync(abDir).sort().reverse()) {
      const bin = path.join(abDir, entry, 'chrome');
      if (fs.existsSync(bin)) return bin;
    }
  }
  const candidates = [
    '/usr/bin/chromium',
    '/usr/bin/chromium-browser',
    '/usr/bin/google-chrome',
    '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome',
  ];
  return candidates.find((p) => fs.existsSync(p)) || null;
}

const MIME = {
  '.html': 'text/html; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.mjs': 'text/javascript; charset=utf-8',
  '.svg': 'image/svg+xml',
  '.png': 'image/png',
  '.webp': 'image/webp',
  '.woff2': 'font/woff2',
  '.json': 'application/json',
  '.xml': 'application/xml',
  '.wasm': 'application/wasm',
};

function startServer(root) {
  return new Promise((resolve) => {
    const server = http.createServer((req, res) => {
      const urlPath = decodeURIComponent((req.url || '/').split('?')[0]);
      let filePath = path.join(root, urlPath);
      if (fs.existsSync(filePath) && fs.statSync(filePath).isDirectory()) {
        filePath = path.join(filePath, 'index.html');
      }
      if (!fs.existsSync(filePath) || !fs.statSync(filePath).isFile()) {
        res.writeHead(404);
        res.end('Not found');
        return;
      }
      const ext = path.extname(filePath);
      res.writeHead(200, { 'Content-Type': MIME[ext] || 'application/octet-stream' });
      fs.createReadStream(filePath).pipe(res);
    });
    server.listen(0, '127.0.0.1', () => resolve({ server, port: server.address().port }));
  });
}

function collectPages(root, base = '') {
  const out = [];
  for (const entry of fs.readdirSync(path.join(root, base), { withFileTypes: true })) {
    if (entry.name.startsWith('preview') || entry.name === 'copywriter') continue;
    const rel = path.join(base, entry.name);
    if (entry.isDirectory()) {
      out.push(...collectPages(root, rel));
    } else if (entry.name === 'index.html') {
      out.push('/' + base.replace(/\\/g, '/') + (base ? '/' : ''));
    }
  }
  return out.sort();
}

async function launchChrome(bin) {
  const proc = spawn(bin, [
    '--headless=new',
    '--remote-debugging-port=0',
    '--no-sandbox',
    '--disable-gpu',
    '--disable-dev-shm-usage',
    '--no-first-run',
    '--window-size=1280,900',
    'about:blank',
  ], { stdio: ['ignore', 'ignore', 'pipe'] });

  const wsURL = await new Promise((resolve, reject) => {
    const rl = createInterface({ input: proc.stderr });
    const timer = setTimeout(() => reject(new Error('Chrome startup timed out')), 15000);
    rl.on('line', (line) => {
      const m = line.match(/DevTools listening on (ws:\/\/\S+)/);
      if (m) { clearTimeout(timer); resolve(m[1]); }
    });
    proc.on('exit', (code) => { clearTimeout(timer); reject(new Error(`Chrome exited ${code}`)); });
  });
  return { proc, wsURL };
}

class CDPConnection {
  constructor(ws) {
    this.ws = ws;
    this.nextID = 1;
    this.pending = new Map();
    this.listeners = new Map();
    ws.addEventListener('message', (ev) => {
      const msg = JSON.parse(ev.data);
      if (msg.id && this.pending.has(msg.id)) {
        const { resolve, reject } = this.pending.get(msg.id);
        this.pending.delete(msg.id);
        if (msg.error) reject(new Error(msg.error.message));
        else resolve(msg.result);
      } else if (msg.method) {
        const key = `${msg.sessionId || ''}:${msg.method}`;
        const set = this.listeners.get(key);
        if (set) for (const fn of set) fn(msg.params);
      }
    });
  }

  send(method, params = {}, sessionID) {
    const id = this.nextID++;
    const payload = sessionID ? { id, method, params, sessionId: sessionID } : { id, method, params };
    return new Promise((resolve, reject) => {
      this.pending.set(id, { resolve, reject });
      this.ws.send(JSON.stringify(payload));
    });
  }

  once(method, sessionID) {
    const key = `${sessionID || ''}:${method}`;
    return new Promise((resolve) => {
      let set = this.listeners.get(key);
      if (!set) { set = new Set(); this.listeners.set(key, set); }
      const fn = (params) => { set.delete(fn); resolve(params); };
      set.add(fn);
    });
  }
}

const AUDIT_HELPER = `(() => {
  if (window.__taContrast) return;
  const style = document.createElement('style');
  style.textContent = '*, *::before, *::after { transition-duration: 0s !important; transition-delay: 0s !important; animation-duration: 0s !important; }';
  document.head.appendChild(style);
  const ctx = document.createElement('canvas').getContext('2d');
  function toRGBA(cssColor) {
    if (!cssColor || cssColor === 'transparent') return [0, 0, 0, 0];
    const m = cssColor.match(/^rgba?\\((\\d+(?:\\.\\d+)?),\\s*(\\d+(?:\\.\\d+)?),\\s*(\\d+(?:\\.\\d+)?)(?:,\\s*([\\d.]+))?\\)$/);
    if (m) return [+m[1], +m[2], +m[3], m[4] === undefined ? 1 : +m[4]];
    ctx.clearRect(0, 0, 1, 1);
    ctx.fillStyle = 'rgba(0,0,0,0)';
    ctx.fillStyle = cssColor;
    ctx.fillRect(0, 0, 1, 1);
    const d = ctx.getImageData(0, 0, 1, 1).data;
    return [d[0], d[1], d[2], d[3] / 255];
  }
  function blend(fg, bg) {
    const a = fg[3];
    return [fg[0]*a + bg[0]*(1-a), fg[1]*a + bg[1]*(1-a), fg[2]*a + bg[2]*(1-a), 1];
  }
  function effectiveBg(el) {
    const layers = [];
    let cur = el;
    while (cur && cur.nodeType === 1) {
      const c = toRGBA(getComputedStyle(cur).backgroundColor);
      if (c[3] > 0) layers.push(c);
      cur = cur.parentElement;
    }
    let bg = [255, 255, 255, 1];
    for (let i = layers.length - 1; i >= 0; i--) bg = blend(layers[i], bg);
    return bg;
  }
  function lum([r, g, b]) {
    const f = (v) => { v /= 255; return v <= 0.03928 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4); };
    return 0.2126 * f(r) + 0.7152 * f(g) + 0.0722 * f(b);
  }
  function contrast(c1, c2) {
    const l1 = lum(c1), l2 = lum(c2);
    return (Math.max(l1, l2) + 0.05) / (Math.min(l1, l2) + 0.05);
  }
  function isVisible(el) {
    const r = el.getBoundingClientRect();
    if (r.width <= 0 || r.height <= 0) return false;
    let cur = el;
    while (cur && cur.nodeType === 1) {
      const cs = getComputedStyle(cur);
      if (cs.display === 'none' || cs.visibility === 'hidden' || parseFloat(cs.opacity) === 0) return false;
      if (cur.classList.contains('visually-hidden') || cur.classList.contains('skip')) return false;
      cur = cur.parentElement;
    }
    return true;
  }
  function auditRoot(root, state) {
    const issues = [];
    const seen = new Set();
    const walker = document.createTreeWalker(root, NodeFilter.SHOW_TEXT);
    let node;
    while ((node = walker.nextNode())) {
      const txt = node.nodeValue.trim();
      if (!txt) continue;
      const el = node.parentElement;
      if (!el || el.closest('script, style, noscript, svg, template')) continue;
      if (!isVisible(el)) continue;
      const cs = getComputedStyle(el);
      const fgRaw = toRGBA(cs.color);
      const bg = effectiveBg(el);
      const fg = fgRaw[3] < 1 ? blend(fgRaw, bg) : fgRaw;
      const ratio = contrast(fg, bg);
      const fontSize = parseFloat(cs.fontSize) || 16;
      const fontWeight = parseInt(cs.fontWeight, 10) || 400;
      const isLarge = fontSize >= 24 || (fontSize >= 18.66 && fontWeight >= 700);
      const min = isLarge ? 3.0 : 4.5;
      if (ratio < min) {
        const tag = el.tagName.toLowerCase();
        const cls = typeof el.className === 'string' ? el.className.trim() : '';
        const sec = el.closest('section, header, footer, article, nav')?.id || el.closest('section, header, footer, nav')?.tagName?.toLowerCase() || '';
        const key = [state, tag, cls, sec, cs.color, bg.slice(0, 3).map(Math.round).join(',')].join('|');
        if (seen.has(key)) continue;
        seen.add(key);
        issues.push({
          state, tag, cls, sec,
          text: txt.slice(0, 40),
          fg: 'rgb(' + fg.slice(0, 3).map(Math.round).join(',') + ')',
          bg: 'rgb(' + bg.slice(0, 3).map(Math.round).join(',') + ')',
          ratio: +ratio.toFixed(2),
          min,
        });
      }
    }
    return issues;
  }
  function pickInteractive() {
    const picked = [];
    const seen = new Set();
    for (const el of document.querySelectorAll('a[href], button:not([disabled]), summary, [role="tab"]')) {
      if (!isVisible(el)) continue;
      if (!el.textContent.trim()) continue;
      const cs = getComputedStyle(el);
      const bg = effectiveBg(el);
      const cls = typeof el.className === 'string' ? el.className.trim() : '';
      const sec = el.closest('section, header, footer, nav')?.id || el.closest('section, header, footer, nav')?.tagName?.toLowerCase() || '';
      const key = [el.tagName, cls, sec, cs.color, bg.slice(0, 3).map(Math.round).join(',')].join('|');
      if (seen.has(key)) continue;
      seen.add(key);
      picked.push(el);
    }
    return picked;
  }
  window.__taContrast = { auditRoot, pickInteractive };
})()`;

const bin = findChrome();
if (!bin) {
  const msg = 'contrast: no Chrome/Chromium binary found (set CHROME or install agent-browser)';
  if (requireBrowser) { console.error(msg); process.exit(2); }
  console.log(`${msg}; skipping`);
  process.exit(0);
}

const { server, port } = await startServer(siteDir);
const { proc, wsURL } = await launchChrome(bin);

try {
  const ws = new WebSocket(wsURL);
  await new Promise((r) => ws.addEventListener('open', r, { once: true }));
  const cdp = new CDPConnection(ws);

  const pages = collectPages(siteDir);
  const jobs = [];
  for (const scheme of ['light', 'dark']) {
    for (const p of pages) jobs.push({ scheme, path: p });
  }

  const concurrency = 4;
  const failures = [];
  let cursor = 0;

  async function worker() {
    const { targetId: targetID } = await cdp.send('Target.createTarget', { url: 'about:blank' });
    const { sessionId: sessionID } = await cdp.send('Target.attachToTarget', { targetId: targetID, flatten: true });
    await cdp.send('Page.enable', {}, sessionID);
    await cdp.send('Runtime.enable', {}, sessionID);
    await cdp.send('DOM.enable', {}, sessionID);
    await cdp.send('CSS.enable', {}, sessionID);
    await cdp.send('Emulation.setDeviceMetricsOverride', {
      width: 1280, height: 900, deviceScaleFactor: 1, mobile: false,
    }, sessionID);

    let lastScheme = null;
    while (cursor < jobs.length) {
      const job = jobs[cursor++];
      if (job.scheme !== lastScheme) {
        await cdp.send('Emulation.setEmulatedMedia', {
          features: [{ name: 'prefers-color-scheme', value: job.scheme }],
        }, sessionID);
        lastScheme = job.scheme;
      }
      const loaded = cdp.once('Page.loadEventFired', sessionID);
      await cdp.send('Page.navigate', { url: `http://127.0.0.1:${port}${job.path}` }, sessionID);
      await loaded;
      await cdp.send('Runtime.evaluate', { expression: AUDIT_HELPER }, sessionID);

      const recordIssues = (issues) => {
        for (const i of issues) {
          const sel = `<${i.tag}${i.cls ? '.' + i.cls.split(/\s+/).join('.') : ''}>`;
          const tag = i.state === 'rest' ? '' : `:${i.state}`;
          failures.push(`[${job.scheme}] ${job.path} ${i.ratio}:1 (<${i.min}) ${sel}${tag} in #${i.sec}: ${i.fg} on ${i.bg} — "${i.text}"`);
        }
      };

      const restRes = await cdp.send('Runtime.evaluate', {
        expression: 'window.__taContrast.auditRoot(document.body, "rest")',
        returnByValue: true,
      }, sessionID);
      recordIssues(restRes.result.value || []);

      // Force :hover and :focus-visible on one representative per distinct interactive style.
      await cdp.send('DOM.getDocument', { depth: 0 }, sessionID);
      const listRes = await cdp.send('Runtime.evaluate', {
        expression: 'window.__taContrast.pickInteractive()',
        objectGroup: 'contrast',
      }, sessionID);
      const arrayObjectID = listRes.result.objectId;
      if (arrayObjectID) {
        const props = await cdp.send('Runtime.getProperties', {
          objectId: arrayObjectID,
          ownProperties: true,
        }, sessionID);
        for (const prop of props.result || []) {
          if (!/^\d+$/.test(prop.name) || !prop.value?.objectId) continue;
          const elObjectID = prop.value.objectId;
          const { nodeId: nodeID } = await cdp.send('DOM.requestNode', { objectId: elObjectID }, sessionID);
          if (!nodeID) continue;
          for (const pseudo of ['hover', 'focus-visible']) {
            await cdp.send('CSS.forcePseudoState', { nodeId: nodeID, forcedPseudoClasses: [pseudo] }, sessionID);
            const stateRes = await cdp.send('Runtime.callFunctionOn', {
              objectId: elObjectID,
              functionDeclaration: `function() { return window.__taContrast.auditRoot(this, ${JSON.stringify(pseudo)}); }`,
              returnByValue: true,
            }, sessionID);
            recordIssues(stateRes.result.value || []);
          }
          await cdp.send('CSS.forcePseudoState', { nodeId: nodeID, forcedPseudoClasses: [] }, sessionID);
        }
        await cdp.send('Runtime.releaseObjectGroup', { objectGroup: 'contrast' }, sessionID);
      }
    }
    await cdp.send('Target.closeTarget', { targetId: targetID });
  }

  await Promise.all(Array.from({ length: concurrency }, () => worker()));
  ws.close();

  if (failures.length > 0) {
    const unique = [...new Set(failures)].sort();
    console.error(`contrast: ${unique.length} WCAG AA failure(s) across ${pages.length} pages x 2 themes (rest, :hover, :focus-visible):`);
    for (const f of unique) console.error(`  ${f}`);
    process.exit(1);
  }
  console.log(`contrast: ${pages.length} pages pass WCAG AA in light and dark themes (rest, :hover, :focus-visible)`);
} finally {
  proc.kill();
  server.close();
}
