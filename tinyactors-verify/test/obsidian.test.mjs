// The Obsidian world, through src/: the plugin's and the server's charts
// unchanged, with the world processors, the writers taken over by the test
// (their own pace off), and the two bugs fuzz found, now fixed, replayed.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { loadWorld } from '../src/world.mjs';
import { Simulation } from '../src/simulation.mjs';

const world = await loadWorld(new URL('../worlds/obsidian/', import.meta.url).pathname);
for (const driver of world.drivers) if (driver.chart === 'writer') driver.params = { ...driver.params, drives: false };

async function start(journal = null) {
  const s = await Simulation.start(world, { seed: 1, journal });
  const act = (device, action, slug) => s.host.actor(`${device}.writer`).send(action, slug ? {slug} : {});
  const vars = async (name) => (await s.host.actor(name).context()).variables;
  const findings = async () => (await vars('episode')).findings;
  return { s, act, vars, findings };
}

test('posts published from the phone go live at the revisions pressed, and the site keeps each', async () => {
  const { s, act, vars, findings } = await start();
  act('phone', 'note.write', 'orders');
  act('phone', 'note.publish', 'orders');
  await s.advance(120_000);
  act('phone', 'note.write', 'payments');
  act('phone', 'note.publish', 'payments');
  await s.advance(600_000);
  const { live, main } = await vars('site');
  assert.ok(live.orders && live.payments, 'the first post is still on the site after the second');
  assert.deepEqual(main.filter((c) => c.by === 'press').map((c) => Object.keys(c.files)), [['orders'], ['payments']], 'a commit a post, each only its own');
  assert.deepEqual((await vars('phone.writer')).running, {}, 'both publications ended');
  assert.deepEqual(await findings(), []);
  s.close();
});

// Found by fuzz, fixed in post.scxml: the same note, synced to both
// devices, published from each at once. The second publish was answered
// 422 "a build ... is running", which the plugin takes as final, so that
// writer was told it failed and the revision went live a moment later. A
// publish of the revision being built now answers `publishing`.
test('fuzz finding fixed: a second device publishing the same revision is told published, not failed', async () => {
  const { s, act, findings, vars } = await start();
  act('phone', 'note.write', 'orders');
  await s.advance(90_000);   // Obsidian Sync brings the note to the desktop
  act('desktop', 'note.publish', 'orders');
  act('phone', 'note.publish', 'orders');
  await s.advance(600_000);
  assert.deepEqual(await findings(), []);
  for (const device of ['phone', 'desktop']) assert.deepEqual((await vars(`${device}.writer`)).running, {}, `${device}'s publication ended`);
  assert.ok((await vars('site')).live.orders, 'the revision is live');
  s.close();
});

// Found by fuzz, fixed in publication.scxml: a draft save answered late
// (the phone's network slow), then the publish dropped. The late 200 to
// the old draft save arrived while the publish was in flight and read as
// the publish's answer, so the writer was told the post was live with no
// build. An answer to another step's request is now dropped.
test('fuzz finding fixed: a late answer to an earlier draft save is not taken as the publish\'s', async () => {
  const q = (condition) => `link phone.http ${condition}`;
  const { s, act, findings, vars } = await start([
    { question: q('slow'), value: 'late' },        // the draft, answered 120 s later
    { question: q('lossy'), value: 'deliver' },    // the draft again, after the plugin's 60 s timeout
    { question: q('lossy'), value: 'drop' },       // the publish, lost on the way
  ]);
  await s.apply('link.condition', { link: 'phone.http', condition: 'slow' });
  act('phone', 'note.write', 'orders');
  act('phone', 'note.publish', 'orders');
  await s.advance(1_000);
  await s.apply('link.condition', { link: 'phone.http', condition: 'lossy' });
  await s.advance(130_000);
  assert.deepEqual(await findings(), []);
  assert.deepEqual((await vars('phone.writer')).running, {}, 'the publication ended');
  s.close();
});

