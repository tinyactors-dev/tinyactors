// Serves an installed @tinyactors/tinyscript npm project to Chromium and verifies
// both "@tinyactors/tinyscript" (browser import-map -> wasm/index.mjs) and
// "@tinyactors/tinyscript/wasm" work cleanly in a real browser.
import assert from 'node:assert/strict';
import { createServer } from 'node:http';
import { readFile } from 'node:fs/promises';
import { execFile, execFileSync } from 'node:child_process';
import { createRequire } from 'node:module';
import { extname, join, normalize } from 'node:path';
import { promisify } from 'node:util';

const execFileAsync = promisify(execFile);
const projectDir = process.argv[2];
if (!projectDir) {
  console.error('usage: node tools/smoke-browser.mjs <installed-project-dir>');
  process.exit(1);
}

const pkgDir = join(projectDir, 'node_modules', '@tinyactors', 'tinyscript');
const TYPES = {
  '.mjs': 'text/javascript',
  '.js': 'text/javascript',
  '.wasm': 'application/wasm',
  '.html': 'text/html',
};

function findPlaywright() {
  const require = createRequire(import.meta.url);
  const paths = [projectDir];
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
<title>tinyscript installed browser smoke</title>
<script type="importmap">
{
  "imports": {
    "@tinyactors/tinyscript": "/pkg/wasm/index.mjs",
    "@tinyactors/tinyscript/wasm": "/pkg/wasm/index.mjs"
  }
}
</script>
<script type="module">
  import { load, loadRuntime } from '@tinyactors/tinyscript';
  import { load as loadWASM } from '@tinyactors/tinyscript/wasm';
  try {
    const ts = await load();
    const ts2 = await loadWASM();
    const program = ts.compile('export function add(a: number, b: number): number { return a + b; }', { typescript: true });
    const engine = ts.openEngine();
    const session = engine.openSession(program);
    session.call('add', [19, 23]);
    const step = session.run(100_000);
    const value = session.readResult();
    const snap = session.offload();
    session.close();
    const restored = engine.reload(program, snap);
    const reloadedValue = restored.readResult();
    const bytes = program.image;
    restored.close();
    engine.close();
    program.close();

    const rt = await loadRuntime();
    const rtProg = rt.loadImage(bytes);
    const rtEng = rt.openEngine();
    const rtSes = rtEng.openSession(rtProg);
    rtSes.call('add', [3, 4]);
    rtSes.run(100_000);
    const rtValue = rtSes.readResult();
    rtSes.close();
    rtEng.close();
    rtProg.close();

    window.__SMOKE__ = {
      ok: true,
      backend: ts.backend,
      backend2: ts2.backend,
      status: step.status,
      value,
      reloadedValue,
      rtValue,
    };
  } catch (error) {
    window.__SMOKE__ = { ok: false, error: String(error?.stack ?? error) };
  }
</script>`;

const pw = findPlaywright();
const useAgentBrowser = pw === null && hasAgentBrowser();
if (pw === null && !useAgentBrowser) {
  console.log('smoke-browser: skipped (neither Playwright nor agent-browser installed)');
  process.exit(0);
}

const server = createServer(async (request, response) => {
  const pathname = decodeURIComponent(new URL(request.url, 'http://x').pathname);
  if (pathname === '/page.html') {
    return response.writeHead(200, { 'content-type': 'text/html' }).end(PAGE_HTML);
  }
  if (!pathname.startsWith('/pkg/')) return response.writeHead(404).end();
  const filePath = normalize(join(pkgDir, pathname.slice('/pkg/'.length)));
  if (!filePath.startsWith(pkgDir)) return response.writeHead(403).end();
  try {
    const body = await readFile(filePath);
    response.writeHead(200, { 'content-type': TYPES[extname(filePath)] ?? 'application/octet-stream' }).end(body);
  } catch {
    response.writeHead(404).end();
  }
});

await new Promise((resolve) => server.listen(0, '127.0.0.1', resolve));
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
      await page.waitForFunction(() => window.__SMOKE__ !== undefined, { timeout: 30_000 });
      out = await page.evaluate(() => window.__SMOKE__);
      assert.deepEqual(errors, []);
    } finally {
      await browser.close();
    }
  } else {
    const session = `tinyscript-smoke-${process.pid}`;
    try {
      await execFileAsync('agent-browser', ['--session', session, 'open', url], { timeout: 30_000 });
      await execFileAsync('agent-browser', ['--session', session, 'wait', '--fn', 'window.__SMOKE__ !== undefined'], {
        timeout: 30_000,
      });
      const { stdout } = await execFileAsync(
        'agent-browser',
        ['--session', session, 'eval', 'JSON.stringify(window.__SMOKE__)'],
        { encoding: 'utf8', timeout: 15_000 },
      );
      const first = JSON.parse(stdout.trim());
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

assert.equal(out.ok, true, out.error ?? 'browser smoke failed');
assert.equal(out.backend, 'wasm');
assert.equal(out.backend2, 'wasm');
assert.equal(out.status, 'done');
assert.equal(out.value, 42);
assert.equal(out.reloadedValue, 42);
assert.equal(out.rtValue, 7);
console.log('smoke-browser: ok (Chromium installed tarball via import map)');
