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
import { Watch } from '../src/watch.mjs';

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

// Two live systems post to one watch, each named by its resource's
// `service.name`: the shop's payments processor passes a charge to the
// payments system with the send's trace context, and answers both of an
// order's asks, which share one id. An observer turns the payer's steps
// into observations, and the world's link is drawn, its asks on it.
const BILLING = `<?xml version="1.0" encoding="UTF-8"?>
<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0" datamodel="ecmascript" name="billing" initial="open">
  <state id="open">
    <transition event="checkout" target="charging"/>
  </state>
  <state id="charging">
    <onentry>
      <send type="payments" event="charge" id="pay"/>
      <send type="payments" event="hold" id="pay"/>
      <send type="notices" event="charging"/>
    </onentry>
    <transition event="charged"/>
    <transition event="held"/>
  </state>
</scxml>`;
const PAYER = `<?xml version="1.0" encoding="UTF-8"?>
<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0" datamodel="ecmascript" name="payer" initial="idle">
  <state id="idle"><transition event="charge" target="billed"/></state>
  <state id="billed"/>
</scxml>`;
const OBSERVER = `<?xml version="1.0" encoding="UTF-8"?>
<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0" datamodel="ecmascript" name="billing-observer" initial="watching">
  <datamodel><data id="episode" expr="null"/><data id="observationSource" expr="null"/></datamodel>
  <state id="watching">
    <transition event="live.step" cond="_event.data.chart === 'payer' &amp;&amp; _event.data.event === 'charge'">
      <send targetexpr="episode" event="observation"><content expr="({ source: observationSource, kind: 'billed', key: _event.data.actor, system: _event.data.system })"/></send>
    </transition>
  </state>
</scxml>`;