// A catalog write carries a whole post, more than the trace's default
// value limit: its request must still read as the event and its sender.
test('a run is explained with every request named by its event and sender', async () => {
  const { runEpisode } = await import('../src/episode.mjs');
  const { explain } = await import('../src/explain.mjs');
  const { readFileSync } = await import('node:fs');
  const full = await loadWorld(new URL('../worlds/obsidian/', import.meta.url).pathname);
  // a run fuzz once kept: both devices publish payments
  const record = JSON.parse(readFileSync(new URL('./runs/two-devices-publish.json', import.meta.url), 'utf8'));
  const run = await runEpisode(full, { seed: record.seed, journal: record.journal, horizon: record.horizon });
  // no finding since the fix: explain what the site's last deploy depends on
  const cause = run.steps.findLast((step) => run.actors.get(step.actor)?.name === 'site' && step.event?.name === 'site.deploy').id;
  const lines = explain({ ...run, finding: { cause } });
  assert.ok(lines.some((l) => /link catalog took ledger\.append from post\.payments/.test(l)), lines.join('\n'));
  assert.deepEqual(lines.filter((l) => /undefined|cut short/.test(l)), []);
});

// "Only a maintainer changes the site": a stranger's draft, publish and
// unpublish are each refused (403), and nothing changes on the site.
test('a stranger\'s writes are refused and change nothing; a server that let one through is a finding', async () => {
  const { s, act, vars, findings } = await start();
  act('phone', 'note.write', 'orders');
  act('phone', 'note.publish', 'orders');
  await s.advance(240_000);
  const { revision } = (await vars('site')).live.orders;
  const stranger = s.host.actor('stranger');
  stranger.send('post.draft', { slug: 'orders' });
  stranger.send('post.publish', { slug: 'orders', revision });
  stranger.send('post.unpublish', { slug: 'orders' });
  stranger.send('post.draft', { slug: 'offers' });
  await s.advance(30_000);
  assert.deepEqual(await findings(), []);
  const { asked: _, ...page } = (await vars('site')).live.orders;
  assert.deepEqual(page, { revision, title: 'How the orders actor waits', images: {} }, 'the post is as the maintainer left it');
  s.close();

  // the same requests to a server that takes the stranger for a maintainer
  const lax = structuredClone(world);
  lax.processors.find((p) => p.name === 'stranger.gateway').params.caller.maintainerOf = ['1001'];
  const t = await Simulation.start(lax, { seed: 1 });
  t.host.actor('stranger').send('post.draft', { slug: 'offers' });
  await t.advance(30_000);
  const found = (await t.host.actor('episode').context()).variables.findings;
  assert.deepEqual(found.map((f) => [f.promise, f.key]), [['maintainer-only', 'offers']]);
  assert.match(found[0].message, /mallory, not a maintainer, was answered 200 to put\.draft of offers/);
  t.close();
});

// "Unpublish takes it off and keeps the draft".
test('Unpublish takes the post off the site and keeps its draft; a page left up or a draft lost is a finding', async () => {
  const { s, act, vars, findings } = await start();
  act('phone', 'note.write', 'orders');
  act('phone', 'note.publish', 'orders');
  await s.advance(240_000);
  assert.ok((await vars('site')).live.orders, 'published first');
  act('phone', 'note.unpublish', 'orders');
  await s.advance(240_000);
  assert.deepEqual(await findings(), []);
  assert.equal((await vars('site')).live.orders, undefined, 'off the site');
  const row = (await vars('catalog')).rows['news:orders'];
  assert.equal(row.state, 'draft');
  assert.match(row.markdown, /How the orders actor waits/, 'the draft is kept');
  s.close();

  // the monitor itself, told of an unpublish that left the page up, and one that lost the draft
  const t = await Simulation.start(world, { seed: 1 });
  const monitor = t.host.actor('unpublish-keeps-draft');
  const row1 = { kind: 'row', key: 'orders', state: 'unpublishing', revision: 'r1', publishedRevision: 'r1', markdown: '# orders' };
  monitor.send('live', { key: 'orders', revision: 'r1' });
  monitor.send('row', row1);
  monitor.send('row', { ...row1, state: 'draft', publishedRevision: null });
  monitor.send('live', { key: 'payments', revision: null });
  monitor.send('row', { ...row1, key: 'payments' });
  monitor.send('row', { ...row1, key: 'payments', state: 'draft', publishedRevision: null, markdown: '', revision: 'r0' });
  await t.advance(1_000);
  const found = (await t.host.actor('episode').context()).variables.findings;
  assert.deepEqual(found.map((f) => [f.promise, f.key]), [['unpublish-keeps-draft', 'orders'], ['unpublish-keeps-draft', 'payments']]);
  assert.match(found[0].message, /orders was unpublished, and the site still serves r1/);
  assert.match(found[1].message, /payments was unpublished, and its draft went from r1 to r0 \(no Markdown left\)/);
  t.close();
});

