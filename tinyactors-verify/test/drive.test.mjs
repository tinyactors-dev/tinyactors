// Drive mode, through src/: a driven link's requests go to the shadow (the
// link and the api processor) and to a live system, faked here by `fetch`.
// The requester hears the live system; the shadow monitor holds each
// answer to the shadow's prediction.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { loadWorld } from '../src/world.mjs';
import { Simulation } from '../src/simulation.mjs';
import { Drive } from '../src/drive.mjs';

const world = await loadWorld(new URL('./worlds/drive/', import.meta.url).pathname);

// The live system: starts at 10 (the seed reads it), counts like the
// shadow until the third count, which it refuses with 409; answers notes,
// which the shadow never answers.
function live() {
  const requests = [];
  let n = 10;
  const fetch = async (url, { method, headers, body }) => {
    requests.push({ url, method, headers, body });
    const path = new URL(url).pathname;
    const answer = (status, value) => ({ status, text: async () => JSON.stringify(value) });
    if (path === '/api/counts') return answer(200, { counts: [{ name: 'carts' }] });
    if (path === '/api/counts/carts' && method === 'GET') return answer(200, { name: 'carts', n });
    if (path.startsWith('/api/notes/')) return answer(200, { answer: 'noted' });
    if (requests.filter((r) => r.method === 'POST').length === 3) return answer(409, { answer: 'conflict' });
    n += JSON.parse(body).by;
    return answer(200, { answer: 'counted', n, live: true });
  };
  return { requests, fetch };
}

test('the shadow starts from the live system, the requester hears it, and the shadow monitor finds where the prediction differs', async () => {
  const system = live();
  const drive = new Drive(world, { target: 'http://live.test/', tokens: { 'client>api': 'secret' }, fetch: system.fetch });
  await drive.seed();
  const s = await Simulation.start(world, { drive });
  assert.equal((await s.host.actor('api').context()).variables.n, 10, 'the shadow starts where the live system is');
  const events = [];
  s.on('event', (event) => events.push(event));
  const go = async (event, data) => {
    s.host.actor('client').send('go', { event, data });
    await s.settle();
    await new Promise(setImmediate);       // the live answer, after the fetch
    await s.exclusive(async () => {});     // its delivery, in its own turn
  };
  await go('count', { name: 'carts', by: 1 });
  await go('count', { name: 'carts', by: 2 });
  await go('count', { name: 'carts', by: 5 });
  await go('note', { name: 'carts', text: '# Carts' });

  assert.deepEqual((await s.host.actor('client').context()).variables.got, [
    { answer: 'counted', n: 11, live: true },
    { answer: 'counted', n: 13, live: true },
    { answer: 'conflict' },
    { answer: 'noted' },
  ], 'the live system\'s answers, not the shadow\'s');
  assert.equal((await s.host.actor('api').context()).variables.n, 18, 'the shadow acted on every count');

  assert.deepEqual(system.requests.map(({ url, method, headers, body }) => [method, url, headers.authorization, headers['content-type'], body]), [
    ['GET', 'http://live.test/api/counts', 'Bearer secret', undefined, undefined],
    ['GET', 'http://live.test/api/counts/carts', 'Bearer secret', undefined, undefined],
    ['POST', 'http://live.test/api/counts/carts', 'Bearer secret', 'application/json', '{"by":1}'],
    ['POST', 'http://live.test/api/counts/carts', 'Bearer secret', 'application/json', '{"by":2}'],
    ['POST', 'http://live.test/api/counts/carts', 'Bearer secret', 'application/json', '{"by":5}'],
    ['PUT', 'http://live.test/api/notes/carts', 'Bearer secret', 'text/markdown', '# Carts'],
  ]);

  const findings = () => events.filter((e) => e.type === 'finding');
  assert.deepEqual(findings().map((f) => [f.promise, f.message]), [
    ['shadow', 'client>api: count was predicted response status=200 body.answer="counted"; the live system answered response status=409 body.answer="conflict"'],
  ], 'the two agreeing counts raise nothing, the refused one raises one finding');

  // each side's observation is caused by its own step: the live answer by
  // the client's request, the prediction by the link's answer
  const steps = new Map(events.filter((e) => e.type === 'step').map((e) => [e.id, e]));
  const observed = (kind) => events.filter((e) => e.type === 'observation' && e.kind === kind);
  assert.equal(observed('real').length, 4);
  assert.equal(observed('predicted').length, 3, 'the shadow never answers the note');
  for (const o of observed('real')) {
    const cause = steps.get(o.cause);
    assert.equal(cause?.chart, 'client', `real ${o.key} is caused by the client's step`);
    assert.equal(cause.event.name, 'go');
  }
  for (const o of observed('predicted')) assert.equal(steps.get(o.cause)?.chart, 'link', `predicted ${o.key} is caused by the link's step`);

  // the note the shadow never answered: a finding once its patience runs out
  await s.advance(60_000);
  assert.equal(findings().length, 2);
  assert.equal(findings()[1].message, 'client>api: note was answered response status=200 body.answer="noted" by the live system, and the shadow predicted nothing in 60s');
  s.close();
});

test('a request the live system refuses on the network fails the requester, and the prediction still meets it', async () => {
  const fetch = async () => { throw new Error('connect ECONNREFUSED'); };
  const s = await Simulation.start(world, { drive: new Drive(world, { target: 'http://live.test', fetch }) });
  const events = [];
  s.on('event', (event) => events.push(event));
  s.host.actor('client').send('go', { event: 'count', data: { name: 'carts', by: 1 } });
  await s.settle();
  await new Promise(setImmediate);
  await s.exclusive(async () => {});
  assert.deepEqual((await s.host.actor('client').context()).variables.got, ['failed']);
  const findings = events.filter((e) => e.type === 'finding').map((f) => f.message);
  assert.deepEqual(findings, ['client>api: count was predicted response status=200 body.answer="counted"; the live system answered error.communication']);
  s.close();
});