test('several live systems in one watch: a send between them is one cause, an observer\'s observation is caused by the live step, and asks sharing an id are each answered', async () => {
  const dir = mkdtempSync(join(tmpdir(), 'verify-watch-'));
  writeFileSync(join(dir, 'billing.scxml'), BILLING);
  writeFileSync(join(dir, 'payer.scxml'), PAYER);
  writeFileSync(join(dir, 'observer.scxml'), OBSERVER);
  writeFileSync(join(dir, 'monitor.scxml'), `<scxml xmlns="http://www.w3.org/2005/07/scxml" version="1.0" datamodel="ecmascript" name="billing-monitor">
    <state id="waiting"><transition event="billed" target="reported"/></state>
    <state id="reported"/>
  </scxml>`);
  writeFileSync(join(dir, 'world.xml'), `<?xml version="1.0" encoding="UTF-8"?>
<world xmlns="https://tinyactors.dev/ns/verify" name="billing" system="verify">
  <application name="shop" system="shop" src="billing.scxml"/>
  <application name="payments" system="payments" src="payer.scxml"/>
  <link id="card" from="shop" to="payments" type="payments"/>
  <link id="screen" from="shop" to="payments" type="notices" notifications="true"/>
  <observer name="billing" chart="observer.scxml"/>
  <monitor name="billing-monitor" chart="monitor.scxml">
    <subscribe from="billing" events="billed"/>
  </monitor>
</world>`);
  const server = await serve(await loadWorld(dir), { port: 0, watch: true, speed: 10_000 });
  const stream = await listen(server.url);
  const posts = [];
  const held = []; // the shop's requests, while `hold`
  let hold = false;
  const post = (bytes) => posts.push(fetch(`${server.url}/v1/traces`, { method: 'POST', body: bytes }));
  const telemetry = (system) => ({
    config: { telemetry: { flushInterval: 1, resource: { 'service.name': system } } },
    telemetry: (signal, bytes) => { if (signal === 'traces') { if (hold && system === 'shop') held.push(bytes); else post(bytes); } },
  });
  const payerCharts = compileCharts([{ name: 'payer.scxml', text: PAYER }]);
  const payments = new Host(payerCharts, { system: 'payments', ...telemetry('payments') });
  payerCharts.close();
  const shopCharts = compileCharts([{ name: 'billing.scxml', text: BILLING }]);
  let payer;
  const shop = new Host(shopCharts, {
    system: 'shop', ...telemetry('shop'),
    ioProcessors: { notices: { receive: () => {} }, payments: { receive: (send) => {
      if (send.event === 'charge') {
        payments.send(payer, 'charge', {}, { traceparent: send.traceparent });
        send.answer('charged');
      } else send.answer('held');
    } } },
  });
  shopCharts.close();
  try {
    await payments.traceConfigure({ detail: 'full', values: true });
    await shop.traceConfigure({ detail: 'full', values: true });
    payer = payments.spawn('payer', { name: 'payer' });
    const order = shop.spawn('billing', { name: 'order' });
    await Promise.all([payments.idle(), shop.idle()]);
    await Promise.all(posts);
    // the payer's spans first: its step's own microstep has the id of the
    // order's microstep that caused it (same session and macrostep numbers,
    // same trace), so the step must wait for its cause, not take itself
    hold = true;
    order.send('checkout');
    await shop.idle(); await shop.traceEnd(); await shop.idle();
    await payments.idle(); await payments.traceEnd(); await payments.idle();
    await Promise.all(posts);
    hold = false;
    for (const bytes of held) post(bytes);
    for (let i = 0; i < 2; i++) for (const host of [shop, payments]) { await host.idle(); await host.traceEnd(); await host.idle(); }
    await Promise.all(posts);

    const step = (chart, event) => stream.events.find((e) => e.type === 'step' && e.chart === chart && e.event?.name === event);
    await until(() => stream.events.some((e) => e.type === 'observation' && e.kind === 'billed'), 'the observer\'s billed observation');
    const described = await (await fetch(`${server.url}/api/world`)).json();
    const actors = Object.fromEntries(described.actors.filter((a) => a.name).map((a) => [a.name, a.id]));
    assert.match(actors.order, /^shop\/\d+$/);
    assert.deepEqual(described.links.map((l) => [l.id, l.from, l.to, l.type, l.actor]), [['card', 'shop', 'payments', 'payments', null], ['screen', 'shop', 'payments', 'notices', null]], 'the world\'s link drawn, with no actor: the live systems connect on their own');
    assert.ok(!described.actors.some((a) => a.chart === 'link'), 'no link chart runs');
    assert.match(actors.payer, /^payments\/\d+$/, 'each live system\'s actors under its own name');
    const checkout = step('billing', 'checkout');
    const charge = step('payer', 'charge');
    assert.equal(charge.actor, actors.payer);
    assert.equal(charge.cause, checkout.id, 'the payer\'s step is caused by the order\'s step in the other system');

    const billed = stream.events.find((e) => e.type === 'observation' && e.kind === 'billed');
    assert.deepEqual(billed.data, { system: 'payments' });
    assert.equal(billed.key, actors.payer);
    await until(() => step('billing-monitor', 'billed'), 'the live observer’s native event');
    assert.deepEqual(step('billing-monitor', 'billed').entered, ['reported']);
    const observing = stream.events.find((e) => e.type === 'step' && e.id === billed.cause);
    assert.equal(observing.chart, 'billing-observer');
    assert.equal(observing.cause, charge.id, 'the observer\'s step is caused by the live step it read');

    const answered = () => stream.events.filter((e) => e.type === 'observation' && e.kind === 'answered').map((e) => [e.data.request, e.data.answer]);
    await until(() => answered().length === 2, 'both answers');
    assert.deepEqual(answered().sort(), [['charge', 'charged'], ['hold', 'held']]);
    assert.deepEqual([...new Set(stream.events.filter((e) => e.type === 'observation' && e.kind === 'answered').map((e) => e.data.link))], ['card'], 'each ask on the world\'s link');
    assert.deepEqual(stream.events.filter((e) => e.type === 'observation' && e.kind === 'forwarded' && e.data.link === 'screen').map((e) => e.data.notification), [true], 'the notice on its link, a notification');
    await sleep(1000); // ten thousand seconds on Verify's clock: past the boundary monitors' patience
    assert.deepEqual(stream.events.filter((e) => e.type === 'finding').map((e) => e.message), [], 'no ask left open: two asks of one id are both answered, and the notice is waited on by nobody');
  } finally {
    shop.close();
    payments.close();
    stream.close();
    await server.close();
  }
});