// A plugin release mid-run (worlds/obsidian/release.xml): the plugin as
// released, then a release whose charts changed, which the updater has the
// plugin load. A publication on its way finishes on the version it started
// on; one started after runs the new one. Stop after the server took the
// publish tells them apart: `cancelled` on the old chart, `stopped-watching`
// on the new one.
test('a plugin release mid-run: a publication on its way finishes on its version, the next one runs the new chart', async () => {
  const { execFileSync } = await import('node:child_process');
  const { readFileSync } = await import('node:fs');
  const dir = new URL('../worlds/obsidian/', import.meta.url).pathname;
  const derived = execFileSync('mise', ['exec', '--', 'sxml', 'xquery', 'release.xq'], { cwd: dir, encoding: 'utf8' });
  assert.equal(readFileSync(`${dir}release.xml`, 'utf8'), derived, 'release.xml is release.xq run on world.xml: run it again');

  const release = await loadWorld(`${dir}release.xml`);
  for (const driver of release.drivers) if (driver.chart === 'writer') driver.params = { ...driver.params, drives: false };
  // the site's deploys answered 40 minutes late: every build stays in flight
  const s = await Simulation.start(release, { seed: 1, journal: Array.from({ length: 20 }, () => ({ question: 'link site slow', value: 'late' })) });
  const operations = [];
  s.on('event', (e) => { if (e.type === 'operator') operations.push([e.action, e.application, e.migrated]); });
  await s.apply('link.condition', { link: 'site', condition: 'slow' });
  const act = (action, slug) => s.host.actor('phone.writer').send(action, slug ? {slug} : {});
  const told = async (slug) => (await s.host.actor('live-at-revision').context()).variables.told[slug]?.outcome;
  act('note.write', 'orders');
  act('note.publish', 'orders');
  await s.advance(5_000);
  s.host.actor('operator').send('release.ship', { charts: true });
  // each device's updater finds it at its own check and loads its charts into that device's plugin
  for (let waited = 0; !operations.some(([, application]) => application === 'phone.plugin') && waited < 3_600_000; waited += 60_000) await s.advance(60_000);
  assert.deepEqual(operations.find(([, application]) => application === 'phone.plugin'), ['deploy', 'phone.plugin', false], 'the phone\'s plugin loaded the release\'s charts, nothing migrated');
  assert.ok(operations.every(([action, , migrated]) => action === 'deploy' && migrated === false));
  act('note.write', 'payments');
  act('note.publish', 'payments');
  await s.advance(30_000);
  act('note.stop', 'orders');
  act('note.stop', 'payments');
  await s.advance(1_000);
  assert.equal(await told('orders'), 'cancelled', 'started before the release: the old chart');
  assert.equal(await told('payments'), 'stopped-watching', 'started after it: the new chart');
  s.close();
});

// "Images arrive whole": a note with its chart, published; the upload's
// answer lost once after the store kept every piece, so it is sent again.
test('a note\'s image goes to the site whole, also when an upload\'s answer is lost; a missing or partial one is a finding', async () => {
  const q = (condition) => `link phone.http ${condition}`;
  const { s, act, vars, findings } = await start([{ question: q('lossy'), value: 'lose' }]);
  await s.apply('link.condition', { link: 'phone.http', condition: 'lossy' });
  act('phone', 'note.write', 'orders');
  act('phone', 'note.attach', 'orders');
  act('phone', 'note.publish', 'orders');
  await s.advance(600_000);
  assert.deepEqual(await findings(), []);
  const { main, live } = await vars('site');
  const commit = main.find((c) => c.by === 'press');
  const images = commit.files.orders.images;
  assert.deepEqual(Object.keys(images), ['orders-chart.png']);
  assert.equal(images['orders-chart.png'].key, `news/orders/${images['orders-chart.png'].sha256}`);
  assert.deepEqual((await vars('blobs')).stored, { [images['orders-chart.png'].key]: { pieces: 3 } });
  assert.ok(live.orders, 'live');
  s.close();

  // the monitor itself: an image the note had missing, one not in the note, one stored in part
  const t = await Simulation.start(world, { seed: 1 });
  const monitor = t.host.actor('images-whole');
  const sha = (c) => c.repeat(64);
  monitor.send('pressed', { key: 'orders', revision: 'r1', images: { 'a.png': { sha256: sha('a') } } });
  monitor.send('pressed', { key: 'payments', revision: 'r2', images: { 'b.png': { sha256: sha('b') } } });
  monitor.send('pressed', { key: 'offers', revision: 'r3', images: { 'c.png': { sha256: sha('c') } } });
  monitor.send('blob', { key: 'k-b', received: 3, pieces: 3 });
  monitor.send('blob', { key: 'k-c', received: 2, pieces: 3 });
  monitor.send('commit', { key: 'c1', by: 'press', slugs: ['orders', 'payments', 'offers'],
    revisions: { orders: 'r1', payments: 'r2', offers: 'r3' },
    images: { orders: {}, payments: { 'b.png': { key: 'k-b', sha256: sha('b') }, 'x.png': { key: 'k-b', sha256: sha('b') } }, offers: { 'c.png': { key: 'k-c', sha256: sha('c') } } } });
  await t.advance(1_000);
  const found = (await t.host.actor('episode').context()).variables.findings;
  assert.deepEqual(found.map((f) => [f.key, f.message.replace(/.*, and /, '')]),
    [['orders', 'a.png is missing'], ['payments', 'x.png was not in the note'], ['offers', 'c.png is not stored whole (k-c)']]);
  t.close();
});

