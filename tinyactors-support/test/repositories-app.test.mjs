// The repository browser in Chromium, under a fake host (the issue list's,
// test/app.test.mjs): the repositories as tiles, a repository's branches
// with the four most recently committed first and the rest behind See more,
// a branch's commits, and one pushed while it is shown arriving on top. The
// page's clock is the test's, so a poll comes when the test moves it on.
//
// SUPPORT_SCREENSHOTS=<dir> writes each level, in both themes, at twice the
// pixels.

import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { join } from 'node:path';
import { after, before, describe, it } from 'node:test';
import { stack } from './stack.mjs';
import { REPOSITORIES_APP } from '../lib/app/index.mjs';
import { toolResult } from '../lib/http.mjs';

let chromium = null;
try { ({ chromium } = createRequire(import.meta.url)('playwright')); } catch { /* reported by the skip below */ }

const napi = 'tinyactors-dev/tinyactors-napi';

// The host page: an iframe of the app and the host's side of the protocol.
const HOST = `<!doctype html><html><head><meta name="viewport" content="width=device-width, initial-scale=1"></head><body style="margin:0">
<iframe id="app" style="border:0;width:100%;height:100vh"></iframe>
<script>
  const frame = document.getElementById('app');
  window.calls = []; window.requests = [];
  window.addEventListener('message', async (event) => {
    if (event.source !== frame.contentWindow) return;
    const m = event.data, reply = (result) => frame.contentWindow.postMessage({ jsonrpc: '2.0', id: m.id, result }, '*');
    if (m.method) window.requests.push(m.method);
    if (m.method === 'ui/initialize') return reply({ protocolVersion: '2026-01-26', hostInfo: { name: 'fake-host', version: '1' },
      hostCapabilities: { serverTools: {} }, hostContext: { theme: window.theme, displayMode: 'inline', availableDisplayModes: ['inline', 'fullscreen'],
        ...window.extraContext } });
    if (m.method === 'ui/notifications/initialized') {
      frame.contentWindow.postMessage({ jsonrpc: '2.0', method: 'ui/notifications/tool-input', params: { arguments: window.toolArguments } }, '*');
      const result = await window.callTool(window.toolName, window.toolArguments);
      return frame.contentWindow.postMessage({ jsonrpc: '2.0', method: 'ui/notifications/tool-result', params: result }, '*');
    }
    if (m.method === 'ui/request-display-mode') {
      reply({ mode: m.params.mode });
      return frame.contentWindow.postMessage({ jsonrpc: '2.0', method: 'ui/notifications/host-context-changed', params: { displayMode: m.params.mode } }, '*');
    }
    if (m.method === 'ui/notifications/size-changed') { window.size = m.params; return; }
    if (m.method === 'tools/call') { window.calls.push(m.params); return reply(await window.callTool(m.params.name, m.params.arguments)); }
    if (m.id !== undefined) reply({});
  });
</script></body></html>`;