test('scxml.send.type identifies I/O processor sends without image disassembly, even with targets or unknown charts', async () => {
  const watch = await Watch.start(await world(), { speed: 1 });
  const events = [];
  watch.simulation.on('event', (event) => events.push(event));
  const trace = '00000000000000000000000000000001';
  try {
    // A chart not in world.applications (so watch.typed has no entry for it):
    // one typed send with a target and sendid, one typed send without sendid,
    // and one SCXML send (no scxml.send.type) to self.
    await watch.simulation.exclusive(async () => {
      watch.simulation.trace.ingest([
        {
          trace, span: '0000000000000001', parent: '', start: '1000000000', host: 'live', generation: 'live:shop',
          attributes: {
            'tinyactors.span.kind': 'macrostep',
            'scxml.session_id': 'shop/7',
            'tinyactors.chart.name': 'checkout',
            'scxml.macrostep': 1,
            'scxml.event.name': 'submit',
            'scxml.state': ['charging'],
          },
          events: [],
        },
        {
          trace, span: '0000000000000002', parent: '0000000000000001', start: '1000000100', host: 'live', generation: 'live:shop',
          attributes: {
            'tinyactors.span.kind': 'microstep',
            'scxml.session_id': 'shop/7',
            'scxml.macrostep': 1,
            'scxml.microstep': 1,
          },
          events: [
            { name: 'scxml.sent', attributes: { 'scxml.event.name': 'charge', 'scxml.send.type': 'payments', 'scxml.send.target': 'charges', 'scxml.event.sendid': 'pay-1' } },
            { name: 'scxml.sent', attributes: { 'scxml.event.name': 'audit', 'scxml.send.type': 'ledger' } },
            { name: 'scxml.sent', attributes: { 'scxml.event.name': 'local.ping' } },
          ],
        },
        {
          trace, span: '0000000000000003', parent: '0000000000000002', start: '1000500000', host: 'live', generation: 'live:shop',
          attributes: {
            'tinyactors.span.kind': 'macrostep',
            'scxml.session_id': 'shop/7',
            'tinyactors.chart.name': 'checkout',
            'scxml.macrostep': 2,
            'scxml.event.name': 'charged',
            'scxml.event.sendid': 'pay-1',
            'scxml.state': ['paid'],
          },
          events: [],
        },
      ], 0);
      await watch.simulation.settle();
    });

    const steps = events.filter((e) => e.type === 'step' && e.chart === 'checkout');
    assert.equal(steps.length, 2);
    const [submit, charged] = steps;
    assert.deepEqual(submit.sends, [
      { id: '0000000000000002.0', event: 'charge', sendid: 'pay-1', type: 'payments' },
      { id: '0000000000000002.1', event: 'audit', type: 'ledger' },
      { id: '0000000000000002.2', event: 'local.ping', target: 'shop/7' },
    ]);
    assert.equal(charged.message, '0000000000000002.0', 'answer links back to the typed send by sendid');

    const observed = (kind) => events.filter((e) => e.type === 'observation' && e.kind === kind).map((e) => [e.data.type, e.data.request, e.data.answer]);
    assert.deepEqual(observed('forwarded'), [['payments', 'charge', undefined], ['ledger', 'audit', undefined]]);
    assert.deepEqual(observed('answered'), [['payments', 'charge', 'charged']]);
  } finally {
    watch.close();
  }
});

test('the authenticated Support peer can answer a live actor inspection through the server', async () => {
  const model = await world();
  model.applications[0].system = 'support';
  const server = await serve(model, {port:0, paused:true, liveWorld:model, trustedPeer:'ta-mcp'});
  const headers = {'X-Exedev-Source-Vm':'ta-mcp'};
  const queue = server.url + '/live/snapshots';
  const snapshot = server.url + '/live/api/snapshot?actor=';
  try {
    assert.equal((await fetch(queue)).status,404);
    assert.equal((await fetch(snapshot + 'support/1')).status,404);
    const image = compileCharts([{name:'order.scxml',text:ORDER}]);
    const batches = [];
    const source = new Host(image,{system:'support',config:{telemetry:{flushInterval:1, resource:{'service.name':'support'}}},
      telemetry:(signal,bytes)=>{if(signal==='traces')batches.push(fetch(server.url+'/live/v1/traces',{method:'POST',headers,body:bytes}));}});
    image.close();
    try {
      await source.traceConfigure({detail:'full',values:true});
      source.spawn('order',{name:'active'});
      await source.idle();
      await source.traceEnd();
      await Promise.all(batches);
      const state = await (await fetch(server.url+'/live/api/world')).json();
      const actor = state.actors.find(a=>a.id.startsWith('support/'));
      assert.ok(actor);
      const reading = fetch(snapshot+encodeURIComponent(actor.id));
      const { requests } = await (await fetch(queue,{headers})).json();
      assert.equal(requests[0].actor,actor.id);
      const result = await fetch(queue,{method:'POST',headers,body:JSON.stringify({...requests[0],variables:{orders:1}})});
      assert.equal((await result.json()).accepted,true);
      assert.equal((await (await reading).json()).variables.orders,1);
    } finally { source.close(); }
  } finally { await server.close(); }
});
