// @tinyactors/tinyscript in a real browser (Chromium): verifies load() and
// loadRuntime() fetch the bundled WebAssembly modules over HTTP, compile
// TypeScript, preempt on fuel slices while browser timers tick, handle host
// protocol v1 requests, and offload/reload a paused session.
//
// Uses Playwright when installed, otherwise falls back to the orb's preinstalled
// agent-browser Chromium CLI, or skips cleanly if neither is available.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createServer } from 'node:http';
import { readFile } from 'node:fs/promises';
import { execFile, execFileSync } from 'node:child_process';
import { createRequire } from 'node:module';
import { extname, join, normalize } from 'node:path';
import { fileURLToPath } from 'node:url';
import { promisify } from 'node:util';

const execFileAsync = promisify(execFile);

const root = fileURLToPath(new URL('..', import.meta.url));
const TYPES = {
  '.mjs': 'text/javascript',
  '.js': 'text/javascript',
  '.wasm': 'application/wasm',
  '.html': 'text/html',
};

function findPlaywright() {
  const require = createRequire(import.meta.url);
  const paths = [root];
  try {
    paths.push(execFileSync('npm', ['root', '-g'], { encoding: 'utf8' }).trim());
  } catch {
    // No global npm root.
  }
  try {
    return require(require.resolve('playwright', { paths }));
  } catch {
    return null;
  }
}

function hasAgentBrowser() {
  try {
    execFileSync('agent-browser', ['--version'], { stdio: 'ignore' });
    return true;
  } catch {
    return false;
  }
}

const PAGE_HTML = `<!doctype html>
<title>tinyscript browser test</title>
<script type="module">
  import { load, loadRuntime } from '/index.mjs';
  try {
    const ts = await load();
    const program = ts.compile(
      'import { request } from "tinyscript:host"; export function work(n: number): number { let s = 0; for (let i = 0; i < n; i++) s += i; return s + request("bonus", []); }',
      { filename: 'work.ts' },
    );
    const engine = ts.openEngine();
    const session = engine.openSession(program);
    session.call('work', [3000]);

    // Preempt on fuel slices while browser timers run between slices.
    let ticks = 0;
    const timer = setInterval(() => { ticks += 1; }, 0);
    let yields = 0;
    let step = session.run(200);
    while (step.status === 'yield' && yields < 3) {
      yields += 1;
      await new Promise((resolve) => setTimeout(resolve, 1));
      step = session.run(200);
    }

    // Offload mid-run, close, reload on the same engine, and finish with host reply.
    const offloaded = session.offload();
    session.close();
    const restored = engine.reload(program, offloaded);
    step = restored.run(10_000_000);
    while (step.status === 'yield') {
      await new Promise((resolve) => setTimeout(resolve, 1));
      step = restored.run(10_000_000);
    }
    if (step.status !== 'effect' || step.frame.method !== 'bonus') {
      throw new Error('expected bonus effect, got ' + step.status);
    }
    restored.reply(step.requestID, 42);
    step = restored.run(10_000_000);
    clearInterval(timer);
    if (step.status !== 'done') throw new Error('expected done, got ' + step.status);
    const result = restored.readResult();
    const tsb = program.image;
    restored.close();
    engine.close();
    program.close();

    // Verify runtime-only module runs the precompiled .tsb image in the browser.
    const rt = await loadRuntime();
    const rtProg = rt.loadImage(tsb);
    const rtEng = rt.openEngine();
    const rtSes = rtEng.openSession(rtProg);
    rtSes.call('work', [10]);
    let rtStep = rtSes.run(1_000_000);
    rtSes.reply(rtStep.requestID, 5);
    rtStep = rtSes.run(1_000_000);
    const rtResult = rtSes.readResult();
    rtSes.close();
    rtEng.close();
    rtProg.close();

    window.__RESULT__ = {
      ok: true,
      version: ts.version,
      hostProtocolVersion: ts.hostProtocolVersion,
      hasCompiler: ts.hasCompiler,
      rtHasCompiler: rt.hasCompiler,
      yields,
      ticks,
      offloadedBytes: offloaded.length,
      result,
      rtResult,
    };
  } catch (error) {
    window.__RESULT__ = { ok: false, error: String(error && error.stack ? error.stack : error) };
  }
</script>`;

function serve() {
  const server = createServer(async (request, response) => {
    const path = normalize(join(root, decodeURIComponent(new URL(request.url, 'http://x').pathname)));
    if (!path.startsWith(root)) return response.writeHead(403).end();
    if (path === join(root, 'page.html')) {
      return response.writeHead(200, { 'content-type': 'text/html' }).end(PAGE_HTML);
    }
    try {
      const body = await readFile(path);
      response.writeHead(200, { 'content-type': TYPES[extname(path)] ?? 'application/octet-stream' }).end(body);
    } catch {
      response.writeHead(404).end();
    }
  });
  return new Promise((resolve) => server.listen(0, '127.0.0.1', () => resolve(server)));
}

test('the package in Chromium', async (t) => {
  const pw = findPlaywright();
  const useAgentBrowser = pw === null && hasAgentBrowser();
  if (pw === null && !useAgentBrowser) {
    t.skip('neither Playwright nor agent-browser is installed');
    return;
  }

  const server = await serve();
  const url = `http://127.0.0.1:${server.address().port}/page.html`;
  let out;

  try {
    if (pw !== null) {
      const browser = await pw.chromium.launch(
        process.env.PLAYWRIGHT_CHROMIUM ? { executablePath: process.env.PLAYWRIGHT_CHROMIUM } : {},
      );
      try {
        const page = await browser.newPage();
        const errors = [];
        page.on('pageerror', (error) => errors.push(error));
        await page.goto(url);
        await page.waitForFunction(() => window.__RESULT__ !== undefined, { timeout: 30_000 });
        out = await page.evaluate(() => window.__RESULT__);
        assert.deepEqual(errors, []);
      } finally {
        await browser.close();
      }
    } else {
      const session = `tinyscript-js-test-${process.pid}`;
      try {
        await execFileAsync('agent-browser', ['--session', session, 'open', url], { timeout: 30_000 });
        await execFileAsync('agent-browser', ['--session', session, 'wait', '--fn', 'window.__RESULT__ !== undefined'], {
          timeout: 30_000,
        });
        const { stdout } = await execFileAsync(
          'agent-browser',
          ['--session', session, 'eval', 'JSON.stringify(window.__RESULT__)'],
          { encoding: 'utf8', timeout: 15_000 },
        );
        const raw = stdout.trim();
        // agent-browser eval prints the JSON-encoded string literal; parse twice if double-encoded.
        const first = JSON.parse(raw);
        out = typeof first === 'string' ? JSON.parse(first) : first;
      } finally {
        try {
          await execFileAsync('agent-browser', ['--session', session, 'close'], { timeout: 10_000 });
        } catch {
          // Best-effort cleanup.
        }
      }
    }
  } finally {
    server.close();
  }

  assert.equal(out.ok, true, out.error ?? 'browser run failed');
  assert.match(out.version, /^\d+\.\d+\.\d+$/);
  assert.equal(out.hostProtocolVersion, 1);
  assert.equal(out.hasCompiler, true);
  assert.equal(out.rtHasCompiler, false);
  assert.equal(out.yields, 3);
  assert.ok(out.ticks > 0, 'browser timers ticked between fuel slices');
  assert.ok(out.offloadedBytes > 0);
  assert.equal(out.result, (3000 * 2999) / 2 + 42);
  assert.equal(out.rtResult, (10 * 9) / 2 + 5);
});