describe('the repository browser app', { skip: chromium ? false : 'Playwright is not installed here' }, () => {
  let s, browser;
  before(async () => { s = await stack(); browser = await chromium.launch(); });
  after(async () => { await browser?.close(); await s?.support.close(); });

  async function open({ theme = 'light', tool = 'list_repositories', args = {}, width = 960, height = 720, scale = 1, wait = '.tile' } = {}) {
    const page = await browser.newPage({ viewport: { width, height }, deviceScaleFactor: scale, colorScheme: theme });
    await page.clock.install();   // the polls, moved on by hand
    await page.exposeFunction('callTool', async (name, input) => {
      const result = await toolResult(s.gateway, null, name, input);
      await s.idle();
      return result;
    });
    await page.setContent(HOST);
    await page.evaluate(([t, name, input]) => { window.theme = t; window.toolName = name; window.toolArguments = input; window.extraContext = {}; },
      [theme, tool, args]);
    await page.evaluate((html) => { document.getElementById('app').srcdoc = html; }, REPOSITORIES_APP.html);
    const app = page.frameLocator('#app');
    await app.locator(wait).first().waitFor();
    return { page, app };
  }
  const shoot = async (page, name) => {
    if (process.env.SUPPORT_SCREENSHOTS) await page.screenshot({ path: join(process.env.SUPPORT_SCREENSHOTS, `${name}.png`) });
  };
  const names = (app, selector) => app.locator(selector).evaluateAll((tiles) => tiles.map((t) => t.dataset.repo ?? t.dataset.branch));

  it('goes from the repositories to a branch\'s commits, and shows a commit pushed meanwhile arriving on top', async () => {
    for (const theme of ['light', 'dark']) {
      const { page, app } = await open({ theme, scale: 2 });
      const repos = await names(app, '.tile--repo');
      assert.equal(repos[0], napi, 'the most recently pushed first');
      assert.deepEqual([...repos].sort(), ['tinyactors-dev/scxmljs', 'tinyactors-dev/tinyactors', napi]);
      assert.equal(await app.locator('html').getAttribute('data-theme'), theme);
      assert.ok(await page.evaluate(() => window.size?.height > 0), 'the app told the host its size');
      await shoot(page, `repositories-${theme}`);

      await app.locator(`.tile[data-repo="${napi}"]`).click();
      await app.locator('.tile--branch').first().waitFor();
      assert.deepEqual(await names(app, '#recent .tile'), ['feat/ask-timeout', 'fix/restore-clock', 'main', 'docs/capacity'], 'four, the most recent first');
      assert.equal(await app.locator('#recent .tile[data-branch="main"] .badge').textContent(), 'Default');
      assert.equal(await app.locator('#see-more').textContent(), 'See more (2)');
      assert.equal(await app.locator('#rest').count(), 0, 'the rest are behind See more');
      await shoot(page, `branches-${theme}`);
      await app.locator('#see-more').click();
      assert.deepEqual(await names(app, '#rest .tile'), ['chore/pins', 'spike/workers']);
      await shoot(page, `branches-more-${theme}`);

      await app.locator('.tile[data-branch="main"]').click();
      await app.locator('.commit').first().waitFor();
      const before = await app.locator('.commit').evaluateAll((rows) => rows.map((r) => r.dataset.sha));
      assert.equal(await app.locator('.crumb[aria-current="page"]').textContent(), 'main');
      await app.locator('.live[data-state="live"]').waitFor();
      const pushed = `n-${theme}`;
      s.github.commit(1002, pushed, `feat(napi): pushed while the ${theme} view watched`);
      await page.clock.runFor(5000);
      await app.locator(`.commit[data-sha="${pushed}"]`).waitFor();
      const after = await app.locator('.commit').evaluateAll((rows) => rows.map((r) => r.dataset.sha));
      assert.deepEqual(after, [pushed, ...before], 'the new commit on top, the others kept');
      assert.ok(await app.locator(`.commit[data-sha="${pushed}"]`).evaluate((r) => r.classList.contains('arrived')), 'marked as it arrives');
      assert.ok(!(await app.locator(`.commit[data-sha="${before[0]}"]`).evaluate((r) => r.classList.contains('arrived'))), 'the others not');
      const asked = await page.evaluate(() => window.calls.filter((c) => c.name === 'list_commits').map((c) => c.arguments.since ?? null));
      assert.deepEqual(asked, [null, before[0]], 'asked again with since, the newest it had');
      await shoot(page, `commits-${theme}`);

      await page.keyboard.press('Escape');
      await app.locator('#recent').waitFor();
      await page.keyboard.press('Escape');
      await app.locator('.tile--repo').first().waitFor();
      await page.clock.runFor(10_000);
      assert.equal((await page.evaluate(() => window.calls.filter((c) => c.name === 'list_commits').length)), 2, 'no polls once it is left');
      await page.close();
    }
  });

  it('"tail napi" opens the default branch\'s live commits, from the host\'s result, with no call of its own for them', async () => {
    const { page, app } = await open({ tool: 'list_commits', args: { repo: 'napi' }, wait: '.commit' });
    assert.deepEqual(await app.locator('.crumb').allTextContents(), ['Repositories', 'tinyactors-napi', 'main']);
    assert.equal(await app.locator('.live').getAttribute('data-state'), 'live');
    assert.equal(await page.evaluate(() => window.calls.filter((c) => c.name === 'list_commits').length), 0, 'the host\'s result was used');
    s.github.commit(1002, 'tail1', 'feat(napi): tailed');
    await page.clock.runFor(5000);
    await app.locator('.commit[data-sha="tail1"]').waitFor();
    const asked = await page.evaluate(() => window.calls.filter((c) => c.name === 'list_commits').map((c) => c.arguments));
    assert.equal(asked[0].repo, napi, 'asked again by the repository\'s full name');
    assert.equal(asked[0].branch, 'main');
    await page.close();
  });

  it('a row is the subject whole, the start of the body and how long ago; a tap shows the body as Markdown', async () => {
    for (const theme of ['light', 'dark']) {
      const { page, app } = await open({ theme, tool: 'list_commits', args: { repo: napi, branch: 'fix/restore-clock' }, wait: '.commit',
                                        width: 390, height: 760, scale: 2 });
      const row = app.locator('.commit').first();
      assert.equal(await row.locator('.subject').textContent(), 'fix(napi): a restored clock keeps its offset');
      assert.equal(await row.locator('.preview').textContent(),
        'Host.restore read the clock before the offset was set, so the first deadline after a restore came early by the snapshot\'s age.',
        'the first paragraph, as plain text');
      assert.match(await row.locator('.when').textContent(), /^\d+ (min|h|d|mo|y) ago$|^just now$/);
      assert.ok((await row.boundingBox()).height >= 44, 'a finger\'s height at least');
      await shoot(page, `commits-phone-${theme}`);
      await row.click();
      const detail = app.locator('.detail');
      await detail.waitFor();
      assert.equal(await detail.locator('.detail-subject').textContent(), 'fix(napi): a restored clock keeps its offset');
      assert.equal(await detail.locator('.markdown strong').textContent(), 'before');
      assert.deepEqual(await detail.locator('.markdown ul li').allTextContents(), ['set ticks_offset first', 'then advance the clocks']);
      assert.equal(await detail.locator('.markdown li code').textContent(), 'ticks_offset');
      assert.equal(await detail.locator('.markdown a').getAttribute('data-url'), 'https://tinyactors.dev/guides/snapshots/');
      assert.deepEqual(await detail.locator('.trailers dt').allTextContents(), ['Fixes-issue', 'Co-Authored-By'], 'the trailers apart');
      assert.equal(await detail.locator('.markdown').evaluate((m) => m.querySelectorAll('script, img, iframe').length), 0);
      assert.ok(await app.locator('ul.commits').evaluate((l) => l.hidden), 'over the list');
      await shoot(page, `commit-detail-${theme}`);
      await detail.locator('.markdown a').click();
      await page.waitForFunction(() => window.requests.includes('ui/open-link'), null, { timeout: 2000 }); // a link opens through the host
      await page.keyboard.press('Escape');
      await app.locator('ul.commits:not([hidden])').waitFor();
      assert.equal(await app.locator('.detail').count(), 0);
      await page.close();
    }
  });

  it('opens where the tool the host called points: a branch\'s commits, with no call of its own for them', async () => {
    const { page, app } = await open({ tool: 'list_commits', args: { repo: napi, branch: 'fix/restore-clock' }, wait: '.commit' });
    assert.deepEqual(await app.locator('.crumb').allTextContents(), ['Repositories', 'tinyactors-napi', 'fix/restore-clock']);
    assert.equal(await page.evaluate(() => window.calls.filter((c) => c.name === 'list_commits').length), 0, 'the host\'s result was used');
    await app.locator('.crumb', { hasText: 'tinyactors-napi' }).click();
    await app.locator('#recent .tile').first().waitFor();
    await page.close();
  });

  it('says when GitHub did not answer, and asks again when it said', async () => {
    const { page, app } = await open({ tool: 'list_branches', args: { repo: napi } });
    s.github.faults['commits.list'] = 1;
    await app.locator('.tile[data-branch="feat/ask-timeout"]').click();
    await app.locator('.live[data-state="unavailable"]').waitFor();
    assert.match(await app.locator('.error').textContent(), /GitHub did not answer/);
    s.gateway.browse.cache.clear();   // the server's 120 s pass too
    await page.clock.runFor(120_000);
    await app.locator('.commit').first().waitFor();
    assert.equal(await app.locator('.live').getAttribute('data-state'), 'live');
    await page.close();
  });

  it('on a phone: a back button and where you are, a short live state, rows edge to edge, no author anywhere', async () => {
    const now = Date.now();
    const subjects = ['fix(napi): a send to a hibernated actor wakes it before the ack', 'feat(napi): host.now() in milliseconds',
      'docs(napi): the capacity guide at two million actors', 'test(napi): the scale gate samples five times',
      'refactor(napi)!: services take the invocation, not the host', 'chore(napi): pin bun 1.4.2'];
    subjects.forEach((subject, i) => s.github.push(1002, 'feat/phone', `p${i}`,
      `${subject}\n\nWhy: ${'the long explanation of the change, '.repeat(4)}and what it fixes.`,
      new Date(now - (subjects.length - i) * 37 * 60e3).toISOString()));
    for (const theme of ['light', 'dark']) {
      const { page, app } = await open({ theme, tool: 'list_commits', args: { repo: 'napi', branch: 'feat/phone' }, wait: '.commit',
                                        width: 390, height: 760, scale: 2 });
      assert.deepEqual(await app.locator('.crumbs > :visible').allTextContents(), ['feat/phone'], 'where you are, alone');
      assert.equal(await app.locator('.live-short').textContent(), 'Live');
      assert.equal(await app.locator('.commit').count(), subjects.length);
      assert.match(await app.locator('.commit .preview').first().textContent(), /^Why: the long explanation/, 'a body of one "Why:" line is prose');
      const rows = await app.locator('.commits').evaluate((l) => [l.getBoundingClientRect().left, l.getBoundingClientRect().right]);
      assert.deepEqual(rows.map(Math.round), [0, 390], 'edge to edge');
      assert.doesNotMatch(await app.locator('.commits').textContent(), /\bann\b/, 'no author in a row');
      assert.ok(await app.locator('.commits').evaluate((l) => l.scrollWidth <= l.clientWidth), 'nothing wider than the screen');
      await shoot(page, `commits-phone-list-${theme}`);
      await app.locator('.commit').first().click();
      await app.locator('.detail').waitFor();
      assert.equal(await app.locator('.detail-back').isVisible(), false, 'the header\'s back is the one back');
      assert.doesNotMatch(await app.locator('.detail-meta').textContent(), /\bann\b/, 'no author in a commit');
      await app.locator('.back').click();
      await app.locator('ul.commits:not([hidden])').waitFor();
      await app.locator('.back').click();
      await app.locator('#recent .tile').first().waitFor();
      assert.deepEqual(await app.locator('.crumbs > :visible').allTextContents(), ['tinyactors-napi']);
      await page.close();
    }
  });
});