// "An update installs what it says, whole": a release whose publication
// chart does not compile, code or charts only, is refused on each device
// and leaves 1.0.0 installed; a download cut short is fetched again. Found
// by fuzz, fixed in updater.scxml: a code release went to installing
// without its charts compiled, and said "updated".
test('a release whose charts do not compile is never installed, code or charts only; a cut download is fetched again', async () => {
  for (const charts of [false, true]) {
    const s = await Simulation.start(world, { seed: 1, journal: [{ question: 'releases download', value: 'download.cut' }] });
    const reports = [];
    s.on('event', (e) => { if (e.type === 'step' && e.chart === 'installation' && e.event?.name === 'report') reports.push(e.event.data.state); });
    const corrupt = [];
    s.on('event', (e) => { if (e.type === 'step' && e.chart === 'updater' && e.event?.name === 'corrupt') corrupt.push(e.at); });
    s.host.actor('operator').send('release.ship', { charts, broken: true });
    await s.advance(120_000);
    assert.deepEqual((await s.host.actor('episode').context()).variables.findings, [], `charts only: ${charts}`);
    for (const device of ['phone', 'desktop'])
      assert.equal((await s.host.actor(`${device}.store`).context()).variables.installedVersion, '1.0.0', `${device}, charts only: ${charts}`);
    assert.ok(!reports.includes('updated') && reports.includes('failed'), `charts only: ${charts}: ${reports}`);
    assert.equal(corrupt.length, 1, 'the cut download was found corrupt once, then fetched again');
    s.close();
  }

  // the monitor itself
  const t = await Simulation.start(world, { seed: 1 });
  const monitor = t.host.actor('updates');
  const ok = { 'main.js': { sha256: 'm2', compiles: true }, 'publication.scxml': { sha256: 'p2', compiles: true } };
  monitor.send('updater', { key: 'phone', state: 'updated', version: '1.0.1', installed: '1.0.1', files: ok });
  monitor.send('updater', { key: 'phone', state: 'updated', version: '1.0.2', installed: '1.0.1', files: ok });
  monitor.send('updater', { key: 'desktop', state: 'updated', version: '1.0.1', installed: '1.0.1',
    files: { ...ok, 'publication.scxml': { sha256: 'p2', compiles: false } } });
  monitor.send('updater', { key: 'desktop', state: 'failed', version: '1.0.3', installed: '1.0.1', files: ok });
  await t.advance(1_000);
  const found = (await t.host.actor('episode').context()).variables.findings;
  assert.deepEqual(found.map((f) => [f.promise, f.key, f.message.replace(/^.*?, and /, '')]),
    [['updates-whole', 'phone', 'the device still has 1.0.1 installed'], ['updates-whole', 'desktop', 'publication.scxml does not compile, and it was installed']]);
  t.close();
});

