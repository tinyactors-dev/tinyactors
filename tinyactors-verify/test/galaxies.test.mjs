import { test } from 'node:test';
import assert from 'node:assert/strict';
import { galaxies, identity } from '../ui/lib/galaxies.js';

function world(mode, parts, actors, links = []) {
  return { mode, parts, part: name => parts.get(name), actors: new Map(actors.map(a => [a.id, a])), links };
}
const application = { kind: 'application' };
const driver = { kind: 'driver' };

test('live systems follow observed sessions, merge repositories and keep private names out of identities', () => {
  const parts = new Map([['api', application], ['idle', application], ['monitor', { kind: 'monitor' }]]);
  const project = { group: 'api', chart: 'project', name: 'project.private', variables: { name: 'hidden' } };
  const actors = [
    { ...project, id: 'support/123' }, { ...project, id: 'support/124' }, { ...project, id: 'support/125', ended: 0 },
    { group: 'api', chart: 'issue', id: 'support/128' }, { group: 'monitor', chart: 'errors', id: '129' },
    { group: 'api', chart: 'publication', id: 'news/123' },
  ];
  assert.deepEqual(galaxies(world('live', parts, [])), []);
  const store = world('live', parts, actors);
  assert.equal(galaxies(store)[0].groups[0].label,'Project');
  assert.equal(identity(actors[0]),'Project 123');
  store.presentation = {charts:{project:{title:'Repository',plural:'Repositories'}}};
  const result = galaxies(store);
  assert.deepEqual(result.map(s => s.id), ['support', 'news']);
  const [repos, issues] = result[0].groups;
  assert.equal(repos.label, 'Repositories');
  assert.deepEqual(repos.actors.map(a=>identity(a,store.presentation.charts)), ['Repository 123', 'Repository 124']);
  assert.equal(issues.actors[0], actors[3]);
  assert.equal(identity({ chart: 'login', id: 'support/19', name: 'private' }), 'Login 19');
});

test('simulation keeps drivers with devices, linked services with callers and shared operators separate', () => {
  const parts = new Map([
    ['server', application], ['phone.plugin', application], ['phone.writer', driver], ['operator', driver],
    ['site', { kind: 'processor', meta: { 'v:highlight': 'live', 'html:title': 'Website' } }],
    ['gateway', { kind: 'processor' }], ['visitor', driver],
  ]);
  const actors = [...parts.keys()].map((group, id) => ({ id: String(id + 1), group, chart: group.split('.').at(-1) }));
  const links = [{ from: 'server', to: 'site' }, { from: 'visitor', to: 'server' }];
  const systems = galaxies(world('simulation', parts, actors, links));
  assert.deepEqual(systems.map(s => s.groups.map(g => g.label)),
    [['Server', 'Website', 'Visitor'], ['Plugin', 'Writer'], ['Operator']]);
  assert.equal(new Set(systems.flatMap(s => s.groups.map(g => g.id))).size, 6);
  assert.deepEqual(galaxies(world('fuzz', parts, actors, links)), systems);
});
