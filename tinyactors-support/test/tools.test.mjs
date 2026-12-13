// The tools as a client sees them: every answer kind of every tool checked
// against its output schema and its text (test/stack.mjs's checked(), which
// every s.tool() call runs), the maintainer's actions answered in every
// state, and deleting an issue, with the reports on their way to it.

import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { after, before, describe, it } from 'node:test';
import { checked, seen, sha, stack } from './stack.mjs';
import { TOOLS } from '../lib/tools.mjs';

const napi = 'tinyactors-dev/tinyactors-napi';
const report = { repo: napi, component: 'examples', kind: 'tooling', minutes: 20, commit: 'a1',
  title: 'mise run examples fails before mise run build',
  body: 'cannot find build/tinyactors.node when the examples run before the addon is built' };
const id = (n) => `tinyactors:tinyactors-napi:${n}`;
// a report about something else: its own words, so nothing matches it but itself
const fresh = (component, title) => ({ repo: napi, component, kind: 'tooling', minutes: 5, title, body: title });

describe('the tools: typed results, short text', () => {
  let s, ann, bob, cy;
  before(async () => {
    s = await stack();
    ann = (await s.signIn('code-ann')).access_token;
    bob = (await s.signIn('code-bob')).access_token;   // maintains tinyactors and tinyactors-napi
    cy = (await s.signIn('code-cy')).access_token;
  });
  after(async () => { await s.support.close(); });

  it('reads for anyone: skills, docs, projects, issues; refusals and errors are typed too', async () => {
    const skills = await s.tool(null, 'list_skills');
    assert.ok(skills.skills.length > 0);
    assert.equal((await s.tool(null, 'get_skill', { name: skills.skills[0].name })).name, skills.skills[0].name);
    assert.equal((await s.tool(null, 'get_skill', { name: 'nope' })).answer, 'refused');
    const using = await s.tool(null, 'get_skill', { name: 'using-tinyactors' });
    assert.equal(using.path, 'SKILL.md');
    assert.ok(using.files.includes('references/designing-actors.md'), 'get_skill lists the skill\'s files');
    for (const path of using.files) {
      const file = await s.tool(null, 'get_skill', { name: 'using-tinyactors', path });
      assert.equal(file.path, path);
      assert.match(file.text, /^# /);
    }
    const missing = await s.tool(null, 'get_skill', { name: 'using-tinyactors', path: 'references/nope.md' });
    assert.equal(missing.answer, 'refused');
    assert.ok(missing.valid.includes('references/pitfalls.md'));
    const hits = (await s.tool(null, 'search_docs', { query: 'actor' })).hits;
    if (hits.length) assert.equal((await s.tool(null, 'get_doc', { path: hits[0].path })).path, hits[0].path);
    assert.equal((await s.tool(null, 'get_doc', { path: 'docs/nope.md' })).answer, 'refused');
    const projects = (await s.tool(null, 'list_projects')).projects;
    const napiProject = projects.find((p) => p.repo === napi);
    assert.deepEqual(napiProject, { repoID: '1002', repo: napi, slug: 'tinyactors-napi', archived: false,
                                    components: napiProject.components, recentCommits: napiProject.recentCommits });
    // main's newest commits, newest first: the app's choices for mark_fixed
    assert.deepEqual(napiProject.recentCommits.map((c) => [c.sha, c.message]),
                     [['c2', 'docs(napi): the services guide'], ['c1', 'feat(napi): the application API']]);
    assert.equal(napiProject.recentCommits[0].url, `https://github.com/${napi}/commit/c2`);
    assert.ok(napiProject.recentCommits[0].at > napiProject.recentCommits[1].at);
    assert.ok(napiProject.components.includes('examples'));
    assert.deepEqual((await s.tool(null, 'known_issues', { state: 'all' })).issues, []);
    assert.equal((await s.tool(null, 'get_issue', { id: id(1) })).answer, 'refused');
    assert.match((await s.tool(null, 'get_issue', { id: 'napi#1' })).error, /not an issue identifier/);
    assert.match((await s.tool(null, 'no_such_tool')).error ?? '', /no tool/);
  });

  it('answers a report in every way it can: filed, counted, refused, failed, fixed, regressed', async () => {
    assert.equal((await s.tool(ann, 'report_issue', report)).answer, 'filed');
    const counted = await s.tool(cy, 'report_issue', report);
    assert.equal(counted.answer, 'counted');
    assert.match(checked('report_issue', counted), /^Counted on tinyactors:tinyactors-napi:1 \(2 reports\)/);
    const refused = await s.tool(ann, 'report_issue', { ...report, component: 'benches' });
    assert.match(checked('report_issue', refused), /^Refused: unknown component benches \(valid: .*examples/);
    s.catalog.failing = 1;   // the ledger refuses the filing of the next new issue
    const failed = await s.tool(ann, 'report_issue', { repo: napi, component: 'docs', kind: 'docs', title: 'quantum widgets render backwards',
                                                         body: 'zzz' });
    assert.equal(failed.answer, 'failed');
    s.github.commit(1001, 'm2', `fix(napi): examples build what they need\n\nFixes-issue: ${id(1)}`);
    await s.advance(600_000);
    assert.equal((await s.tool(cy, 'report_issue', { ...report, commit: 'a1' })).answer, 'fixed');
    s.github.commit(1001, 'm3', 'refactor(napi): the example runner');
    assert.equal((await s.tool(cy, 'report_issue', { ...report, commit: 'm3' })).answer, 'regressed');
  });

  it('answers a maintainer\'s action in every state, at once: done, or refused with why', async () => {
    const filed = await s.tool(ann, 'report_issue', fresh('src', 'Host.restore loses the clock offset'));
    const n = filed.id;
    assert.equal((await s.tool(ann, 'triage', { id: n, kind: 'api' })).answer, 'refused');   // not a maintainer
    assert.equal((await s.tool(bob, 'triage', { id: n, kind: 'api' })).answer, 'triaged');
    const started = Date.now();
    const again = await s.tool(bob, 'triage', { id: n });
    assert.equal(again.answer, 'refused');
    assert.match(again.reason, /is triaged: only a new issue is triaged/);
    assert.match((await s.tool(bob, 'close', { id: n })).reason, /only a fixed issue is closed/);
    assert.ok(Date.now() - started < 5000, 'no 10-second wait for an answer');
    assert.equal((await s.tool(bob, 'wontfix', { id: n, reason: 'works as designed' })).answer, 'wontfix');
    assert.match((await s.tool(bob, 'wontfix', { id: n, reason: 'again' })).reason, /only an open issue is declined/);
    assert.equal((await s.tool(ann, 'attach_workaround', { id: n, text: 'restore, then advance the clock' })).answer, 'noted');
    assert.equal((await s.tool(null, 'get_issue', { id: n })).state, 'wontfix');
    assert.equal((await s.tool(null, 'known_issues', { state: 'wontfix' })).issues[0].id, n);
    assert.ok(!(await s.tool(null, 'known_issues')).issues.some((i) => i.id === n), 'open is the default');
    assert.ok((await s.tool(ann, 'whoami')).login === 'ann');
  });

  it('deletes an issue for a maintainer: gone from every list and read, its files and its actor gone, its number kept, the ledger told', async () => {
    const filed = await s.tool(ann, 'report_issue', fresh('tools', 'buy cheap watches here'));
    const spam = filed.id;
    const file = Buffer.from('spam spam spam\n');
    const { put } = await s.attach(ann, spam, 'spam.log', 'text/plain', file);
    assert.equal(put.status, 201);
    const keys = () => [...s.blobs.objects.keys()].filter((k) => k.includes(`/${spam.split(':')[2]}/`));
    assert.equal(keys().length, 1);
    const before = s.catalog.records.length;
    assert.equal((await s.tool(ann, 'delete_issue', { id: spam })).answer, 'refused');   // not a maintainer
    const deleted = await s.tool(bob, 'delete_issue', { id: spam, reason: 'spam' });
    assert.equal(deleted.answer, 'deleted');
    assert.equal(checked('delete_issue', deleted), `Deleted ${spam}.`);
    assert.equal(keys().length, 0, 'its files are deleted at once');
    assert.ok(s.ended.some((d) => d?.deleted === spam), 'its actor ended');
    const record = s.catalog.records.at(-1);
    assert.deepEqual([record.kind, record.key, record.record.by, record.record.reason, record.record.title],
                     ['deleted', spam, 'bob', 'spam', 'buy cheap watches here']);
    assert.ok(s.catalog.records.length > before && s.catalog.records.some((r) => r.key === spam && r.kind === 'filed'),
              'the earlier records stay');
    assert.match((await s.tool(null, 'get_issue', { id: spam })).reason, /was deleted/);
    assert.ok(!(await s.tool(null, 'known_issues', { state: 'all' })).issues.some((i) => i.id === spam));
    assert.match((await s.tool(cy, 'report_issue', { ...fresh('tools', 'buy cheap watches here'), id: spam })).reason, /was deleted/);
    assert.match((await s.tool(bob, 'delete_issue', { id: spam })).reason, /was deleted/);
    const anew = await s.tool(cy, 'report_issue', fresh('tools', 'buy cheap watches here'));
    assert.equal(anew.answer, 'filed');
    assert.ok(Number(anew.id.split(':')[2]) > Number(spam.split(':')[2]), 'its number is not reused');
    assert.ok(!((await s.tool(ann, 'whoami')).sinceYourLastVisit ?? []).some((u) => u.id === spam), 'its reporters are not told');
  });

  it('does not lose a report on its way to an issue being deleted', async () => {
    const callerOf = (token) => s.gateway.caller(token, { peek: true });
    const [bobCaller, cyCaller] = [await callerOf(bob), await callerOf(cy)];
    // a delete while the issue's spawn is in flight is refused, and the report that made it is filed
    const next = Number((await s.tool(null, 'known_issues', { state: 'all' })).issues.map((i) => Number(i.n))
      .reduce((a, b) => Math.max(a, b), 0)) + 1;   // the newest issue's number, plus one (deleted ones are older)
    // the delete goes to the project just after the catalog answers it the report's candidates
    // (a few microtasks on: the answer is given once the processor's promise settles), so it
    // comes while the new issue's spawn is in flight
    const candidates = s.catalog.candidates.bind(s.catalog);
    let early;
    s.catalog.candidates = (query) => {
      s.catalog.candidates = candidates;
      early = Promise.resolve().then().then().then(() =>
        s.support.request(`project.${query.repoID}`, 'issue.delete', { repo: napi, n: next, caller: bobCaller }));
      return candidates(query);
    };
    const filed = await s.support.request('tracker', 'report', { ...fresh('lib', 'lib exports nothing for bun'), caller: cyCaller });
    early = await early;
    assert.equal(filed.event, 'filed');
    assert.equal(filed.data.id, id(next));
    assert.equal(early.event, 'refused');
    assert.match(early.data.reason, /still being filed/);
    // a report the model matches to an issue deleted before its answer comes is filed as new, not lost
    const target = filed.data.id;
    const [paraphrase, gone] = await Promise.all([
      s.support.request('tracker', 'report', { ...fresh('lib', 'bun finds no exports in lib'),
                                               body: 'lib exports nothing for bun', caller: cyCaller }),
      s.support.request('tracker', 'issue.delete', { repo: napi, n: next, caller: bobCaller }),
    ]);
    assert.equal(gone.event, 'deleted');
    assert.equal(paraphrase.event, 'filed');
    assert.notEqual(paraphrase.data.id, target);
    // a delete the ledger refuses is failed, and the issue is back where it was
    const kept = await s.tool(ann, 'report_issue', fresh('test', 'the node tests leak a host'));
    s.catalog.failing = 1;
    assert.equal((await s.tool(bob, 'delete_issue', { id: kept.id })).answer, 'failed');
    assert.equal((await s.tool(null, 'get_issue', { id: kept.id })).state, 'new');
    assert.ok((await s.tool(null, 'known_issues')).issues.some((i) => i.id === kept.id));
    assert.equal((await s.tool(cy, 'report_issue', fresh('test', 'the node tests leak a host'))).answer, 'counted');
  });

  it('gives each issue when it was filed and when it last changed, on the host\'s clock', async () => {
    const filed = await s.tool(ann, 'report_issue', fresh('lib', 'the convenience layer drops a handler\'s error'));
    const first = (await s.tool(null, 'get_issue', { id: filed.id }));
    assert.match(first.filed, /^\d{4}-\d\d-\d\dT/);
    assert.equal(first.updated, first.filed);
    await s.advance(600_000);   // ten minutes: an access token lasts an hour
    assert.equal((await s.tool(bob, 'triage', { id: filed.id, kind: 'api' })).answer, 'triaged');
    const later = await s.tool(null, 'get_issue', { id: filed.id });
    assert.equal(later.filed, first.filed, 'filed stays');
    assert.equal(Date.parse(later.updated) - Date.parse(first.filed), 600_000, 'updated is the triage\'s time');
    const listed = (await s.tool(null, 'known_issues')).issues.find((i) => i.id === filed.id);
    assert.deepEqual([listed.filed, listed.updated], [later.filed, later.updated], 'the index has them too');
  });

  it('links a fixing commit for a maintainer: what the trailer does, from new, triaged, regressed and fixed', async () => {
    const title = 'the services guide never says a service handler may return a promise';
    const filed = await s.tool(ann, 'report_issue', fresh('docs', title));
    const n = filed.id;
    const fix = 'f1e2d3c4b5a60718293a4b5c6d7e8f9012345678';
    s.github.commit(1002, fix, 'docs(napi): a service handler may return a promise');   // pushed without its trailer
    const refused = await s.tool(ann, 'mark_fixed', { id: n, commit: fix });
    assert.match(checked('mark_fixed', refused), /^Refused: only a maintainer of tinyactors-dev\/tinyactors-napi may mark_fixed/);
    assert.match((await s.tool(bob, 'mark_fixed', { id: n, commit: 'HEAD' })).reason, /not a commit: HEAD/);
    assert.match((await s.tool(bob, 'mark_fixed', { id: n, commit: 'deadbeef' })).reason,
                 /no commit deadbeef in tinyactors-dev\/tinyactors-napi/);
    const nowhere = await s.tool(bob, 'mark_fixed', { id: n, commit: fix, repo: 'tinyactors-dev/nope' });
    assert.ok(nowhere.valid.includes(napi), 'an unknown repository names the valid ones');
    assert.equal((await s.tool(null, 'get_issue', { id: n })).state, 'new', 'nothing changed');

    // a short sha resolves to the full one
    const fixed = await s.tool(bob, 'mark_fixed', { id: n, commit: fix.slice(0, 7), note: 'pushed without its trailer' });
    assert.deepEqual({ ...fixed, sinceYourLastVisit: undefined }, { answer: 'fixed', id: n, repo: napi, sha: fix,
      url: `https://github.com/${napi}/commit/${fix}`, commitRepo: napi, replaced: null, sinceYourLastVisit: undefined });
    assert.equal(checked('mark_fixed', fixed), `Fixed ${n} at f1e2d3c (${napi}).`);
    assert.deepEqual((await s.tool(null, 'get_issue', { id: n })).fix, { sha: fix, url: fixed.url, repoID: 1002 });
    const news = (await s.tool(ann, 'whoami')).sinceYourLastVisit ?? [];
    assert.ok(news.some((u) => u.id === n && u.state === 'fixed' && u.sha === fix), 'the reporter is told');
    const written = s.catalog.records.filter((r) => r.kind === 'fixed' && r.key === n).at(-1).record;
    assert.deepEqual([written.link, written.by, written.note, written.fixRepoID], ['manual', 'bob', 'pushed without its trailer', 1002]);

    // from fixed it replaces the fix: a monorepo commit fixes the release repository's issue
    const mono = 'a0b1c2d3e4f5061728394a5b6c7d8e9f0a1b2c3d';
    s.github.commit(1001, mono, 'docs: services return promises');
    const replaced = await s.tool(bob, 'mark_fixed', { id: n, commit: mono, repo: 'tinyactors-dev/tinyactors' });
    assert.equal(replaced.commitRepo, 'tinyactors-dev/tinyactors');
    assert.equal(replaced.replaced, fix);
    assert.equal(checked('mark_fixed', replaced), `Fixed ${n} at a0b1c2d (tinyactors-dev/tinyactors), replacing f1e2d3c.`);

    // a report from a commit that contains the fix: it came back, compared in the commit's repository
    s.github.commit(1001, 'b0c1d2e3f4a5061728394a5b6c7d8e9f0a1b2c3d', 'refactor: the guides');
    const back = await s.tool(cy, 'report_issue', { ...fresh('docs', title), commit: 'b0c1d2e3f4a5061728394a5b6c7d8e9f0a1b2c3d' });
    assert.equal(back.answer, 'regressed');
    assert.equal(back.fix, mono);

    // from regressed, linked again; then close works, and a closed issue is refused
    assert.equal((await s.tool(bob, 'mark_fixed', { id: n, commit: mono.slice(0, 10), repo: 'tinyactors' })).answer, 'fixed');
    assert.equal((await s.tool(bob, 'close', { id: n })).answer, 'closed');
    assert.match((await s.tool(bob, 'mark_fixed', { id: n, commit: fix })).reason, /is closed: only an open or fixed issue is marked fixed/);

    // from triaged; and a declined issue is refused
    const other = (await s.tool(ann, 'report_issue', fresh('examples', 'the chat-rooms example prints nothing on bun'))).id;
    assert.equal((await s.tool(bob, 'triage', { id: other, kind: 'error' })).answer, 'triaged');
    assert.equal((await s.tool(bob, 'mark_fixed', { id: other, commit: fix })).answer, 'fixed');
    const declined = (await s.tool(ann, 'report_issue', fresh('tools', 'the measure task needs a quiet machine'))).id;
    assert.equal((await s.tool(bob, 'wontfix', { id: declined, reason: 'by design' })).answer, 'wontfix');
    assert.match((await s.tool(bob, 'mark_fixed', { id: declined, commit: fix })).reason, /is wontfix: only an open or fixed issue/);
  });

  it('fails a link GitHub cannot answer, and changes nothing', async () => {
    const n = (await s.tool(ann, 'report_issue', fresh('src', 'a typed method rejects after close'))).id;
    s.github.faults['commit.get'] = 1;
    const failed = await s.tool(bob, 'mark_fixed', { id: n, commit: 'f1e2d3c4b5a60718293a4b5c6d7e8f9012345678' });
    assert.equal(failed.answer, 'failed');
    assert.equal(checked('mark_fixed', failed), 'Failed: GitHub could not be asked about the commit: try again. Try again.');
    assert.equal((await s.tool(null, 'get_issue', { id: n })).state, 'new');
  });

  it('the news: read by anyone, written by maintainers of tinyactors-dev/tinyactors, published through the press', async () => {
    const note = readFileSync(new URL('./fixtures/news/hibernating-carts.md', import.meta.url), 'utf8');
    const slug = 'hibernating-carts';
    assert.deepEqual((await s.tool(null, 'list_news')).posts, []);
    assert.equal((await s.tool(ann, 'save_news', { slug, markdown: note })).answer, 'refused');
    const saved = await s.tool(bob, 'save_news', { slug, markdown: note });
    assert.equal(saved.answer, 'saved');
    assert.equal(saved.problems.length, 3);
    assert.match(checked('save_news', saved), /^Saved hibernating-carts \[draft\] at revision [0-9a-f]{16}\.\n3 problems: line 5: the mood image carts-at-rest.jpg is not uploaded/);
    // a draft is a maintainer's: anyone else sees no post
    assert.deepEqual((await s.tool(null, 'list_news')).posts, []);
    assert.equal((await s.tool(null, 'get_news', { slug })).answer, 'refused');
    assert.equal((await s.tool(ann, 'preview_news', { slug })).answer, 'refused');
    assert.equal((await s.tool(bob, 'list_news')).posts[0].state, 'draft');
    const png = (text) => Buffer.concat([Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]), Buffer.from(text)]);
    const jpeg = (text) => Buffer.concat([Buffer.from([0xff, 0xd8, 0xff, 0xe0]), Buffer.from(text)]);
    for (const name of ['cart-states.png', 'carts-at-rest.jpg', 'memory-by-population.png']) {
      const type = name.endsWith('.jpg') ? 'image/jpeg' : 'image/png';
      const bytes = type === 'image/jpeg' ? jpeg(name) : png(name);
      const slot = await s.tool(bob, 'upload_news_image', { slug, name, type, size: bytes.length, sha256: sha(bytes) });
      assert.equal(slot.answer, 'upload.opened');
      const link = new URL(slot.uploadURL);
      assert.equal(link.pathname, `/api/news/${slug}/images/${name}`);
      const put = await s.gateway.newsImage({ slug, name, query: Object.fromEntries(link.searchParams), chunks: [bytes] });
      assert.equal(put.status, 200, JSON.stringify(put));
      assert.equal(put.result.answer, 'image.saved');
    }
    const refusedSlot = await s.tool(bob, 'upload_news_image', { slug, name: 'big.png', type: 'image/png', size: 6e6, sha256: sha('x') });
    assert.match(refusedSlot.reason, /at most 5242880 bytes/);
    const post = await s.tool(bob, 'get_news', { slug });
    assert.equal(post.answer, 'post');
    assert.deepEqual(post.problems, []);
    assert.equal(post.markdown, note);
    const preview = await s.tool(bob, 'preview_news', { slug });
    assert.equal(preview.ok, true);
    assert.equal(checked('preview_news', preview), 'The card shows "Shopping carts that sleep between clicks" whole, with memory-by-population.png.');
    assert.equal((await s.tool(bob, 'publish_news', { slug, revision: 'nope' })).answer, 'refused');
    const publishing = await s.tool(bob, 'publish_news', { slug, revision: post.revision });
    assert.equal(publishing.answer, 'publishing');
    await s.idle();
    const live = await s.tool(null, 'get_news', { slug });
    assert.equal(live.state, 'published');
    assert.equal(live.markdown, undefined);
    assert.equal((await s.tool(null, 'list_news')).posts.length, 1);
    assert.equal((await s.tool(bob, 'publish_news', { slug, revision: post.revision })).answer, 'already.published');
    assert.equal((await s.tool(bob, 'unpublish_news', { slug })).answer, 'unpublishing');
    await s.idle();
    assert.equal((await s.tool(bob, 'get_news', { slug })).state, 'draft');
  });

  it('the repository browser: repositories, branches, commits and what came since; a private repository for its maintainers only', async () => {
    const repos = await s.tool(null, 'list_repositories');
    assert.equal(repos.repositories[0].repo, napi, 'the most recently pushed first');
    assert.equal(checked('list_repositories', repos).split('\n')[0], `${napi}, pushed 2026-11-03`);
    s.github.privateRepos.add(1003);
    assert.ok(!(await s.tool(ann, 'list_repositories')).repositories.some((r) => r.repo === 'tinyactors-dev/scxmljs'), 'not to others');
    s.github.maintainers.dee = [1003];
    const dee = (await s.signIn('code-dee')).access_token;
    assert.ok((await s.tool(dee, 'list_repositories')).repositories.find((r) => r.repo === 'tinyactors-dev/scxmljs').private, 'to its maintainer');
    assert.equal((await s.tool(null, 'list_branches', { repo: 'scxmljs' })).answer, 'refused');
    s.github.privateRepos.clear();

    const branches = await s.tool(null, 'list_branches', { repo: 'tinyactors-napi' });
    assert.equal(branches.repo, napi, 'a repository by its name alone');
    assert.deepEqual(branches.branches.map((b) => b.name),
      ['feat/ask-timeout', 'fix/restore-clock', 'main', 'docs/capacity', 'chore/pins', 'spike/workers'], 'the most recently committed first');
    assert.equal(branches.defaultBranch, 'main');
    assert.match(checked('list_branches', branches), /^tinyactors-dev\/tinyactors-napi: 6 branches\.\nfeat\/ask-timeout: feat\(napi\): an ask times out/);
    const unknown = await s.tool(null, 'list_branches', { repo: 'nope' });
    assert.equal(unknown.answer, 'refused');
    assert.ok(unknown.valid.includes(napi));

    s.github.push(1002, 'feat/live', 'l1', 'feat(napi): one', '2026-11-04T08:00:00.000Z');
    s.github.push(1002, 'feat/live', 'l2', 'feat(napi): two', '2026-11-04T09:00:00.000Z');
    const commits = await s.tool(null, 'list_commits', { repo: napi, branch: 'feat/live' });
    assert.deepEqual(commits.commits.map((c) => c.sha), ['l2', 'l1'], 'newest first');
    assert.equal(commits.truncated, false);
    s.github.push(1002, 'feat/live', 'l3', 'feat(napi): three', '2026-11-04T10:00:00.000Z');
    const since = await s.tool(null, 'list_commits', { repo: napi, branch: 'feat/live', since: 'l2' });
    assert.deepEqual(since.commits.map((c) => c.sha), ['l3'], 'only what came after since');
    assert.equal(since.head, 'l3');
    const none = await s.tool(null, 'list_commits', { repo: napi, branch: 'feat/live', since: 'l3' });
    assert.equal(checked('list_commits', none), `No new commits on ${napi} feat/live; ask again in 0 s.`);
    const rewritten = await s.tool(null, 'list_commits', { repo: napi, branch: 'feat/live', since: 'gone' });
    assert.equal(rewritten.truncated, true, 'a since that is not there: the newest, marked');
    assert.equal(rewritten.commits.length, 3);
    const nope = await s.tool(null, 'list_commits', { repo: napi, branch: 'nope' });
    assert.equal(nope.answer, 'refused');
    assert.ok(nope.valid.includes('feat/live'), 'a branch that is not there: the ones that are');
    // "tail napi": the repository as a person names it, its default branch
    const tail = await s.tool(null, 'list_commits', { repo: 'napi' });
    assert.deepEqual([tail.repo, tail.branch], [napi, 'main']);
    const restore = await s.tool(null, 'list_commits', { repo: 'https://github.com/tinyactors-dev/tinyactors-napi', branch: 'fix/restore-clock' });
    assert.equal(restore.commits[0].subject, 'fix(napi): a restored clock keeps its offset');
    assert.match(restore.commits[0].body, /^Host\.restore read the clock \*\*before\*\*[^]*Co-Authored-By: Ann <ann@example\.com>$/, 'the body, whole');
    assert.equal((await s.tool(null, 'list_commits', { repo: 'tinyactors' })).repo, 'tinyactors-dev/tinyactors', 'a whole name before a part');
    assert.equal((await s.tool(null, 'list_commits', { repo: 'dev' })).answer, 'refused', 'a part every repository has');
    s.github.faults['commits.list'] = 1;
    const failed = await s.tool(null, 'list_commits', { repo: napi, branch: 'main' });
    assert.equal(failed.answer, 'failed');
    assert.equal(failed.retryAfter, 120);
  });

  it('reached every tool, and the answer kinds the rules name', () => {
    assert.deepEqual(Object.keys(TOOLS).filter((name) => !seen[name] && !['attach_file', 'get_attachment'].includes(name)), []);
    for (const kind of ['filed', 'counted', 'fixed', 'regressed', 'refused', 'failed'])
      assert.ok(seen.report_issue.has(kind), `report_issue answered ${kind}`);
    assert.ok(Object.values(seen).some((kinds) => kinds.has('error')), 'an error');
    assert.ok(sha);
  });
});

