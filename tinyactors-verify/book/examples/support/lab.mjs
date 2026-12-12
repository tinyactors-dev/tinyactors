// Exercise the book's actual SCXML on the Node binding installed by tinyactors-support.
// This small fixture has one outstanding client request at a time. No network or Verify package.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { resolve } from 'node:path';
import { pathToFileURL } from 'node:url';

const root = process.argv[2] ? pathToFileURL(resolve(process.argv[2]) + '/') :
  new URL('../../../../tinyactors-support/', import.meta.url);
const load = path => import(new URL(path, root));
const { compileCharts, Host, SimulatedClock } = await import(pathToFileURL(
  createRequire(new URL('package.json', root)).resolve('@tinyactors/node')));
const { stack, BASE } = await load('test/stack.mjs');
const { Catalog } = await load('lib/processors/catalog.mjs');
const { FakeGitHub, FakeJev } = await load('lib/processors/standins.mjs');
const { MemoryBlobs } = await load('lib/processors/blobs.mjs');

const files = ['reporter', 'maintainer', 'receipts', 'repeat', 'monitor', 'investigator'];
const charts = compileCharts(files.map(file => {
  const name = file + '.scxml';
  return { name, text: readFileSync(new URL(name, import.meta.url), 'utf8') };
}), { warningsAsErrors: true });

const problem = { repo: 'tinyactors-dev/tinyactors-napi', component: 'examples',
  title: 'Examples fail on first run', kind: 'tooling', minutes: 20 };
const sha = 'd'.repeat(40);
const examples = [
  { name: 'ordinary' },
  { name: 'retry', reject: 'counted' },
  { name: 'rename', rename: true, offline: true },
  { name: 'link', rename: true, offline: true, link: true },
  { name: 'saved', push: true },
  { name: 'refused', push: true, reject: 'fixed' },
  { name: 'lost observation', push: true, hide: true },
  { name: 'silent probe', push: true, hide: true, silent: true }
];

async function exercise(plan) {
  const catalog = new Catalog(), github = new FakeGitHub(), jev = new FakeJev();
  const write = catalog.processor, decide = jev.processor;
  let rejected = false, request = 0, issue, publication;
  const events = [], people = new Map(), clock = new SimulatedClock();
  const clients = { async receive(send) {
    const person = people.get(send.session);
    const tool = send.event;
    if (!person) {
      assert.ok(['get_issue', 'known_issues'].includes(tool));
      if (plan.silent) return;
      const result = await service.tool(null, tool, send.data);
      send.answer(result.error || result.answer === 'refused' ? 'unavailable' :
        tool === 'get_issue' ? 'detail' : 'list', result);
      return;
    }
    const tag = { person: person.name, request: ++request };
    publish('call.' + tool, { ...send.data, ...tag });
    const result = await service.tool(person.token, tool, send.data);
    assert.ok(result.answer, JSON.stringify(result));
    if (result.answer === 'filed' && person.name === 'ann') issue = result.id;
    publish('reply.' + result.answer, { ...result, ...tag });
    send.answer(result.answer, result);
  }};
  const host = new Host(charts, {
    system: 'book', clock,
    ioProcessors: {
      'urn:support': clients,
      'urn:findings': { receive(send) {
        const { expected, observed } = send.data ?? {};
        events.push(send.event === 'wrongCount' ? 'wrongCount(' + expected + ',' + observed + ')' : send.event);
      }}
    },
    onDone(_actor, data) { if (data?.outcome) events.push(data.outcome); }
  });
  // Broadcast to two permanent charts. SCXML discards unmatched observations.
  const receipts = host.spawn('receipts'), repeat = host.spawn('repeat');
  function publish(event, data) {
    receipts.send(event, data);
    repeat.send(event, data);
    if (publication && data.id === issue && data.sha === sha) publication.send(event, data);
  }
  catalog.processor = (event, data) => {
    if (event !== 'ledger.append') return write(event, data);
    if (!rejected && data.kind === plan.reject) {
      rejected = true;
      return null; // before SQL, the processor answers error.communication
    }
    const result = write(event, data);
    if (result?.event === 'ledger.written' && !(plan.hide && data.kind === 'fixed'))
      publish('commit.' + data.kind, { id: data.key, minutes: data.record.minutes ?? 0,
        sha: data.record.sha ?? null, seq: result.data.seq });
    return result;
  };
  jev.processor = (event, data) => {
    publish('decide.request', {});
    return plan.offline ? { event: 'decide.unavailable', data: { retryAfter: 5 } } : decide(event, data);
  };
  const service = await stack({ data: null, shared: { catalog, github, jev,
    blobs: new MemoryBlobs({ secret: 'test', base: BASE }) } });
  const act = async (actor, event, data = {}) => { actor.send(event, data); await host.idle(); };
  async function person(role, name) {
    const token = (await service.signIn('code-' + name)).access_token;
    const actor = host.spawn(role);
    people.set(actor.id, { name, token });
    return actor;
  }

  try {
    const ann = await person('reporter', 'ann');
    await act(ann, 'encounter', problem);
    assert.ok(issue, 'Ann did not file an issue');
    if (plan.push) {
      publication = host.spawn('publication', { params: { id: issue, sha } });
      await host.idle();
      github.commit(1001, sha, 'Build examples\n\nFixes-issue: ' + issue);
      await service.advance(600000);
      const visit = await service.tool(people.get(ann.id).token, 'whoami');
      for (const n of visit.sinceYourLastVisit ?? []) publish('notice.' + n.state, n);
      await host.idle();
      if (plan.silent) { clock.increment(5000); await host.idle(); }
      const outcomes = events.filter(e => ['consistent','corroborated','confirmed','inconclusive'].includes(e));
      assert.equal(outcomes.length, 1);
      if (plan.silent) assert.equal(outcomes[0], 'inconclusive');
      else if (plan.hide) assert.equal(outcomes[0], 'corroborated');
      else if (!plan.reject) assert.equal(outcomes[0], 'consistent');
    } else {
      const bob = await person('maintainer', 'bob'), cy = await person('reporter', 'cy');
      await act(bob, 'review', { id: issue });
      if (plan.rename) await act(bob, 'rename', { title: 'Build missing native addon before running examples' });
      else await act(bob, 'accept');
      await act(bob, 'share', { text: 'Run mise run build first' });
      await act(cy, 'open', { id: issue });
      await act(cy, plan.link ? 'link' : 'describe', { minutes: 50 });
      if (rejected) await act(cy, 'retry');
      assert.ok(events.includes('repeatChecked') && events.filter(e => e === 'checked').length >= 2);
    }
    assert.equal(rejected, Boolean(plan.reject));
    assert.deepEqual(service.faults, []);
    console.log(plan.name.padEnd(18), events.join(' '));
  } finally {
    await host.close();
    await service.support.close();
  }
}
for (const plan of examples) await exercise(plan);
