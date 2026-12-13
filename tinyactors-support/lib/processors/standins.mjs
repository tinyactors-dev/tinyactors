// Stand-ins for the processors that reach outside: GitHub and Jev. The
// tests use them, and so does a server with no GitHub App configured (fake
// repositories and a login that lets you pick who you are). A stand-in is
// `(event, data) => {event, data}` (the answer), null (a failed send) or
// 'silent' (never answered); lib/processors/index.mjs makes it an
// I/O processor.

import { createHash } from 'node:crypto';
import { convert } from '../news/markdown.mjs';
import { author, parseKey } from '../news/post.mjs';
import { splitMessage } from './github.mjs';

export class FakeGitHub {
  constructor() {
    this.repos = [
      { id: 1001, name: 'tinyactors-dev/tinyactors', archived: false },
      { id: 1002, name: 'tinyactors-dev/tinyactors-napi', archived: false },
      { id: 1003, name: 'tinyactors-dev/scxmljs', archived: false },
    ];
    this.dirs = {
      1001: ['docs', 'mise', 'tinyactors-core', 'tinyactors-cpython', 'tinyactors-napi', 'website'],
      1002: ['docs', 'examples', 'lib', 'src', 'test', 'tools'],
      1003: ['conformance', 'examples', 'packages', 'site'],
    };
    // each repository's main, oldest first
    this.commits = {
      1001: [{ sha: 'a1', message: 'chore: the first commit' }],
      1002: [{ sha: 'c1', message: 'feat(napi): the application API' },
             { sha: 'c2', message: 'docs(napi): the services guide' }],
      1003: [{ sha: 's1', message: 'feat: the explorer' }],
    };
    // the branches beside main, each oldest first, a commit's time given (main's is FakeGitHub.at of its place)
    this.branches = {
      1002: { 'feat/ask-timeout': [{ sha: 'b1', message: 'feat(napi): an ask times out', at: '2026-11-03T09:00:00.000Z' }],
              'fix/restore-clock': [{ sha: 'b2', message: 'fix(napi): a restored clock keeps its offset\n\n' +
                'Host.restore read the clock **before** the offset was set, so the first\n' +
                'deadline after a restore came early by the snapshot\'s age.\n\n' +
                '- set `ticks_offset` first\n- then advance the clocks\n\n' +
                'See [the snapshot guide](https://tinyactors.dev/guides/snapshots/).\n\n' +
                'Fixes-issue: tinyactors:tinyactors-napi:7\nCo-Authored-By: Ann <ann@example.com>',
                at: '2026-11-02T12:00:00.000Z' }],
              'docs/capacity': [{ sha: 'b3', message: 'docs(napi): the capacity guide\'s numbers', at: '2026-10-30T08:00:00.000Z' }],
              'chore/pins': [{ sha: 'b4', message: 'chore(napi): move the pins', at: '2026-10-20T08:00:00.000Z' }],
              'spike/workers': [{ sha: 'b5', message: 'spike: a host per worker', at: '2026-10-10T08:00:00.000Z' }] },
    };
    this.privateRepos = new Set();   // ids GitHub calls private
    this.users = { 'code-ann': { id: 501, login: 'ann' }, 'code-bob': { id: 502, login: 'bob' },
                   'code-cy': { id: 503, login: 'cy' },
                   'code-dee': { id: 504, login: 'dee' } };
    this.maintainers = { bob: [1001, 1002] };
    this.faults = {};     // event -> how many calls fail with 503 and Retry-After
    this.calls = {};
  }

