import { replyTo, issueID } from './lib.mjs';
export * from './lib.mjs';

// The issue's helpers.

// A report as the catalog records it (its time is the write's).
export function occurrence(d) {
  var who = d.caller || d.reporter || null;
  return { session: d.session || null, commit: d.commit || null, minutes: d.minutes || 0,
           reporter: who ? who.login : null, reporterID: who ? who.githubID : null };
}

export function withReporter(reporters, d) {
  var id = d.caller ? d.caller.githubID : (d.reporter ? d.reporter.githubID : null);
  return id === null || reporters.indexOf(id) >= 0 ? reporters : reporters.concat([id]);
}

// A change, for the ledger and the catalog: what changed, of which issue
// (and its repository), with what.
export function record(kind, repoID, slug, n, data) {
  var clean = Object.assign({}, data, { repoID: repoID });
  delete clean.replyTo;
  if (clean.caller) clean.caller = clean.caller.login;
  return { kind: kind, key: issueID(slug, n), record: clean };
}

// A fix: the commit, and the repository it is in (a monorepo commit fixes a release repository's issue).
export function fixFrom(d) { return { sha: d.sha, url: d.url, repoID: d.repoID }; }

// A fix, for the ledger: how it was linked (a commit's trailer, or a maintainer's mark_fixed),
// by whom, why, and the fix it replaced. `fixRepoID` keeps the commit's repository apart from
// the issue's (record() writes the issue's as repoID).
export function fixRecord(f, d, previous) {
  return { sha: f.sha, url: f.url, fixRepoID: f.repoID, link: d.link || 'trailer', by: d.by || null,
           note: d.note || null, replaced: previous };
}

// mark_fixed's answer.
export function fixAnswer(slug, n, f, previous) {
  return { id: issueID(slug, n), sha: f.sha, url: f.url, repoID: f.repoID, replaced: previous };
}

export function answer(ev, event, data) { return { to: replyTo(ev), event: event, data: data }; }

// Who may read an issue's attachments, and attach to it: its reporters and its maintainers.
export function mayRead(caller, reporters, repoID) {
  return !!caller && (reporters.indexOf(caller.githubID) >= 0 || (caller.maintainerOf || []).indexOf(String(repoID)) >= 0);
}