// A device's access token expires: the publish is answered 401 once, the
// plugin asks its login actor for a fresh token, and the request is tried
// again and goes through.
test('an expired token is refreshed and the request tried again; the settings never say signed in without tokens', async () => {
  const { s, act, vars, findings } = await start();
  const steps = [];
  s.on('event', (e) => { if (e.type === 'step' && e.chart === 'exchange') steps.push(...e.entered); });
  act('phone', 'note.write', 'orders');
  await s.advance(1_000);
  s.host.actor('phone.oauth').send('expire');
  act('phone', 'note.publish', 'orders');
  await s.advance(600_000);
  assert.ok(steps.includes('refreshing'), 'a request found the token stale');
  assert.ok((await vars('site')).live.orders, 'the post went live on the fresh token');
  assert.deepEqual((await vars('phone.writer')).running, {}, 'the publication ended');
  assert.deepEqual(await findings(), []);
  s.close();

  // the monitor itself
  const t = await Simulation.start(world, { seed: 1 });
  const monitor = t.host.actor('signed');
  monitor.send('signed', { source: 'phone.browser', state: 'signed-in', login: 'dario' });
  monitor.send('tokens', { key: 'phone', held: false, fresh: false });
  monitor.send('signed', { source: 'desktop.browser', state: 'signed-in', login: 'dario' });
  monitor.send('signed', { source: 'phone.browser', state: 'signed-out' });
  monitor.send('signed', { source: 'phone.browser', state: 'signed-in', login: 'dario' });
  await t.advance(1_000);
  const found = (await t.host.actor('episode').context()).variables.findings;
  assert.deepEqual(found.map((f) => [f.promise, f.key]), [['signed-in-holds-tokens', 'phone']]);
  t.close();
});

// An image's pieces each move the upload on: the publication hears
// `image.progress` per piece under its request, before the answer.
test('each piece of an image the server takes reaches the publication as progress', async () => {
  const { s, act, findings } = await start();
  const progress = [];
  s.on('event', (e) => { if (e.type === 'step' && e.chart === 'publication' && e.event?.name === 'image.progress') progress.push(e.event.data); });
  act('phone', 'note.write', 'orders');
  act('phone', 'note.attach', 'orders');
  act('phone', 'note.publish', 'orders');
  await s.advance(600_000);
  // three pieces: their bytes, each further on, the last the whole image
  const total = progress[0]?.total;
  assert.deepEqual(progress.map((p) => [p.sent, p.total]), [[total / 3, total], [2 * total / 3, total], [total, total]]);
  assert.deepEqual(await findings(), []);
  s.close();
});

// "A stopped publication says what it did": the monitor alone.
test('Stop told cancelled after the server took that device\'s publish is a finding; before, or after another device\'s, is not', async () => {
  const t = await Simulation.start(world, { seed: 1 });
  const monitor = t.host.actor('stopped');
  const o = (data) => monitor.send(data.kind, data);
  o({ kind: 'pressed', key: 'orders', device: 'phone', revision: 'r1' });
  o({ kind: 'taken', key: 'orders', device: 'phone', revision: 'r1' });
  o({ kind: 'stopped', key: 'orders', device: 'phone', revision: 'r1' });
  o({ kind: 'outcome', key: 'orders', device: 'phone', outcome: 'cancelled' });
  o({ kind: 'pressed', key: 'payments', device: 'phone', revision: 'r2' });
  o({ kind: 'taken', key: 'payments', device: 'desktop', revision: 'r2' });
  o({ kind: 'stopped', key: 'payments', device: 'phone', revision: 'r2' });
  o({ kind: 'outcome', key: 'payments', device: 'phone', outcome: 'cancelled' });
  o({ kind: 'pressed', key: 'offers', device: 'phone', revision: 'r3' });
  o({ kind: 'taken', key: 'offers', device: 'phone', revision: 'r3' });
  o({ kind: 'stopped', key: 'offers', device: 'phone', revision: 'r3' });
  o({ kind: 'outcome', key: 'offers', device: 'phone', outcome: 'stopped-watching' });
  await t.advance(1_000);
  const found = (await t.host.actor('episode').context()).variables.findings;
  assert.deepEqual(found.map((f) => [f.promise, f.key]), [['stop-says-what-it-did', 'orders']]);
  t.close();
});