  commit(repoID, sha, message) { this.commits[repoID].push({ sha, message }); }
  // a commit on a branch other than main (a new branch when it has none)
  push(repoID, branch, sha, message, at) { ((this.branches[repoID] ??= {})[branch] ??= []).push({ sha, message, at }); }
  // a branch's commits, oldest first, each with its time
  #history(repoID, branch) {
    if (branch === 'main') return this.commits[repoID].map((c, i) => ({ ...c, at: FakeGitHub.at(i) }));
    return this.branches[repoID]?.[branch] ?? null;
  }
  // a commit's time: an hour after the one before it, from 2026-11-01
  static at(index) { return new Date(Date.UTC(2026, 10, 1) + index * 3600e3).toISOString(); }
  etag() { return createHash('sha256').update(JSON.stringify(this.repos)).digest('hex').slice(0, 12); }

  processor = (event, data) => {
    this.calls[event] = (this.calls[event] ?? 0) + 1;
    if (this.faults[event] > 0) { this.faults[event]--; return { event: 'github.unavailable', data: { retryAfter: 120 } }; }
    switch (event) {
      case 'repos.list':
        return data.etag === this.etag()
          ? { event: 'repos.unchanged', data: {} }
          : { event: 'repos.listed', data: { repos: this.repos, etag: this.etag() } };
      case 'contents.list': return { event: 'contents', data: { dirs: this.dirs[data.repoID] } };
      case 'commits.since': {
        const all = this.commits[data.repoID];
        const from = data.sha === null ? 0 : all.findIndex((c) => c.sha === data.sha) + 1;
        const commits = all.slice(from).map((c) => ({ ...c, url: `https://github.com/${this.name(data.repoID)}/commit/${c.sha}` }));
        const recent = all.map((c, i) => ({ sha: c.sha, message: c.message.split('\n')[0],
          url: `https://github.com/${this.name(data.repoID)}/commit/${c.sha}`, at: FakeGitHub.at(i) })).reverse().slice(0, 10);
        return { event: 'commits', data: { commits, recent } };
      }
      case 'compare': {   // GET /repos/{o}/{r}/compare/{base}...{head}: where head is relative to base
        const shas = this.commits[data.repoID].map((c) => c.sha);
        const base = shas.indexOf(data.base), head = shas.indexOf(data.head);
        if (base < 0 || head < 0) return null;       // 404: a commit GitHub does not have
        return { event: 'compared', data: { status: head > base ? 'ahead' : head === base ? 'identical' : 'behind' } };
      }
      case 'commit.get': {   // GET /repos/{o}/{r}/commits/{sha}: a short sha resolves when it names one commit
        const found = this.commits[data.repoID].filter((c) => c.sha.startsWith(data.sha));
        if (found.length !== 1) return { event: 'commit.unknown', data: { sha: data.sha, repo: this.name(data.repoID) } };
        return { event: 'commit.found', data: { sha: found[0].sha, url: `https://github.com/${this.name(data.repoID)}/commit/${found[0].sha}`,
                                          repo: this.name(data.repoID) } };
      }
      case 'repos.browse':   // GET /installation/repositories, with what a tile shows
        return { event: 'repos.browsed', data: { repos: this.repos.map((r) => {
          const pushed = Object.keys({ main: 1, ...this.branches[r.id] }).map((b) => this.#history(r.id, b).at(-1)?.at ?? '').sort().at(-1);
          return { ...r, description: `the ${r.name.split('/')[1]} repository`, private: this.privateRepos.has(r.id), defaultBranch: 'main',
                   pushedAt: pushed || null, language: 'C' };
        }) } };
      case 'branches.list': {   // GraphQL: refs/heads/, the most recently committed first
        const names = ['main', ...Object.keys(this.branches[data.repoID] ?? {})];
        const branches = names.map((name) => {
          const head = this.#history(data.repoID, name).at(-1);
          return { name, sha: head.sha, message: head.message.split('\n')[0], author: 'ann', at: head.at };
        }).sort((a, b) => b.at.localeCompare(a.at));
        return { event: 'branches', data: { defaultBranch: 'main', total: branches.length, branches } };
      }
      case 'commits.list': {   // GET /repos/{o}/{r}/commits?sha=<branch>, If-None-Match
        const history = this.#history(data.repoID, data.branch);
        if (!history) return { event: 'branch.unknown', data: {} };
        const etag = createHash('sha256').update(JSON.stringify(history)).digest('hex').slice(0, 12);
        if (data.etag === etag) return { event: 'commits.unchanged', data: {} };
        const commits = history.slice(-data.count).reverse().map((c) => ({ ...splitMessage(c.message), sha: c.sha, author: 'ann',
          at: c.at, url: `https://github.com/${this.name(data.repoID)}/commit/${c.sha}` }));
        return { event: 'commits.listed', data: { commits, etag } };
      }
      case 'user.exchange': {   // POST /login/oauth/access_token, then GET /user; the token is dropped
        const user = this.users[data.code];
        return user ? { event: 'user.identified', data: user } : null;
      }
      case 'permissions':   // GET /repos/{o}/{r}/collaborators/{user}/permission, for each repository
        return { event: 'permissions', data: { maintainerOf: this.maintainers[data.login] ?? [] } };
    }
    return null;
  };

  name(repoID) { return this.repos.find((r) => r.id === repoID).name; }
}

