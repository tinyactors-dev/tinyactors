// Exercise the book's actual SCXML on the Node binding installed by tinyactors-support.
// This small fixture has one outstanding client request at a time. No network or Verify package.
import assert from 'node:assert/strict';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { createRequire } from 'node:module';
import { resolve } from 'node:path';
import { pathToFileURL } from 'node:url';

const args = process.argv.slice(2);
const matrix = args.includes('--matrix');
const web = args[0] === '--web';
if (web) args.shift();
const directory = web ? null : args.find(arg => arg !== '--matrix');
const root = directory ? pathToFileURL(resolve(directory) + '/') :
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
const editedTitle = 'Build missing native addon before running examples';
const advice = 'Run mise run build first';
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
  const trace = [];
  function record(event, data = {}) {
    if (!web) return;
    const fields = {};
    for (const field of ['person','request','id','title','minutes','count','state','sha','seq','expected','observed','reports','lastCommit','outcome']) {
      if (data?.[field] != null) fields[field] = data[field];
    }
    if (data?.workaround?.text) fields.advice = data.workaround.text;
    trace.push({event, ...fields});
  }
  const catalog = new Catalog(), github = new FakeGitHub(), jev = new FakeJev();
  const write = catalog.processor, decide = jev.processor;
  let rejected = false, request = 0, issue, publication;
  const events = [], people = new Map(), clock = new SimulatedClock();
  const clients = { async receive(send) {
    const person = people.get(send.session);
    const tool = send.event;
    if (!person) {
      assert.ok(['get_issue', 'known_issues'].includes(tool));
      record('probe.' + tool, send.data);
      if (plan.silent) { record('fault.silent'); return; }
      const result = await service.tool(null, tool, send.data);
      if (tool === 'known_issues') record('probe.list', {count: result.issues?.length, id: result.issues?.find(i => i.id === issue)?.id});
      else record('probe.' + (result.answer ?? 'unavailable'), result);
      send.answer(result.error || result.answer === 'refused' ? 'unavailable' :
        tool === 'get_issue' ? 'detail' : 'list', result);
      return;
    }
    const tag = { person: person.name, request: ++request };
    publish('call.' + tool, { ...send.data, ...tag });
    const result = await service.tool(person.token, tool, send.data);
    assert.ok(result.answer, JSON.stringify(result));
    if (result.answer === 'filed' && person.name === 'ann') issue = result.id;
    if (person.name === 'cy' && tool === 'get_issue' && !events.includes('repeatChecked')) {
      assert.equal(result.id, issue);
      assert.equal(result.title, plan.rename ? editedTitle : problem.title);
      assert.equal(result.workaround?.text, advice);
    }
    publish('reply.' + result.answer, { ...result, ...tag });
    send.answer(result.answer, result);
  }};
  const host = new Host(charts, {
    system: 'book', clock,
    ioProcessors: {
      'urn:support': clients,
      'urn:findings': { receive(send) {
        record(send.event, send.data);
        const { expected, observed } = send.data ?? {};
        events.push(send.event === 'wrongCount' ? 'wrongCount(' + expected + ',' + observed + ')' : send.event);
      }}
    },
    onDone(_actor, data) { if (data?.outcome) { events.push(data.outcome); record('done.publication',data); } }
  });
  // Broadcast to two permanent charts. SCXML discards unmatched observations.
  const receipts = host.spawn('receipts'), repeat = host.spawn('repeat');
  function publish(event, data) {
    record(event,data);
    receipts.send(event, data);
    repeat.send(event, data);
    if (publication && data.id === issue && data.sha === sha) publication.send(event, data);
  }
  catalog.processor = (event, data) => {
    if (event !== 'ledger.append') return write(event, data);
    if (!rejected && data.kind === plan.reject) {
      rejected = true;
      record('fault.refuse.' + data.kind, {id: data.key});
      return null; // before SQL, the processor answers error.communication
    }
    const result = write(event, data);
    if (plan.hide && data.kind === 'fixed') record('fault.omit.commit.fixed');
    if (result?.event === 'ledger.written' && !(plan.hide && data.kind === 'fixed'))
      publish('commit.' + data.kind, { id: data.key, minutes: data.record.minutes ?? 0,
        sha: data.record.sha ?? null, seq: result.data.seq });
    return result;
  };
  jev.processor = (event, data) => {
    publish('decide.request', {});
    return plan.offline ? { event: 'decide.unavailable', data: { retryAfter: 5 } } : decide(event, data);
  };
  const shared = { catalog, github, jev, blobs: new MemoryBlobs({ secret: 'test', base: BASE }) };
  const data = plan.mode ? mkdtempSync(resolve(tmpdir(), 'verify-support-')) : null;
  let service;
  const act = async (actor, event, data = {}) => { actor.send(event, data); await host.idle(); };
  async function person(role, name) {
    const token = (await service.signIn('code-' + name)).access_token;
    const actor = host.spawn(role);
    people.set(actor.id, { name, token });
    return actor;
  }

  try {
    service = await stack({ data, shared });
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
      const bob = await person('maintainer', 'bob');
      await act(bob, 'review', { id: issue });
      if (plan.rename) await act(bob, 'rename', { title: editedTitle });
      else await act(bob, 'accept');
      await act(bob, 'share', { text: advice });
      if (plan.mode && plan.mode !== 'live') {
        record('service.' + plan.mode);
        assert.deepEqual(service.faults, []);
        await service.support.close();
        service = await stack({ data, shared, rebuild: plan.mode === 'rebuild' });
        assert.equal(service.support.restored, plan.mode === 'restart');
      }
      const cy = await person('reporter', 'cy');
      await act(cy, 'open', { id: issue });
      await act(cy, plan.link ? 'link' : 'describe', { minutes: 50 });
      if (rejected) await act(cy, 'retry');
      assert.ok(events.includes('repeatChecked') && events.filter(e => e === 'checked').length >= 2);
    }
    assert.equal(rejected, Boolean(plan.reject));
    assert.deepEqual(service.faults, []);
    if (web) console.log(JSON.stringify({plan, events, trace}));
    else console.log(plan.name.padEnd(matrix ? 40 : 18), events.join(' '));
    return events;
  } finally {
    await host.close();
    await service?.support.close();
    if (data) rmSync(data, { recursive: true, force: true });
  }
}

if (matrix || args[0] === 'variant') {
  const results = [];
  for (const rename of [false, true]) for (const link of [false, true]) {
    for (const mode of ['live', 'restart', 'rebuild']) for (const offline of [false, true]) {
      const name = [rename ? 'rename' : 'accept', link ? 'link' : 'describe',
                    mode, offline ? 'unavailable' : 'pass'].join(' ');
      if (!matrix && name !== args[1]) continue;
      results.push(await exercise({ name, rename, link, mode, offline }));
    }
  }
  if (!web) {
    const count = event => results.filter(events => events.includes(event)).length;
    console.log({ histories: results.length, comparisons: count('repeatChecked'),
      consulted: count('classifierConsulted'), wrongIssue: count('wrongIssue'),
      missingAdvice: count('missingAdvice') });
  }
} else if (web) {
  await exercise(examples[Number(args[0])]);
} else {
  for (const plan of examples) await exercise(plan);
}
