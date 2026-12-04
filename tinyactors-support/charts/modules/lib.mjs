// Helpers every chart shares: plain functions of their arguments, a
// module of the host's (lib/charts.mjs). auth, grant and login call them
// as `lib.f(...)`; every other chart has a module of its own,
// `<chart>Lib`, which holds these and its own (`issueLib.replyTo(...)`).
// Names follow one convention: the kind and the ids joined by "."
// (tracker, project.<repoID>, issue.<repoID>.<n>, auth, login.<state>,
// user.<githubID>, grant.<id>), so an address is the name after "@".

export function addr(name) { return 'tinyactors://support/@' + name; }

// Whom to answer: the original asker when a request was forwarded, else the sender.
export function replyTo(ev) { return (ev.data && ev.data.replyTo) || ev.origin; }

// The request's data, with whom to answer, for forwarding it.
export function forwarded(ev) { return Object.assign({}, ev.data, { replyTo: replyTo(ev) }); }

// An issue's identifier: tinyactors:<project>:<n>, where <project> is
// the project's slug, fixed when the repository was first seen (its name
// then), so an identifier never changes, even when the repository is renamed.
// A maintainer of a repository: the roles GitHub gave the caller (its user's last refresh).
export function maintains(caller, repoID) {
  return !!caller && (caller.maintainerOf || []).indexOf(String(repoID)) >= 0;
}

// What a file attached to an issue may be when its uploader does not
// maintain the issue's repository: at most 1 MiB, kept 7 days. A
// maintainer's files have only the per-type maximums and never expire.
export function guestLimits() { return { maxFileBytes: 1048576, retentionDays: 7, retentionSeconds: 604800 }; }

export function issueID(slug, n) { return 'tinyactors:' + slug + ':' + n; }
export function parseIssueID(text) {
  var m = /^tinyactors:([a-z0-9._-]+):([0-9]+)$/.exec(String(text));
  return m ? { slug: m[1], n: Number(m[2]) } : null;
}

// The issues a commit fixes: its git trailers "Fixes-issue: <identifier>",
// one per line, any project's.
export function fixedIssues(message) {
  var re = /^Fixes-issue:[ \t]*(\S+)[ \t]*$/gim, m, found = [];
  while ((m = re.exec(message)) !== null) { var id = parseIssueID(m[1]); if (id) found.push(id); }
  return found;
}

export function put(map, key, value) { var m = Object.assign({}, map); m[key] = value; return m; }
export function drop(map, key) { var m = Object.assign({}, map); delete m[key]; return m; }
export function push(list, value) { return list.concat([value]); }
export function has(map, key) { return Object.prototype.hasOwnProperty.call(map, key); }

// Words of a title, for matching and for "did you mean".
export function words(text) {
  return String(text).toLowerCase().replace(/[^a-z0-9 ]+/g, ' ').split(' ')
    .filter(function (w) { return w.length > 2; });
}
export function fingerprint(component, title) {
  return component + ':' + words(title).filter(function (w, i, all) { return all.indexOf(w) === i; }).sort().join(' ');
}
