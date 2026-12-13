// verify watch: a live host's OTLP traces, posted to /v1/traces, become the
// stream's steps and the boundary monitors' observations, and a request the
// live system never answers is a finding.

import { test } from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { compileCharts, Host } from '@tinyactors/node';
import { loadWorld } from '../src/world.mjs';
import { serve } from '../src/server.mjs';

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

// A live order service: an order asks payments to charge (a send of type
// payments, with an id) and refunds on its own (without one); payments
// answers a charge of 4200 and swallows a charge of 9900.
const ORDER = `<?xml version="1.0" encoding="UTF-8"?>
<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0" datamodel="ecmascript" name="order" initial="open">
  <datamodel><data id="amount" expr="4200"/></datamodel>
  <state id="open">
    <transition event="checkout" target="charging"/>
  </state>
  <state id="charging">
    <onentry>
      <send type="payments" event="charge" id="charge"><param name="amount" expr="amount"/></send>
      <send type="payments" event="note"><param name="amount" expr="amount"/></send>
    </onentry>
    <transition event="charged" target="paid"/>
  </state>
  <state id="paid"/>
</scxml>`;

function world() {
  const dir = mkdtempSync(join(tmpdir(), 'verify-watch-'));
  writeFileSync(join(dir, 'order.scxml'), ORDER);
  writeFileSync(join(dir, 'world.xml'), `<?xml version="1.0" encoding="UTF-8"?>
<world xmlns="https://tinyactors.dev/ns/verify" name="orders" system="verify">
  <application name="shop" system="shop" src="order.scxml"/>
</world>`);
  return loadWorld(dir);
}

// The live host: its traces posted to `url` as its telemetry handler makes them.
function live(url) {
  const compiled = compileCharts([{ name: 'order.scxml', text: ORDER }]);
  const posts = [];
  const host = new Host(compiled, {
    system: 'shop',
    config: { telemetry: { flushInterval: 1 } },
    telemetry: (signal, bytes) => { if (signal === 'traces') posts.push(fetch(url, { method: 'POST', headers: { 'content-type': 'application/x-protobuf' }, body: bytes })); },
    ioProcessors: {
      payments: { receive: (send) => {
        if (send.event === 'note') send.answer('noted');
        else if (send.data.amount === 4200) send.answer('charged', { charge: 'ch1' });
        // 9900: never answered
      } },
    },
  });
  compiled.close();
  return { host, posts };
}

async function listen(url) {
  const response = await fetch(`${url}/api/stream`);
  const reader = response.body.pipeThrough(new TextDecoderStream()).getReader();
  const events = [];
  (async () => {
    let buffer = '';
    for (;;) {
      const { value, done } = await reader.read();
      if (done) return;
      buffer += value;
      for (let at; (at = buffer.indexOf('\n\n')) >= 0; buffer = buffer.slice(at + 2)) {
        const line = buffer.slice(0, at);
        if (line.startsWith('data: ')) events.push(JSON.parse(line.slice(6)));
      }
    }
  })().catch(() => {});
  return { events, close: () => reader.cancel() };
}

async function until(holds, what, ms = 15_000) {
  for (const end = Date.now() + ms; !holds(); await sleep(25)) if (Date.now() > end) throw new Error(`waited for ${what}`);
}

test('a live host\'s traces are steps and observations: each request answered by its own answer, an unanswered one a finding', async () => {
  // patience is an hour: the watch's clock runs 10,000 times as fast as real time
  const server = await serve(await world(), { port: 0, watch: true, speed: 10_000 });
  const stream = await listen(server.url);
  const { host, posts } = live(`${server.url}/v1/traces`);
  try {
    const health = await (await fetch(`${server.url}/api/health`)).json();
    assert.equal(health.watching, true);
    assert.deepEqual(await (await fetch(`${server.url}/api/commands`)).json(), [], 'a live system takes no commands');

    await host.traceConfigure({ detail: 'full', values: true });
    const paid = host.spawn('order', { name: 'paid' });
    const stuck = host.spawn('order', { name: 'stuck', params: { amount: 9900 } });
    await host.idle();
    await sleep(300); // the live host waits; Verify's clock runs on (3,000 s at this speed)
    paid.send('checkout');
    stuck.send('checkout');
    await host.idle();
    await host.traceEnd();
    await host.idle();
    await Promise.all(posts);

    const steps = () => stream.events.filter((e) => e.type === 'step' && e.chart === 'order');
    await until(() => steps().some((s) => s.event?.name === 'charged'), 'the paid order\'s charged step');
    const actors = Object.fromEntries((await (await fetch(`${server.url}/api/world`)).json()).actors.filter((a) => a.name).map((a) => [a.name, a.id]));
    assert.match(actors.paid, /^shop\/\d+$/);
    const charged = steps().find((s) => s.event?.name === 'charged');
    assert.equal(charged.actor, actors.paid);
    const checkout = steps().find((s) => s.actor === actors.paid && s.event?.name === 'checkout');
    assert.equal(charged.cause, checkout.id, 'the answer\'s step is caused by the step that sent the charge');
    assert.deepEqual(charged.entered, ['paid']);
    // a live step is at its own time, from its span: the first span watched
    // (the boot's) is the start, so the checkout is about 300 ms later and
    // the answer within a moment of it, while Verify's clock ran 3,000 s on
    const boot = stream.events.find((e) => e.type === 'step' && e.chart === 'order');
    assert.ok(checkout.at - boot.at >= 250 && checkout.at - boot.at < 5000, `the checkout ${checkout.at - boot.at} ms after the boot`);
    assert.ok(charged.at - checkout.at < 1000, `the answer ${charged.at - checkout.at} ms after the checkout`);

    const observed = (kind) => stream.events.filter((e) => e.type === 'observation' && e.kind === kind).map((e) => [e.data.actor, e.data.request, e.data.answer]);
    await until(() => observed('answered').length === 3, 'three answers');
    assert.deepEqual(observed('forwarded').sort(), [[actors.paid, 'charge', undefined], [actors.paid, 'note', undefined], [actors.stuck, 'charge', undefined], [actors.stuck, 'note', undefined]].sort());
    assert.deepEqual(observed('answered').sort(), [[actors.paid, 'charge', 'charged'], [actors.paid, 'note', 'noted'], [actors.stuck, 'note', 'noted']].sort(),
      'each answer closes its own request: the stuck order\'s note, not its charge');

    await until(() => stream.events.some((e) => e.type === 'finding'), 'the unanswered charge\'s finding', 20_000);
    const finding = stream.events.find((e) => e.type === 'finding');
    assert.equal(finding.promise, 'answered');
    assert.match(finding.message, /^payments: charge was taken by the far end and never answered/);
    assert.equal(stream.events.filter((e) => e.type === 'finding').length, 1, 'only the stuck charge');
  } finally {
    host.close();
    stream.close();
    await server.close();
  }
});
