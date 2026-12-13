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

// The posts not told yet (`watch`: slug -> {overdue, stuck, problem,
// commit, late}): each with its clocks' sendids, the last problem of its
// build and whether it has been told it waits.
export function has(watch, slug) { return Object.prototype.hasOwnProperty.call(watch || {}, slug); }
export function watched(watch, slug, overdue, stuck) {
  return Object.assign({}, watch, { [slug]: { overdue, stuck, problem: null, commit: null, late: false } });
}
export function told(watch, slug) { const next = Object.assign({}, watch); delete next[slug]; return next; }
export function late(watch, slug) { return Object.assign({}, watch, { [slug]: Object.assign({}, watch[slug], { late: true }) }); }
export function unsettled(watch, jobs, problem, commit) {
  const next = Object.assign({}, watch);
  (jobs || []).forEach((j) => { if (next[j.slug]) next[j.slug] = Object.assign({}, next[j.slug], { problem: problem || next[j.slug].problem, commit: commit || next[j.slug].commit }); });
  return next;
}
// What a waiting post is told: the site has not confirmed it, and why.
export function waiting(watch, slug) {
  const w = watch[slug] || {};
  return { slug, problem: w.problem || { line: 0, message: 'the build is still running' }, commit: w.commit || null };
}
// The operator's line for a post that has not settled in `after`.
export function stuck(watch, slug, after) {
  const w = watch[slug] || {};
  return `press: ${slug} has not settled in ${after}: commit ${w.commit || '(none)'}: ${w.problem ? w.problem.message : 'the build is still running'}; still trying`;
}
// A failed step as the problem a waiting post is told.
// `event`: the step's answer (site.refused {problems}, site.verified {results}, error.communication, step.timeout).
export function problem(step, event, jobs) {
  const data = (event && event.data) || {};
  if (event.name === 'site.refused' && data.problems && data.problems.length) return { line: 0, message: `the ${step} failed: ${data.problems[data.problems.length - 1].message}` };
  if (event.name === 'site.verified') {
    const bad = (data.results || []).filter((r) => !r.ok).map((r) => {
      const job = (jobs || []).find((j) => j.slug === r.slug);
      return `${job ? job.url : r.slug} answers ${r.status}`;
    });
    return { line: 0, message: `the live site does not show the build yet: ${bad.join(', ')}` };
  }
  if (event.name === 'step.timeout') return { line: 0, message: `the ${step} did not finish in time` };
  return { line: 0, message: `the ${step} could not be done (the site processor did not answer)` };
}
