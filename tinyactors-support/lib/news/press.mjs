// The press's rules: one build at a time, the work that comes meanwhile
// folded into the next, and how long it waits before it tries a step
// again. Pure functions of their arguments (a module of the image).

// The queue keeps one job a post, the newest: a post asked to publish
// twice while a build runs is built once, at the revision asked last, and
// a publish then an unpublish leaves the unpublish.
export function fold(queue, job) {
  const next = Object.assign({}, queue);
  next[job.slug] = job;
  return next;
}

// An unsettled build's jobs, back in the queue: a post asked for again
// meanwhile keeps its newer job.
export function refold(queue, jobs) {
  const next = Object.assign({}, queue);
  (jobs || []).forEach((job) => { if (!Object.prototype.hasOwnProperty.call(next, job.slug)) next[job.slug] = job; });
  return next;
}

export function empty(queue) { return Object.keys(queue || {}).length === 0; }

// A build's jobs, in the order of their slugs (a deterministic commit).
export function batch(queue) { return Object.keys(queue).sort().map((slug) => queue[slug]); }

// The commit: its subject, its body and its author (the writer; a build
// of several writers' posts names the others as co-authors).
export function commit(jobs) {
  const writers = [];
  jobs.forEach((j) => {
    if (j.writer && writers.every((w) => w.githubID !== j.writer.githubID)) writers.push(j.writer);
  });
  const said = (j) => (j.action === 'publish' ? j.title : `unpublish ${j.slug}`);
  const subject = jobs.length === 1
    ? `feat(website): news: ${said(jobs[0])}`
    : `feat(website): news: ${jobs.length} posts (${jobs.map((j) => j.slug).join(', ')})`;
  const lines = jobs.map((j) => (j.action === 'publish' ? `- ${j.slug} at revision ${j.revision}` : `- ${j.slug} taken off the site`));
  const coauthors = writers.slice(1).map((w) => `Co-authored-by: ${identity(w).name} <${identity(w).email}>`);
  return { subject, body: lines.concat(coauthors.length ? [''].concat(coauthors) : []).join('\n'),
           author: identity(writers[0] || null) };
}

// A GitHub user as git names them: their login and noreply address.
export function identity(writer) {
  if (!writer) return { name: 'tinyactors-support', email: 'support@tinyactors.dev' };
  return { name: writer.login, email: `${writer.githubID}+${writer.login}@users.noreply.github.com` };
}

// What the live site must show once a build is deployed: each published
// post's page, each removed one gone.
export function checks(jobs) {
  return jobs.map((j) => ({ slug: j.slug, url: j.url, present: j.action === 'publish', title: j.title }));
}

// Seconds before attempt `n` (1, 2, ...) of a step: 30 s, doubling, at most 8 minutes.
export function backoff(n) { return Math.min(480, 30 * Math.pow(2, Math.max(0, n - 1))); }
export function delay(n) { return `${backoff(n)}s`; }

// The problems of a build, for one post: its own and those of no post.
export function problemsOf(problems, slug) {
  return (problems || []).filter((p) => !p.slug || p.slug === slug)
    .map((p) => ({ line: p.line || 0, message: p.message }));
}

// What a post is told when its build is over.
// `result`: {ok, stage, commit, problems, results: [{slug, ok, status}]}
// (the live site's answer, each post's own).
export function outcome(job, result) {
  const own = (result.results || []).filter((r) => r.slug === job.slug)[0];
  const ok = own ? !!own.ok : !!result.ok;
  const problems = problemsOf(result.problems, job.slug);
  if (own && !own.ok) problems.push({ line: 0, message: job.action === 'publish'
    ? `deployed, but ${job.url} answers ${own.status}: the site may still be serving the last build`
    : `deployed, but ${job.url} still answers ${own.status}` });
  return { slug: job.slug, revision: job.revision, action: job.action, url: job.url, day: job.day || null,
           ok, stage: ok ? null : (own ? 'verify' : result.stage || null), commit: result.commit || null, problems };
}

// Whether every post's page is as it should be on the live site.
export function allLive(results) { return (results || []).every((r) => r.ok); }
