// verify server over HTTP: the protocol's endpoints, the stream, commands
// and their refusals, the UI's packages under /vendor.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { fileURLToPath } from 'node:url';
import { loadWorld } from '../src/world.mjs';
import { serve } from '../src/server.mjs';

const SHOP = fileURLToPath(new URL('./worlds/shop/', import.meta.url));

// The stream's events as they come, read until `until(events)` holds.
async function listen(url, query = '') {
  const response = await fetch(`${url}/api/stream${query}`);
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

test('a simulation starts running at its speed, with nobody pressing anything; paused only when asked', async () => {
  const server = await serve(await loadWorld(SHOP), { port: 0, speed: 10 });
  try {
    const before = (await (await fetch(`${server.url}/api/world`)).json()).clock;
    assert.equal(before.running, true);
    assert.equal(before.speed, 10);
    await new Promise((resolve) => setTimeout(resolve, 300));
    assert.ok((await (await fetch(`${server.url}/api/world`)).json()).clock.now >= before.now + 1000, 'simulated time moves on its own, ten times as fast');
  } finally { await server.close(); }
});

test('the protocol: health, world, commands, the stream, a command and a rewind', async () => {
  const server = await serve(await loadWorld(SHOP), { port: 0, paused: true });
  try {
    assert.deepEqual(await (await fetch(`${server.url}/api/health`)).json(), { ok: true, world: 'shop' });
    const world = await (await fetch(`${server.url}/api/world`)).json();
    assert.deepEqual(world.links.map((l) => [l.id, l.condition]), [['shop>payments', 'up']]);
    assert.deepEqual(world.actors.map((a) => a.name).sort(),
      ['answers', 'charged-once', 'chooser', 'customer', 'episode', 'errors', 'link:shop>payments', 'order', 'payments', 'unanswered']);
    assert.deepEqual(world.actors.find((a) => a.name === 'link:shop>payments').group, 'shop>payments');
    // a chart by its hash, for good: the world names it, the source comes once
    assert.equal(world.charts.order.source, undefined);
    const chart = await fetch(`${server.url}/api/charts/${world.charts.order.hash}`);
    assert.equal(chart.headers.get('cache-control'), 'public, max-age=31536000, immutable');
    const { name, source } = await chart.json();
    assert.equal(name, 'order');
    assert.match(source, /name="order"/);
    assert.equal(world.charts.payments.hash === world.charts.order.hash, false);
    assert.equal((await fetch(`${server.url}/api/charts/${'0'.repeat(64)}`)).status, 404);
    assert.deepEqual(world.clock, { now: 0, running: false, speed: 1 });

    const stream = await listen(server.url);
    await stream.until((events) => events.some((e) => e.type === 'clock'));
    const commands = await (await fetch(`${server.url}/api/commands`)).json();
    const checkout = commands.find((c) => c.name === 'driver.send' && c.args.event === 'checkout');
    assert.deepEqual(Object.keys(checkout).sort(), ['args', 'group', 'icon', 'name', 'schema', 'target', 'title']);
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
  const server = await serve(await loadWorld(SHOP), { port: 0, paused: true });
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

test("a finding carries its path: the steps it depends on, the link's lost answer among them", async () => {
  const world = await loadWorld(fileURLToPath(new URL('./worlds/shop/lossy.xml', import.meta.url)));
  const server = await serve(world, { port: 0, paused: true });
  const stream = await listen(server.url);
  try {
    await post(server.url, { name: 'clock.run', args: { speed: 10 } });
    await stream.until((events) => events.some((e) => e.type === 'finding'), 60_000);
    const finding = stream.events.find((e) => e.type === 'finding');
    const steps = new Map(stream.events.filter((e) => e.type === 'step').map((s) => [s.id, s]));
    const lost = stream.events.find((e) => e.type === 'observation' && e.kind === 'lost');
    assert.ok(finding.path.includes(finding.cause), 'the step that reported it');
    assert.ok(finding.path.includes(lost.cause), 'the link step that lost the first answer');
    const charges = finding.path.map((id) => steps.get(id)).filter((s) => s?.chart === 'payments' && s.event?.name === 'charge');
    assert.equal(charges.length, 2, 'both charges');
    // the payments' data, streamed as it changes: its charges counted 1, then 2, each by the step that charged
    const counts = stream.events.filter((e) => e.type === 'data' && e.actor === charges[0].actor && e.changed.includes('charges'));
    assert.deepEqual(counts.map((e) => e.variables.charges), [1, 2]);
    assert.deepEqual(counts.map((e) => e.step), charges.map((s) => s.id));
    // the explanation `verify fuzz` prints, step by step, with what each step assigned
    const second = finding.explanation.find((entry) => entry.step === charges[1].id);
    assert.match(second.text, /payments took charge/);
    assert.deepEqual(second.assigned, { charges: 2 });
    // the story: the charge as one exchange of the shop with payments, the link's lost answer a fault on it, the
    // second charge's change before and after; the link and the chooser are no participants
    const { story } = finding;
    const asked = story.exchanges.filter((e) => e.request.event === 'charge' && e.to === charges[0].actor);
    assert.deepEqual(asked.map((e) => e.faults ?? []), [['lose'], []], 'the first charge lost by the link, the second not');
    assert.deepEqual(asked[1].delivered.changed, { charges: { before: 1, after: 2 } });
    assert.equal(asked[1].answer.event, 'charged');
    assert.deepEqual(story.participants.map((p) => p.kind).sort(), ['application', 'processor']);
    const fact = story.facts.at(-1);
    assert.equal(fact.kind,'charged');
    assert.equal(fact.key,'charges');
    assert.equal(fact.data.before,1);
    assert.equal(fact.data.after,2);
    assert.equal(fact.data._targets,undefined);
    // the world holds the finding's summary; the whole of it is fetched by its index
    const world = await (await fetch(`${server.url}/api/world`)).json();
    assert.deepEqual(world.findings.at(-1), { type: 'finding', at: finding.at, actor: finding.actor, cause: finding.cause, promise: finding.promise, key: finding.key, message: finding.message });
    const whole = await (await fetch(`${server.url}/api/findings/${world.findings.length - 1}`)).json();
    assert.deepEqual(whole.story, finding.story);
    assert.equal((await fetch(`${server.url}/api/findings/${world.findings.length}`)).status, 404);
  } finally {
    stream.close();
    await server.close();
  }
});

// One turn: the clock moves to the next deadline that takes a step, the
// hosts run every macrostep due then, and a `turn` event ends them, so the
// UI plays that turn's steps one at a time and asks for the next turn
// only when they are played.
test('clock.step streams one turn: its steps, all at one time, then turn with their count', async () => {
  const server = await serve(await loadWorld(SHOP), { port: 0, paused: true });
  const stream = await listen(server.url);
  try {
    await stream.until((events) => events.some((e) => e.type === 'clock'));
    const commands = await (await fetch(`${server.url}/api/commands`)).json();
    assert.ok(commands.some((c) => c.name === 'clock.step' && c.group === 'time'));
    const turns = [];
    for (let n = 1; n <= 2; n++) {
      const from = stream.events.length;
      assert.deepEqual(await post(server.url, { name: 'clock.step' }), [200, { ok: true }]);
      await stream.until((events) => events.slice(from).some((e) => e.type === 'turn'));
      const events = stream.events.slice(from);
      const turn = events.find((e) => e.type === 'turn');
      const steps = events.slice(0, events.indexOf(turn)).filter((e) => e.type === 'step');
      assert.equal(turn.steps, steps.length);
      assert.ok(steps.length > 0);
      assert.deepEqual([...new Set(steps.map((s) => s.at))], [turn.at], 'one turn: every step at the time it was due');
      assert.equal((await (await fetch(`${server.url}/api/world`)).json()).clock.now, turn.at, 'the clock stops at the turn');
      turns.push(turn);
    }
    assert.ok(turns[1].at > turns[0].at, 'the next step is the next turn');
    assert.ok(turns[0].steps > 1, 'a turn holds several macrosteps (the checkout reaches the payments and back)');
  } finally {
    stream.close();
    await server.close();
  }
});

// A host that never goes idle (test/worlds/loop) in a person's session:
// the episode stops, and the stream carries the harness finding as fuzz
// reports it, not a raw error; later turns are refused, a rewind goes on.
test('a runaway stops the person\'s episode and streams the harness finding; a rewind starts again', async () => {
  const server = await serve(await loadWorld(fileURLToPath(new URL('./worlds/loop/', import.meta.url))), { port: 0, paused: true });
  const stream = await listen(server.url);
  try {
    await stream.until((events) => events.some((e) => e.type === 'clock'));
    const [status] = await post(server.url, { name: 'clock.run', args: { speed: 1000 } });
    assert.equal(status, 200);
    await stream.until((events) => events.some((e) => e.type === 'harness'), 30_000);
    const harness = stream.events.find((e) => e.type === 'harness');
    assert.equal(harness.chart, 'refunds');
    assert.equal(harness.event, 'error.execution');
    assert.deepEqual(harness.transitions, ['serving on *']);
    assert.match(harness.text, /^harness finding: the \(world\) host did not go idle: refunds \(refunds\) takes error\.execution by serving on \*, again and again/);
    await stream.until((events) => events.some((e) => e.type === 'clock' && !e.running && e.now >= harness.at));
    const [refused, answer] = await post(server.url, { name: 'clock.next' });
    assert.equal(refused, 400);
    assert.match(answer.error, /did not go idle/);
    assert.equal((await post(server.url, { name: 'rewind', args: { at: 0 } }))[0], 200);
    assert.equal(server.simulation().stopped, null, 'the rewound episode runs');
  } finally {
    stream.close();
    await server.close();
  }
});

test('the three sources isolate commands, clocks and findings', async () => {
  const world = await loadWorld(SHOP);
  const server = await serve(world, { port: 0, paused: true, liveWorld: world });
  const read = async (source = '') => (await fetch(server.url + source + '/api/world')).json();
  try {
    const start = await read();
    assert.equal((await read('/live')).mode, 'live');
    assert.equal((await post(server.url + '/live', { name: 'clock.run' }))[0], 405);
    assert.equal((await post(server.url + '/fuzz', { name: 'driver.take' }))[0], 400);
    assert.equal((await post(server.url + '/fuzz', { name: 'fuzz.next' }))[0], 200);
    assert.equal((await read('/fuzz')).seed, start.seed + 1);
    assert.equal((await read()).clock.now, 0);
    const sim = server.simulation();
    await sim.apply('link.once', { link: 'shop>payments', outcome: 'lose', event: 'charge' });
    await sim.advanceTo(120000);
    assert.equal(sim.observations.filter(o => o.kind === 'lost').length, 1);
    assert.ok(sim.found.length);
    const replay = await sim.replay({ at: 120000 });
    assert.equal(replay.found[0].promise, sim.found[0].promise);
    replay.close();
    assert.equal((await read('/live')).findings.length, 0);
  } finally { await server.close(); }
});

test('snapshot streams start fresh on connection, seed changes and reconnect', async () => {
  const server = await serve(await loadWorld(SHOP), { port: 0, paused: true });
  const url = server.url + '/fuzz';
  const first = await listen(url, '?snapshot=1');
  try {
    await first.until(events => events.length);
    const initial = first.events[0];
    assert.equal(initial.type, 'snapshot');
    assert.equal(initial.world.mode, 'fuzz');
    await post(url, { name: 'fuzz.next' });
    await first.until(events => events.length === 2);
    assert.equal(first.events[1].world.seed, initial.world.seed + 1);
    const second = await listen(url, '?snapshot=1');
    await second.until(events => events.length);
    assert.equal(second.events[0].world.seed, initial.world.seed + 1);
    await second.close();
  } finally { await first.close(); await server.close(); }
});

test('attested peer only posts traces, other peers and anonymous ingestion are refused', async () => {
  const world = await loadWorld(SHOP);
  const server = await serve(world, { port: 0, paused: true, liveWorld: world, trustedPeer: 'support' });
  const status = async (path, peer, method='POST') => (await fetch(server.url + path,
    { method, headers: peer ? { 'X-Exedev-Source-Vm': peer } : {} })).status;
  try {
    assert.equal(await status('/live/v1/traces','support'),200);
    assert.equal(await status('/live/v1/traces','other'),403);
    assert.equal(await status('/live/v1/traces'),403);
    assert.equal(await status('/api/command','support'),403);
    assert.equal(await status('/live/api/world','support','GET'),403);
    assert.equal(await status('/api/world',null,'GET'),200);
  } finally { await server.close(); }
});