// Found by fuzz hanging: after the episode's budget, a world processor's
// observation to the ended episode raised error.communication, which its
// catch-all transition answered to no origin, raising error.execution, and
// so on, inside one macrostep: the world host never went idle. A world
// processor leaves errors to the trace.
test('a world processor that tells an ended episode goes on; its errors raise no others', { timeout: 30_000 }, async () => {
  const s = await Simulation.start(world, { seed: 1, fuzz: { horizon: 1_000 } });
  await s.advance(2_000);
  s.host.actor('phone.store').send('report', { state: 'checked' });
  s.host.actor('phone.oauth').send('forget', {});
  s.host.actor('phone.notices').send('notice', { message: 'hello' });
  await s.advance(1_000);
  const stats = await s.host.hostStats();
  for (const chart of ['installation', 'oauth', 'notices'])
    assert.ok(stats.charts.find((c) => c.name === chart).errorsExecution < 10, chart);
  s.close();
});

// login.js found(): the plugin reloaded as a sign-in finished. The old
// instance's token request is on its way when the new instance starts,
// signed out (the device held no tokens then); the old one stores the
// tokens when the answer comes, and the new one, told tokens.found, signs
// in with them.
test('a plugin reloaded as a sign-in finishes: the new instance is told tokens.found and signs in', async () => {
  const { s, act, vars, findings } = await start([{ question: 'phone reload while signing in', value: 'plugin.reload' }]);
  const operations = [];
  s.on('event', (e) => { if (e.type === 'operator') operations.push([e.action, e.application]); });
  const found = [];
  s.on('event', (e) => { if (e.type === 'step' && e.chart === 'login' && e.event?.name === 'tokens.found') found.push(e.exited.join(',') + '>' + e.entered.join(',')); });
  // what the new instance asked of the device's tokens: signed out from its start, no refresh
  const asked = [];
  s.on('event', (e) => { if (e.type === 'observation' && e.kind === 'forwarded' && e.data.link === 'phone.oauth' && operations.length) asked.push(e.data.request); });
  act('phone', 'account.sign-out');
  await s.advance(5_000);
  act('phone', 'account.sign-in');
  await s.advance(60_000);
  assert.deepEqual(operations, [['rebuild', 'phone.plugin']]);
  assert.ok(!asked.includes('refresh'), `started signed out, so nothing to refresh: ${asked}`);
  assert.equal(found.length, 1, 'the new instance heard tokens.found');
  assert.match(found[0], /signed-out>.*signed-in/);
  assert.equal((await vars('phone.oauth')).tokens, true);
  assert.deepEqual(await findings(), []);
  s.close();
});

// Found by fuzz in the world, fixed in browser.scxml and writer.scxml: a
// reload mid sign-in ended the publication in flight, and the world's
// plugin never picked it up again, so the writer heard nothing (a
// told-why finding). The plugin's main.js publishes each outbox entry
// again when it loads; the writer, standing for main.js, now does.
test('a plugin reloaded with a publication in flight publishes it again, and the writer is told how it went', async () => {
  // the site's answers 40 minutes late: the build is in flight when the plugin reloads
  const { s, act, vars, findings } = await start([{ question: 'phone reload while signing in', value: 'plugin.reload' },
    ...Array(20).fill({ question: 'link site slow', value: 'late' })]);
  await s.apply('link.condition', { link: 'site', condition: 'slow' });
  const seen = [];
  s.on('event', (e) => { if (e.type === 'observation' && e.data?.device === 'phone' && (e.kind === 'pressed' || e.kind === 'outcome')) seen.push(e.kind); });
  act('phone', 'note.write', 'orders');
  act('phone', 'note.publish', 'orders');
  await s.advance(5_000);
  act('phone', 'account.sign-in');
  await s.advance(60_000);
  assert.deepEqual(seen, ['pressed', 'pressed'], 'published again by the new instance');
  for (let i = 0; i < 40; i++) await s.advance(60_000);
  assert.deepEqual(seen, ['pressed', 'pressed', 'outcome']);
  assert.deepEqual((await vars('phone.writer')).running, {});
  assert.deepEqual(await findings(), []);
  s.close();
});