// Jev, TypeSafe's decision model (POST /v1/decisions): given a state and
// typed questions, it picks among the options with probabilities. This
// stand-in decides by word overlap, deterministically, and answers in
// Jev's shape: {model, answers: {key: {type: 'choice', choice,
// confidence, probabilities}}}. Faults: `unavailable` calls answer
// decide.unavailable (a 503), `silent` calls are never answered.
export class FakeJev {
  constructor() { this.requests = []; this.answers = []; this.unavailable = 0; this.silent = 0; }

  processor = (event, data) => {
    if (event !== 'decide') return null;
    this.requests.push(data);
    if (this.unavailable > 0) { this.unavailable--; return { event: 'decide.unavailable', data: { retryAfter: 5 } }; }
    if (this.silent > 0) { this.silent--; return 'silent'; }
    const answers = {};
    for (const [key, q] of Object.entries(data.questions)) {
      answers[key] = key === 'duplicate' ? this.#duplicate(data.state, q) : this.#kind(data.state, q);
    }
    this.answers.push(answers);
    return { event: 'decided', data: { model: 'typesafe/jev-1.14-20261102', answers } };
  };

  // How much of the report the candidate's words cover (and the other way
  // round), against a fixed score for "new".
  #duplicate(state, q) {
    const mine = bag(state.report.title + ' ' + state.report.body);
    const scores = { new: 0.3 };
    for (const p of state.issues) {
      const theirs = bag(p.title + ' ' + p.excerpt);
      const shared = [...mine].filter((w) => theirs.has(w)).length;
      scores[p.id] = shared / Math.min(mine.size, theirs.size || 1) * (p.component === state.report.component ? 1 : 0.6);
    }
    return choice(q.criteria, scores, 10);
  }

  #kind(state, q) {
    const text = (state.report.title + ' ' + state.report.body).toLowerCase();
    const cues = { docs: /\b(docs?|readme|guide|link|documented)\b/, error: /\b(error|message|unclear|misleading|stack)\b/,
                   tooling: /\b(mise|task|build|test|slow|flaky|fails?)\b/, api: /\b(api|method|returns?|throws?)\b/,
                   environment: /\b(container|network|proxy|permission|install)\b/ };
    const scores = Object.fromEntries(Object.keys(q.criteria).map((k) => [k, cues[k]?.test(text) ? 1 : 0]));
    return choice(q.criteria, scores, 3);
  }
}

const STOP = new Set(['the', 'and', 'for', 'with', 'that', 'this', 'when', 'from', 'are', 'not', 'but', 'its', 'has', 'have']);
function bag(text) {
  return new Set(String(text).toLowerCase().replace(/[^a-z0-9 ]+/g, ' ').split(' ').filter((w) => w.length > 2 && !STOP.has(w)));
}

// A softmax over the options' scores: Jev's choice, confidence and probabilities.
function choice(criteria, scores, sharpness) {
  const keys = Object.keys(criteria);
  const weights = keys.map((k) => Math.exp(sharpness * (scores[k] ?? 0)));
  const total = weights.reduce((a, b) => a + b, 0);
  const probabilities = Object.fromEntries(keys.map((k, i) => [k, Math.round(weights[i] / total * 1000) / 1000]));
  const best = keys.reduce((a, b) => (probabilities[b] > probabilities[a] ? b : a));
  return { type: 'choice', choice: best, confidence: probabilities[best], probabilities };
}

