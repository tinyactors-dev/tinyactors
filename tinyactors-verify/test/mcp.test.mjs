// `verify mcp`: the tool `verify` over stdio answers with the text `verify
// fuzz` prints and the same verdict as structured content.

import { test } from 'node:test';
import assert from 'node:assert/strict';
import { spawn, spawnSync } from 'node:child_process';
import { cpSync, existsSync, mkdtempSync, readFileSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const SHOP = fileURLToPath(new URL('./worlds/shop/', import.meta.url));
const VERIFY = fileURLToPath(new URL('../bin/verify.mjs', import.meta.url));
const env = { ...process.env, NODE_NO_WARNINGS: '1' };

// An MCP client over the server's stdio, one JSON-RPC message a line.
function client(cwd) {
  const child = spawn(process.execPath, [VERIFY, 'mcp'], { cwd, env, stdio: ['pipe', 'pipe', 'inherit'] });
  const waiting = new Map();
  let buffer = '';
  let id = 0;
  child.stdout.on('data', (chunk) => {
    buffer += chunk;
    for (let i; (i = buffer.indexOf('\n')) >= 0; buffer = buffer.slice(i + 1)) {
      const message = JSON.parse(buffer.slice(0, i)); // anything else on stdout breaks the protocol
      waiting.get(message.id)?.(message);
    }
  });
  const send = (message) => child.stdin.write(`${JSON.stringify({ jsonrpc: '2.0', ...message })}\n`);
  const ask = (method, params) => new Promise((resolve) => { waiting.set(++id, resolve); send({ id, method, params }); });
  return { ask, send, close: () => child.stdin.end() };
}

// What varies with the episodes the budget allows.
const steady = (text) => text.replace(/\d+ episodes?/g, 'N episodes').replace(/\(\d+ times?\)/g, '(N times)').trim();

test('the verify tool answers with the text verify fuzz prints, its status, and its kept finding', async () => {
  const dir = mkdtempSync(join(tmpdir(), 'verify-mcp-'));
  cpSync(SHOP, dir, { recursive: true });
  const mcp = client(dir);
  try {
    const init = await mcp.ask('initialize', { protocolVersion: '2025-11-25', capabilities: {}, clientInfo: { name: 'test', version: '0' } });
    assert.equal(init.result.serverInfo.name, 'tinyactors-verify');
    mcp.send({ method: 'notifications/initialized' });
    const { tools } = (await mcp.ask('tools/list', {})).result;
    assert.deepEqual(tools.map((t) => t.name), ['verify']);
    assert.ok(tools[0].outputSchema.required.includes('status'));

    const cli = spawnSync(process.execPath, [VERIFY, 'fuzz', 'lossy.xml', '--seed', '5', '--budget', '1000', '--no-keep'], { cwd: dir, env, encoding: 'utf8' });
    assert.equal(cli.status, 1);
    const { result } = await mcp.ask('tools/call', { name: 'verify', arguments: { world: 'lossy.xml', seed: 5, budget: 1000 } });
    // the tool kept its finding, the command (--no-keep) did not: the text differs by that line
    const text = result.content[0].text;
    assert.match(text, /\n  kept as findings\/shop-lossy\.charged-once\.card\.json: every verify fuzz replays it first/);
    assert.equal(steady(text.replace(/\n  kept as .*/, '')), steady(cli.stderr + cli.stdout));
    assert.equal(result.isError, false);
    const { status, findings, failing } = result.structuredContent;
    assert.equal(status, 1);
    assert.deepEqual(findings.map((f) => [f.promise, f.key, f.message, f.file]),
      [['charged-once', 'card', 'the card was charged 2 times', 'findings/shop-lossy.charged-once.card.json']]);
    assert.deepEqual(failing, []);
    assert.ok(existsSync(join(dir, findings[0].file)));

    // the second call replays it first: still failing, not new
    const again = (await mcp.ask('tools/call', { name: 'verify', arguments: { world: 'lossy.xml', seed: 5, budget: 500 } })).result;
    assert.match(again.content[0].text, /^1 of 1 kept finding still fails:/m);
    assert.deepEqual(again.structuredContent.failing.map((f) => f.promise), ['charged-once']);
    assert.deepEqual(again.structuredContent.findings, []);

    // a send no link serves: the notes the command writes to standard error come first
    writeFileSync(join(dir, 'unlinked.xml'), readFileSync(join(dir, 'world.xml'), 'utf8').replace(/<link [^>]*\/>/, '').replace('name="shop"', 'name="shop-unlinked"'));
    const unlinked = (await mcp.ask('tools/call', { name: 'verify', arguments: { world: 'unlinked.xml', budget: 100, keep: false } })).result;
    assert.match(unlinked.content[0].text, /^verify: no far end: shop: chart order sends type payments \(charge\), which no link serves\n/);
    assert.deepEqual(unlinked.structuredContent.unconnected, ['shop: chart order sends type payments (charge), which no link serves']);

    const missing = (await mcp.ask('tools/call', { name: 'verify', arguments: { world: 'nowhere.xml' } })).result;
    assert.equal(missing.isError, true);
    assert.equal(missing.structuredContent.status, 1);
    assert.match(missing.content[0].text, /nowhere\.xml/);
  } finally {
    mcp.close();
  }
});
