// The repository browser's reads: the installation's repositories, a
// repository's branches, a branch's newest commits. They decide nothing and
// wake no actor, so the gateway asks GitHub for them directly, through the
// github processor's read events (lib/processors/github.mjs), and keeps each
// answer for a while: every viewer of a branch polls it, and one request a
// few seconds serves them all. A branch's commits are asked again with the
// last answer's ETag, so a poll that finds nothing new is GitHub's 304, which
// does not count against the App's rate limit.
//
// Who sees what: a public repository, anyone; a private one, a signed-in
// maintainer of it (whoami's maintainerOf), as GitHub would show it.

export const COMMITS = 30;        // a branch's newest commits, per answer

export class Browser {
  // github: the processor, `(event, data) => answer`; now: the clock the
  // answers' ages are read on; ttl: how long each kind of answer is kept (ms)
  constructor({ github, now = Date.now, ttl = {} }) {
    this.github = github;
    this.now = now;
    this.ttl = { repos: 60_000, branches: 10_000, commits: 3_000, ...ttl };
    this.cache = new Map();   // key -> {value, until, pending}
  }

  // An answer from the cache while it is fresh, else from `load(previous)`,
  // which gives {value, ttl}. Callers asking at once share one request.
  async #cached(key, load) {
    const entry = this.cache.get(key);
    if (entry?.pending) return entry.pending;
    if (entry && this.now() < entry.until) return entry.value;
    const pending = (async () => {
      try {
        const { value, ttl } = await load(entry?.value);
        this.cache.set(key, { value, until: this.now() + ttl });
        return value;
      } catch (error) {
        this.cache.delete(key);
        throw error;
      }
    })();
    this.cache.set(key, { ...entry, pending });
    return pending;
  }

  async #ask(event, data) {
    const answer = await this.github(event, data);
    return answer ?? { event: 'github.unavailable', data: { retryAfter: 30 } };
  }

  // what failed, kept until GitHub said to come back
  static #failed(answer) {
    const retryAfter = answer.data?.retryAfter ?? 30;
    return { value: { failed: true, retryAfter }, ttl: retryAfter * 1000 };
  }

  async #all() {
    return this.#cached('repos', async () => {
      const answer = await this.#ask('repos.browse', {});
      if (answer.event !== 'repos.browsed') return Browser.#failed(answer);
      return { value: answer.data.repos, ttl: this.ttl.repos };
    });
  }

  // The repositories `caller` may see, the most recently pushed first.
  async repositories(caller) {
    const all = await this.#all();
    if (all.failed) return unavailable(all);
    const visible = all.filter((r) => !r.private || (caller?.maintainerOf ?? []).includes(String(r.id)));
    return { repositories: visible.map(tile).sort(recent((r) => r.pushedAt)) };
  }

  // A repository `caller` may see, as a person names it ("tail napi"):
  // owner/name, the name alone, or a part of the name only one repository
  // has; or a refusal naming those it may see.
  async #repository(repo, caller) {
    const listed = await this.repositories(caller);
    if (listed.answer) return { refused: listed };
    const wanted = String(repo ?? '').trim().toLowerCase().replace(/^https:\/\/github\.com\//, '').replace(/\.git$|\/$/g, '');
    const name = (r) => r.repo.split('/')[1].toLowerCase();
    const all = listed.repositories;
    const found = all.find((r) => r.repo.toLowerCase() === wanted) ?? all.find((r) => name(r) === wanted) ??
      only(all.filter((r) => name(r).split(/[-_.]/).includes(wanted))) ?? only(all.filter((r) => wanted && name(r).includes(wanted)));
    return found ? { found }
      : { refused: { answer: 'refused', reason: `no repository ${repo}, or more than one is named so`, valid: all.map((r) => r.repo) } };
  }

  // A repository's branches, the most recently committed first.
  async branches(repo, caller) {
    const { found, refused } = await this.#repository(repo, caller);
    if (refused) return refused;
    const listed = await this.#cached(`branches:${found.repoID}`, async () => {
      const answer = await this.#ask('branches.list', { repoID: Number(found.repoID) });
      if (answer.event !== 'branches') return Browser.#failed(answer);
      return { value: answer.data, ttl: this.ttl.branches };
    });
    if (listed.failed) return unavailable(listed);
    return { repo: found.repo, defaultBranch: listed.defaultBranch ?? found.defaultBranch, total: listed.total,
             branches: [...listed.branches].sort(recent((b) => b.at)) };
  }

  // A branch's newest commits, newest first (the default branch when none
  // is named); with `since`, only those newer than it (all of them,
  // `truncated`, when it is not among them: more came than one answer
  // holds, or the branch was rewritten).
  async commits(repo, wanted, since, caller) {
    const { found, refused } = await this.#repository(repo, caller);
    if (refused) return refused;
    const branch = wanted || found.defaultBranch;
    const listed = await this.#cached(`commits:${found.repoID}:${branch}`, async (previous) => {
      const known = previous && !previous.failed && !previous.unknown ? previous : null;
      const answer = await this.#ask('commits.list', { repoID: Number(found.repoID), branch, count: COMMITS, etag: known?.etag ?? null });
      if (answer.event === 'commits.unchanged' && known) return { value: { ...known, checkedAt: this.now() }, ttl: this.ttl.commits };
      if (answer.event === 'branch.unknown') return { value: { unknown: true }, ttl: this.ttl.commits };
      if (answer.event !== 'commits.listed') return Browser.#failed(answer);
      return { value: { commits: answer.data.commits, etag: answer.data.etag, checkedAt: this.now() }, ttl: this.ttl.commits };
    });
    if (listed.failed) return unavailable(listed);
    if (listed.unknown) {
      const branches = await this.branches(found.repo, caller);
      return { answer: 'refused', reason: `${found.repo} has no branch ${branch}`, valid: (branches.branches ?? []).map((b) => b.name) };
    }
    const at = since ? listed.commits.findIndex((c) => c.sha === since) : -1;
    return { repo: found.repo, branch, head: listed.commits[0]?.sha ?? null,
             commits: at >= 0 ? listed.commits.slice(0, at) : listed.commits, truncated: !!since && at < 0,
             checkedAt: new Date(listed.checkedAt).toISOString(), pollAfter: Math.ceil(this.ttl.commits / 1000) };
  }
}

const tile = (r) => ({ repoID: String(r.id), repo: r.name, description: r.description, private: r.private, archived: r.archived,
                       defaultBranch: r.defaultBranch, pushedAt: r.pushedAt, language: r.language });
// newest first by an ISO 8601 time, those without one last
const recent = (time) => (a, b) => (time(b) ?? '').localeCompare(time(a) ?? '');
const only = (matches) => (matches.length === 1 ? matches[0] : undefined);
const unavailable = ({ retryAfter }) => ({ answer: 'failed', reason: `GitHub did not answer; ask again in ${retryAfter} s`, retryAfter });
