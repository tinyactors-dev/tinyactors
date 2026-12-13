// verify server over HTTP: the protocol's endpoints, the stream, commands
// and their refusals, the UI's packages under /vendor.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { fileURLToPath } from 'node:url';
import { loadWorld } from '../src/world.mjs';
import { serve } from '../src/server.mjs';
import { fuzz, report } from '../src/fuzz.mjs';

const SHOP = fileURLToPath(new URL('./worlds/shop/', import.meta.url));

// The stream's events as they come, read until `until(events)` holds.
async function listen(url) {
  const response = await fetch(`${url}/api/stream`);
  const reader = response.body.pipeThrough(new TextDecoderStream()).getReader();
  const events = [];
  let buffer = '';
  return {
    events,
    async until(holds, ms = 10_000) {
      const end = Date.now() + ms;
      while (!holds(events)) {
        if (Date.now() > end) throw new Error(`the stream did not deliver in time: ${JSON.stringify(events.map((e) => e.type))}`);
        const { value, done } = await reader.read();
        if (done) throw new Error('the stream ended');
        buffer += value;
        let at;
        while ((at = buffer.indexOf('\n\n')) >= 0) {
          const line = buffer.slice(0, at);
          buffer = buffer.slice(at + 2);
          if (line.startsWith('data: ')) events.push(JSON.parse(line.slice(6)));
        }
      }
    },
    close: () => reader.cancel(),
  };
}

const post = async (url, command) => {
  const response = await fetch(`${url}/api/command`, { method: 'POST', body: JSON.stringify(command) });
  return [response.status, await response.json()];
};

test('the protocol: health, world, commands, the stream, a command and a rewind', async () => {
  const server = await serve(await loadWorld(SHOP), { port: 0 });
  try {
    assert.deepEqual(await (await fetch(`${server.url}/api/health`)).json(), { ok: true, world: 'shop' });
    const world = await (await fetch(`${server.url}/api/world`)).json();
    assert.deepEqual(world.links.map((l) => [l.id, l.condition]), [['shop>payments', 'up']]);
    assert.deepEqual(world.actors.map((a) => a.name).sort(),
      ['answers', 'charged-once', 'chooser', 'customer', 'episode', 'errors', 'link:shop>payments', 'order', 'payments', 'unanswered']);
    assert.deepEqual(world.actors.find((a) => a.name === 'link:shop>payments').group, 'shop>payments');
    assert.match(world.charts.order.source, /name="order"/);
    assert.deepEqual(world.clock, { now: 0, running: false, speed: 1 });

    const stream = await listen(server.url);
    await stream.until((events) => events.some((e) => e.type === 'clock'));
    const commands = await (await fetch(`${server.url}/api/commands`)).json();
    const checkout = commands.find((c) => c.name === 'driver.send' && c.args.event === 'checkout');
    assert.deepEqual(Object.keys(checkout).sort(), ['args', 'group', 'icon', 'name', 'target', 'title']);
    assert.deepEqual(await post(server.url, { name: checkout.name, args: checkout.args }), [200, { ok: true }]);
    await stream.until((events) => events.some((e) => e.type === 'step' && e.chart === 'order' && e.event?.name === 'charged'));
    const steps = stream.events.filter((e) => e.type === 'step');
    const charged = steps.find((e) => e.chart === 'order' && e.event?.name === 'charged');
    assert.equal(steps.find((s) => s.id === charged.cause).chart, 'link');

    assert.deepEqual(await post(server.url, { name: 'link.condition', args: { link: 'shop>nowhere', condition: 'down' } }), [400, { ok: false, error: 'no link shop>nowhere' }]);
    const again = (await (await fetch(`${server.url}/api/commands`)).json()).find((c) => c.title === 'Start again');
    assert.deepEqual(again.args, { at: 0, before: 0 });
    assert.deepEqual(await post(server.url, { name: 'rewind', args: again.args }), [200, { ok: true }]);
    await stream.until((events) => events.some((e) => e.type === 'world'));
    const rewound = await (await fetch(`${server.url}/api/world`)).json();
    assert.deepEqual(rewound.actors.find((a) => a.name === 'order').configuration, ['open']);
    stream.close();
  } finally {
    await server.close();
  }
});

test('the UI\'s packages are served from node_modules, and nothing outside them', async () => {
  const server = await serve(await loadWorld(SHOP), { port: 0 });
  try {
    const scxmljs = await fetch(`${server.url}/vendor/@tinyactors/scxmljs/package.json`);
    assert.equal(scxmljs.status, 200);
    assert.equal((await scxmljs.json()).name, '@tinyactors/scxmljs');
    assert.equal((await fetch(`${server.url}/vendor/lucide-static/icons/wifi-off.svg`)).headers.get('content-type'), 'image/svg+xml');
    // a path that climbs out stays in the package: this is scxmljs's own package.json
    assert.equal((await (await fetch(`${server.url}/vendor/@tinyactors/scxmljs/..%2F..%2F..%2Fpackage.json`)).json()).name, '@tinyactors/scxmljs');
    assert.equal((await fetch(`${server.url}/vendor/left-pad/index.js`)).status, 404);
  } finally {
    await server.close();
  }
});

test('fuzz finds the double charge a lossy link causes, with the steps behind it, and none on a healthy link', async () => {
  const lossy = await fuzz(await loadWorld(`${SHOP}lossy.xml`), { budget: 10_000 });
  assert.equal(lossy.finding.promise, 'charged-once');
  const text = report(lossy);
  assert.match(text, /charged-once \(card\): the card was charged 2 times/);
  assert.match(text, /order #\d+ took charge\.timeout/);
  assert.match(text, /payments #\d+ took charge/);
  // the order is paid at 1 s; the episode's first weather change comes at 300 s
  const healthy = await fuzz(await loadWorld(SHOP), { budget: 300 });
  assert.equal(healthy.finding, null);
  assert.ok(healthy.episodes >= 1);
});