describe('attachments by role, and roles asked again', () => {
  let s;
  const day = 24 * 3600 * 1000;
  before(async () => { s = await stack(); });
  after(async () => { await s.support.close(); });
  const token = async (code) => (await s.signIn(code)).access_token;
  const webm = (size) => { const b = Buffer.alloc(size, 7); b.set([0x1a, 0x45, 0xdf, 0xa3]); return b; };

  it('takes 1 MiB from someone who does not maintain the repository, refuses a byte more, and lets it go after 7 days', async () => {
    const ann = await token('code-ann'), dee = await token('code-dee'), bob = await token('code-bob');
    const filed = await s.tool(ann, 'report_issue', report);
    const who = await s.tool(dee, 'whoami');
    assert.equal(who.quota.maxFileBytes, 1048576);
    assert.equal(who.quota.retentionDays, 7);
    // dee neither reported it nor maintains tinyactors-napi
    const fits = await s.attach(dee, filed.id, 'fits.log', 'text/plain', Buffer.alloc(1048576, 'a'));
    assert.equal(fits.put.status, 201);
    const over = await s.attach(dee, filed.id, 'over.log', 'text/plain', Buffer.alloc(1048577, 'a'));
    assert.equal(over.slot.answer, 'refused');
    assert.match(over.slot.reason, /1048576 bytes/);

    // bob maintains it: ten files, then an eleventh of 30 MB, none of them expiring
    for (let n = 0; n < 10; n++)
      assert.equal((await s.attach(bob, filed.id, `bob-${n}.log`, 'text/plain', Buffer.from(`line ${n}\n`))).put.status, 201);
    const large = await s.attach(bob, filed.id, 'run.webm', 'video/webm', webm(30 * 1024 * 1024));
    assert.equal(large.put.status, 201, JSON.stringify(large.slot));
    const read = await s.tool(bob, 'get_issue', { id: filed.id });
    assert.equal(read.attachments.length, 12);
    const deeFile = read.attachments.find((a) => a.name === 'fits.log');
    assert.equal(Date.parse(deeFile.expires) - s.support.wallNow(), 7 * day);
    assert.ok(read.attachments.filter((a) => a.name !== 'fits.log').every((a) => a.expires === null));
    assert.equal(read.attachments.find((a) => a.name === 'run.webm').size, 30 * 1024 * 1024);
    const deeKeys = s.blobs.keys().length;

    await s.advance(7 * day + 1000);
    const later = await s.tool(await token('code-bob'), 'get_issue', { id: filed.id });
    assert.equal(later.attachments.length, 11, 'dee\'s file is gone from the issue');
    assert.ok(!later.attachments.some((a) => a.name === 'fits.log'));
    assert.equal(s.blobs.keys().length, deeKeys - 1, 'and its bytes from the store');
    await s.advance(365 * day);
    assert.equal((await s.tool(await token('code-bob'), 'get_issue', { id: filed.id })).attachments.length, 11, 'a maintainer\'s files stay');
  });

  // Found by verify fuzz (tinyactors-verify/worlds/attachments): a file's
  // `attached` record the ledger refused was dropped, so get_issue never
  // listed a file the server had answered 201 for and attached.
  it('writes a file\'s record again when the ledger refuses it: get_issue lists the file', async () => {
    const t = await stack();
    const ann = (await t.signIn('code-ann')).access_token;
    const filed = await t.tool(ann, 'report_issue', report);
    t.catalog.failing = 1;   // the next append, the file's `attached`, is refused
    const put = await t.attach(ann, filed.id, 'payments.log', 'text/plain', Buffer.from('charge declined\n'));
    assert.equal(put.put.status, 201, JSON.stringify(put.slot));
    await t.advance(1000);
    assert.equal((await t.tool(ann, 'get_issue', { id: filed.id })).attachments.length, 0, 'refused: not in the catalog yet');
    await t.advance(31_000);
    assert.deepEqual((await t.tool(ann, 'get_issue', { id: filed.id })).attachments.map((a) => a.name), ['payments.log']);
    await t.support.close();
  });

  it('asks GitHub again on whoami: a role given or taken shows at once, and a GitHub that fails keeps the roles', async () => {
    const cy = await token('code-cy');
    assert.deepEqual((await s.tool(cy, 'whoami')).maintainerOf, []);
    s.github.maintainers.cy = [1002];
    const now = await s.tool(cy, 'whoami');
    assert.equal(now.maintainerOf.length, 1, JSON.stringify(now.maintainerOf));
    s.github.faults.permissions = 1;
    assert.deepEqual((await s.tool(cy, 'whoami')).maintainerOf, now.maintainerOf, 'GitHub down: the roles it had');
    delete s.github.maintainers.cy;
    assert.deepEqual((await s.tool(cy, 'whoami')).maintainerOf, []);
  });
});