// Object storage (R2 in production): the gateway streams uploads into it,
// the charts delete and ask for signed download links. Bytes never reach

// The site processor's stand-in: the website as a map of live pages. A
// build converts each post as the real one does (lib/news/markdown.mjs);
// `faults` makes a step fail: {build: [problems], push: n refusals,
// deploy: n failures, verify: n answers of the old site}; `hold` keeps a
// step's answer until `release()` (a build in flight).
export class FakeSite {
  constructor() {
    this.main = [];          // the commits pushed: {subject, author, files}
    this.live = {};          // slug -> title, as the site serves it
    this.files = {};         // slug -> {xml, images: [names]} on the pushed main
    this.pending = null;     // the prepared build: {commit, files}
    this.faults = {};
    this.calls = [];
    this.held = null;
  }

  hold() { this.held = []; }
  release() { const held = this.held ?? []; this.held = null; for (const go of held) go(); }

  #answer(answer) {
    if (!this.held) return answer;
    return new Promise((resolve) => this.held.push(() => resolve(answer)));
  }

  #fail(step) { if (this.faults[step] > 0) { this.faults[step]--; return true; } return false; }

  processor = async (event, data) => {
    this.calls.push(event);
    switch (event) {
      case 'site.prepare': {
        if (this.faults.build) {
          const problems = this.faults.build; delete this.faults.build;
          return this.#answer({ event: 'site.refused', data: { stage: 'build', problems } });
        }
        const files = {};
        const problems = [];
        for (const job of data.jobs) {
          if (job.action === 'unpublish') { files[job.slug] = null; continue; }
          const converted = convert(job.markdown, { slug: parseKey(job.slug).slug, date: job.day, author: author(job.author ?? job.writer),
            images: Object.fromEntries(job.images.map((i) => [i.name, i])), sections: job.sections });
          if (converted.problems.length) problems.push(...converted.problems.map((p) => ({ slug: job.slug, ...p })));
          files[job.slug] = { xml: converted.xml, images: job.images.map((i) => i.name), title: job.title };
        }
        if (problems.length) return this.#answer({ event: 'site.refused', data: { stage: 'convert', problems } });
        const changed = Object.keys(files).some((slug) => JSON.stringify(files[slug]) !== JSON.stringify(this.files[slug] ?? null));
        if (!changed) return this.#answer({ event: 'site.unchanged', data: { commit: this.main.at(-1)?.commit ?? null } });
        this.pending = { commit: `c${this.main.length + 1}`, subject: data.commit.subject, author: data.commit.author, files };
        return this.#answer({ event: 'site.prepared', data: { commit: this.pending.commit } });
      }
      case 'site.push': {
        if (this.#fail('push')) return this.#answer({ event: 'site.refused', data: { stage: 'push', problems: [{ line: 0, message: 'the push was refused twice' }] } });
        const build = this.pending;
        this.pending = null;
        this.main.push(build);
        for (const [slug, file] of Object.entries(build.files)) { if (file) this.files[slug] = file; else delete this.files[slug]; }
        // pushed, and the answer lost on its way back (faults.pushLost)
        if (this.#fail('pushLost')) return null;
        return this.#answer({ event: 'site.pushed', data: { commit: build.commit } });
      }
      case 'site.deploy': {
        if (this.#fail('deploy')) return this.#answer({ event: 'site.refused', data: { stage: 'deploy', problems: [{ line: 0, message: 'wrangler: 500' }] } });
        this.live = Object.fromEntries(Object.entries(this.files).map(([slug, f]) => [slug, f.title]));
        return this.#answer({ event: 'site.deployed', data: {} });
      }
      case 'site.verify': {
        const stale = this.#fail('verify');
        const results = data.checks.map((c) => {
          const there = !stale && Object.prototype.hasOwnProperty.call(this.live, c.slug);
          return { slug: c.slug, ok: c.present ? there : !there, status: there ? 200 : 404 };
        });
        return this.#answer({ event: 'site.verified', data: { results } });
      }
    }
    return null;
  };
}
