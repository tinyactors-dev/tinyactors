// Loading a world: the file checked against its schema, the parts and
// their metadata read, and every <send type> without a far end reported
// before a run.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, readFileSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { loadWorld } from '../src/world.mjs';
import { unconnected } from '../src/surface.mjs';

const SHOP = fileURLToPath(new URL('./worlds/shop/', import.meta.url));
const shopWorld = readFileSync(join(SHOP, 'world.xml'), 'utf8');

// The shop's world file with `edit` applied, beside the shop's charts.
function variant(edit) {
  const dir = mkdtempSync(join(tmpdir(), 'verify-world-'));
  const file = join(dir, 'world.xml');
  writeFileSync(file, edit(shopWorld).replaceAll('src="app/"', `src="${join(SHOP, 'app')}/"`).replaceAll('chart="world/', `chart="${join(SHOP, 'world')}/`));
  return file;
}

test('a world names its parts, links them, and keeps their metadata by prefix', async () => {
  const world = await loadWorld(SHOP);
  assert.equal(world.name, 'shop');
  assert.deepEqual(world.applications.map((a) => [a.name, a.charts, a.actors.map((x) => x.name)]), [['shop', ['order'], ['order']]]);
  assert.deepEqual(world.applications[0].meta, { 'html:title': "The shop's order" });
  assert.deepEqual(world.processors.map((p) => [p.name, p.type, p.chart, p.meta]), [['payments', 'payments', 'payments', { 'v:icon': 'credit-card' }]]);
  assert.deepEqual(world.links.map((l) => [l.id, l.from, l.to, l.type, l.chart, l.condition]), [['shop>payments', 'shop', 'payments', 'payments', 'link', 'up']]);
  assert.deepEqual(world.drivers.map((d) => [d.name, d.count, d.params]), [['customer', 1, { order: 'tinyactors://verify/@order' }]]);
  assert.deepEqual(world.monitors.map((m) => [m.name, m.watches]), [['charged-once', ['payments']]]);
  // every chart's source, its group: the application's, Verify's runtime, the world's
  assert.deepEqual(Object.fromEntries(Object.entries(world.charts).map(([n, c]) => [n, c.group])),
    { order: 'shop', answers: 'verify', chooser: 'verify', episode: 'verify', errors: 'verify', link: 'verify', shadow: 'verify', unanswered: 'verify',
      payments: 'world', customer: 'world', shopper: 'world', 'charged-once': 'world', impatient: 'world', operator: 'world', deployer: 'world' });
  assert.equal(world.system, 'verify');
  assert.match(world.charts.order.source, /<scxml/);
});

test('a world file the schema refuses is reported with its lines, before anything compiles', async () => {
  const file = variant((text) => text.replace('condition="lossy"', '').replace('<link from="shop"', '<link condition="sideways" colour="red" from="shop"'));
  await assert.rejects(loadWorld(file), (error) => {
    assert.match(error.message, /world\.xml:\d+:\d+: .*'sideways'.*cvc-enumeration-valid/);
    assert.match(error.message, /attribute 'colour' is not allowed/);
    return true;
  });
});

test('a link to a part the world does not have is refused', async () => {
  await assert.rejects(loadWorld(variant((text) => text.replace('to="payments"', 'to="bank"'))), /link shop>bank names bank, which is no part of the world/);
});

test('every <send type> without a far end is named, and a link of its type serves it', async () => {
  assert.deepEqual(await unconnected(await loadWorld(SHOP)), []);
  const missing = await unconnected(await loadWorld(variant((text) => text.replace(/<link [^>]*\/>/, ''))));
  // the monitor reports findings through Verify, which needs no link
  assert.deepEqual(missing, [{ part: 'shop', chart: 'order', type: 'payments', events: ['charge'] }]);
  // a link from another part does not serve the shop
  const elsewhere = await unconnected(await loadWorld(variant((text) => text.replace('<link from="shop"', '<link from="customer"'))));
  assert.deepEqual(elsewhere.map((m) => [m.part, m.type]), [['shop', 'payments']]);
});

test('a monitor must name an observation source and the events to receive', async () => {
  const shop = await loadWorld(SHOP);
  assert.deepEqual(shop.monitors[0].subscriptions, [{ from: 'payments', on: 'change', data: 'charges', as: 'charged', events: ['charged'] }]);
  await assert.rejects(loadWorld(variant(text => text.replace('subscribe from="payments"', 'subscribe from="bank"'))), /unknown observation source bank/);
  await assert.rejects(loadWorld(variant(text => text.replace(/<subscribe[^>]*\/>/, ''))), /subscribe/);
});

test('a reader of a kind from one source does not hide an unread occurrence from another', async () => {
  const { readers, tally, seen, missing } = await import('../src/missing.mjs');
  const read = await readers(await loadWorld(SHOP));
  const steps = ['payments', 'customer'].map(source => ({
    type: 'step', chart: 'episode', event: { name: 'observation', data: { source, kind: 'charged' } },
  }));
  const counts = tally(seen(), { steps, actors: new Map() });
  assert.deepEqual(missing({ read }, counts).unread, [{ kind: 'charged', count: 1 }]);
});