// "A writer waiting on publishing is told why within 30 minutes": the
// site's deploys answer 40 minutes late, so the build does not settle. The
// plugin's watching shows the server's reason, and the monitor is quiet;
// the plugin as released (plugin-0.1.0, which shows only "watching the
// website build") leaves the writer uninformed, which is the finding.
test('a writer whose post the site has not confirmed in half an hour is told why; a plugin that says nothing is a finding', async () => {
  // the prepare and the push go through (else the press, with nothing
  // pushed, rightly says failed at half an hour); the deploys come 40 minutes late
  const late = ['deliver', 'deliver', ...Array(40).fill('late')].map((value) => ({ question: 'link site slow', value }));
  const run = async (w) => {
    const s = await Simulation.start(w, { seed: 1, journal: late });
    await s.apply('link.condition', { link: 'site', condition: 'slow' });
    const waiting = [];
    s.on('event', (e) => { if (e.type === 'observation' && e.kind === 'waiting') waiting.push(e); });
    const act = (action, slug) => s.host.actor('phone.writer').send(action, slug ? {slug} : {});
    act('note.write', 'orders');
    act('note.publish', 'orders');
    for (let i = 0; i < 40; i++) await s.advance(60_000);
    const findings = (await s.host.actor('episode').context()).variables.findings;
    s.close();
    return { findings, waiting };
  };
  const now = await run(world);
  assert.deepEqual(now.findings.filter((f) => f.promise === 'told-why-within-30-minutes'), []);
  assert.ok(now.waiting.length > 0, 'the writer was told why');

  const release = await loadWorld(new URL('../worlds/obsidian/release.xml', import.meta.url).pathname);
  for (const driver of release.drivers) if (driver.chart === 'writer') driver.params = { ...driver.params, drives: false };
  const old = await run(release);
  assert.deepEqual(old.findings.map((f) => [f.promise, f.key]), [['told-why-within-30-minutes', 'orders']]);
});

test('denying the next sign-in is a service decision and is consumed once', async () => {
  const { s, act, vars } = await start([]);
  try {
    const command = s.commands().find(c => c.args.event === 'scenario.deny-next-sign-in' && c.args.actor === s.idOf('phone.oauth'));
    await s.apply(command.name, command.args);
    await assert.rejects(s.apply('processor.send', { actor: command.args.actor, event: 'forget' }), /unavailable/);
    act('phone', 'account.sign-out');
    await s.advance(1000);
    act('phone', 'account.sign-in');
    await s.settle();
    await s.advance(25000);
    assert.equal((await vars('phone.oauth')).tokens, false);
    assert.equal((await vars('phone.oauth')).denyNext, false);
    act('phone', 'account.sign-in');
    await s.settle();
    await s.advance(25000);
    assert.equal((await vars('phone.oauth')).tokens, true);
  } finally { s.close(); }
});

test('two approvals queued during a held browser choice deliver each callback once in order', async t => {
  const { s, vars } = await start();
  t.after(() => s.close());
  const actor = s.idOf('phone.browser');
  await s.apply('processor.take', { actor });
  const returned = [];
  s.on('event', e => {
    if (e.type === 'step' && e.chart === 'login' && e.event?.name === 'callback') returned.push(e.event.data.state);
  });
  const browser = s.host.actor('phone.browser');
  for (const state of ['first', 'second']) browser.send('approved', { code: 'code-' + state, state });
  await s.settle();
  assert.equal((await vars('phone.browser')).callbacks.length, 2);
  for (const state of ['first', 'second']) {
    assert.equal(s.questions.size, 1);
    const [question] = s.questions.values();
    await s.apply('choice.answer', { id: question.id, value: 'plugin.resume' });
    assert.equal(returned.at(-1), state);
  }
  assert.deepEqual(returned, ['first', 'second']);
  assert.equal(s.questions.size, 0);
  assert.deepEqual((await vars('phone.browser')).callbacks, []);
});

test('two devices downloading during a held decision receive their own selected bytes', async t => {
  const { s, vars } = await start();
  t.after(() => s.close());
  await s.apply('processor.take', { actor: s.idOf('releases') });
  const returned = [];
  s.on('event', e => {
    if (e.type === 'step' && e.chart === 'installation' && e.event?.name === 'file') returned.push([e.actor, e.event.data.bytes]);
  });
  for (const [device, sha256] of [['phone', 'm2'], ['desktop', 'm3']]) {
    s.host.actor(device + '.store').send('stage', { version: '1.0.2', name: 'main.js', sha256 });
    await s.settle();
  }
  assert.equal((await vars('releases')).asks.length, 2);
  for (const value of ['download.cut', 'download.whole']) {
    assert.equal(s.questions.size, 1);
    const [question] = s.questions.values();
    await s.apply('choice.answer', { id: question.id, value });
  }
  assert.deepEqual(returned, [[s.idOf('phone.store'), 'cut-m2'], [s.idOf('desktop.store'), 'm3']]);
  assert.equal(s.questions.size, 0);
  assert.deepEqual((await vars('releases')).asks, []);
});
