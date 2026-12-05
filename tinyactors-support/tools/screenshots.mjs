// Screenshots of the repository browser, taken with agent-browser
// (vercel-labs/agent-browser, a devDependency): the app as a host shows it,
// each level in both themes, on a phone and on a desktop. Its behaviour is
// tested in node (test/repositories-machine.test.mjs); this is for looking.
//
//   node tools/screenshots.mjs [--out build/screenshots]
//
// The server is the tests' (test/stack.mjs: the stand-in GitHub), served on
// 127.0.0.1 with a host page: an iframe of lib/app/repositories.html and the
// host's side of the protocol, its tools/call a POST to /call. agent-browser
// drives it in a session of its own, with its own browser (`npx agent-browser
// install` once) or the one AGENT_BROWSER_EXECUTABLE_PATH names.
import { execFile } from 'node:child_process';
import { mkdirSync } from 'node:fs';
import { createServer } from 'node:http';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { promisify } from 'node:util';
import { REPOSITORIES_APP } from '../lib/app/index.mjs';
import { toolResult } from '../lib/http.mjs';
import { stack } from '../test/stack.mjs';

const root = fileURLToPath(new URL('..', import.meta.url));
const at = process.argv.indexOf('--out');
const out = resolve(root, at > 0 ? process.argv[at + 1] : 'build/screenshots');
mkdirSync(out, { recursive: true });

const napi = 'tinyactors-dev/tinyactors-napi';

// The host: what a host does for an app, enough to show it.
const HOST = `<!doctype html><html><head><meta name="viewport" content="width=device-width, initial-scale=1"></head><body style="margin:0">
<iframe id="app" style="border:0;width:100%;height:100vh"></iframe>
<script>
  const query = new URLSearchParams(location.search);
  const theme = query.get('theme'), tool = query.get('tool'), args = JSON.parse(query.get('args') || '{}');
  const frame = document.getElementById('app');
  window.app = () => frame.contentDocument;
  const callTool = (name, input) => fetch('/call', { method: 'POST', body: JSON.stringify({ name, arguments: input }) }).then((r) => r.json());
  const post = (message) => frame.contentWindow.postMessage({ jsonrpc: '2.0', ...message }, '*');
  window.addEventListener('message', async (event) => {
    if (event.source !== frame.contentWindow) return;
    const m = event.data;
    if (m.method === 'ui/initialize') return post({ id: m.id, result: { protocolVersion: '2026-01-26', hostInfo: { name: 'screenshots', version: '1' },
      hostCapabilities: { serverTools: {} }, hostContext: { theme, displayMode: 'inline', availableDisplayModes: ['inline'] } } });
    if (m.method === 'ui/notifications/initialized') {
      post({ method: 'ui/notifications/tool-input', params: { arguments: args } });
      return post({ method: 'ui/notifications/tool-result', params: await callTool(tool, args) });
    }
    if (m.method === 'tools/call') return post({ id: m.id, result: await callTool(m.params.name, m.params.arguments) });
    if (m.id !== undefined) post({ id: m.id, result: {} });
  });
  fetch('/app').then((r) => r.text()).then((html) => { frame.srcdoc = html; });
</script></body></html>`;

const s = await stack();
// a branch with a day's work, for the list
const subjects = ['fix(napi): a send to a hibernated actor wakes it before the ack', 'feat(napi): `host.now()` in milliseconds',
  'docs(napi): the capacity guide at two million actors', 'test(napi): the scale gate samples five times',
  'refactor(napi)!: services take the invocation, not the host', 'chore(napi): pin bun 1.4.2'];
// the newest says what GitHub's Markdown can: a task list, a table, strikethrough, a footnote, a fence
const GFM = `Bun 1.4.2 fixes the \`node:sqlite\` close that hung the stress gate.[^1]

- [x] \`mise.toml\` and the release images
- [x] the smoke tests under bun
- [ ] the website's examples, next week

| gate | before | after |
| --- | ---: | ---: |
| stress | ~~hung~~ | 41 s |
| snapshot | 63 s | 58 s |

\`\`\`sh
mise run stress -- --actors 200000
\`\`\`

[^1]: https://github.com/oven-sh/bun/issues/18546

Fixes-issue: tinyactors:tinyactors-napi:12`;
subjects.forEach((subject, i) => s.github.push(1002, 'feat/today', `t${i}`,
  `${subject}\n\n${i === subjects.length - 1 ? GFM
    : 'The scale gate showed it at 400,000 actors: each sample took **twice** as long as the one before, so the run was cut.\n\n- measured on ta-bench\n- five samples'}`,
  new Date(Date.now() - (subjects.length - i) * 41 * 60e3).toISOString()));

const server = createServer(async (request, response) => {
  if (request.url === '/call') {
    let body = '';
    for await (const chunk of request) body += chunk;
    const { name, arguments: input } = JSON.parse(body);
    const result = await toolResult(s.gateway, null, name, input);
    await s.idle();
    response.writeHead(200, { 'content-type': 'application/json' }).end(JSON.stringify(result));
  } else if (request.url === '/app') response.writeHead(200, { 'content-type': 'text/html' }).end(REPOSITORIES_APP.html);
  else response.writeHead(200, { 'content-type': 'text/html' }).end(HOST);
});
await new Promise((done) => server.listen(0, '127.0.0.1', done));
const base = `http://127.0.0.1:${server.address().port}/`;

// asynchronous: the page agent-browser waits for is served by this process
const run = promisify(execFile);
const browser = async (...args) => (await run(join(root, 'node_modules/.bin/agent-browser'), ['--session', 'tinyactors-support-screenshots', ...args],
  { encoding: 'utf8', timeout: 60_000 })).stdout.trim();
const inApp = (script) => `(() => { const d = window.app && window.app(); return !!d && (${script}); })()`;
const wait = (script) => browser('wait', '--fn', inApp(script));
const click = (selector) => browser('eval', inApp(`(d.querySelector(${JSON.stringify(selector)}).click(), true)`));

const SIZES = { phone: [390, 760], desktop: [960, 720] };
const shots = [];
try {
  for (const [size, [width, height]] of Object.entries(SIZES)) {
    for (const theme of ['light', 'dark']) {
      await browser('set', 'viewport', String(width), String(height), '2');
      await browser('set', 'media', theme);
      const open = (tool, args) => browser('open', `${base}?theme=${theme}&tool=${tool}&args=${encodeURIComponent(JSON.stringify(args))}`);
      const shoot = async (name) => { const file = join(out, `${name}-${size}-${theme}.png`); await browser('wait', '400'); await browser('screenshot', file); shots.push(file); };

      await open('list_repositories', {});
      await wait('d.querySelector(".tile--repo")');
      await shoot('repositories');
      await click('.tile--repo');
      await wait('d.querySelector(".tile--branch")');
      await click('#see-more');
      await wait('d.querySelector("#rest .tile")');
      await shoot('branches');

      await open('list_commits', { repo: 'napi', branch: 'feat/today' });
      await wait('d.querySelectorAll(".commit").length === 6');
      await shoot('commits');

      await click('.commit');
      await wait('d.querySelector(".detail .markdown")');
      await shoot('commit');
    }
  }
} finally {
  try { await browser('close'); } catch { /* the session is gone already */ }
  server.close();
  await s.support.close();
}
for (const file of shots) console.log(file);
