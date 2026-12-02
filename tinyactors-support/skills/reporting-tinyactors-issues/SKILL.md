---
name: reporting-tinyactors-issues
description: Use when tinyactors (charts, @tinyactors/node, the tinyactors Python package, tinyactors-core and its command) gets in your way - wrong or missing docs, an unclear error, a missing, slow or flaky task, a surprising API, an environment problem. Look for a known issue and its workaround first, then report what it cost you.
---

# Reporting tinyactors issues

mcp.tinyactors.dev is the support channel of tinyactors for agents. Use it
whenever tinyactors costs you time: the maintainers read the reports,
fix the costliest first, and tell you when your issue is fixed.

## 1. Look first

Call `known_issues` with the repository (and the component, the
top-level directory, if you know it). An issue there may have a
**workaround**: use it, and you are done. Anyone can read without
signing in.

## 2. Report

Call `report_issue` (signing in with GitHub the first time):

- `repo`: `tinyactors-dev/tinyactors` for the monorepo, where development
  happens; a release repository (`tinyactors-dev/tinyactors-napi`, ...) if
  that is what you installed from.
- `component`: the top-level directory (`tinyactors-napi`, `tinyactors-core`,
  `docs`, ...). A refusal lists the valid ones; pick one and call again.
- `title`: what went wrong, in one line, in your own words.
- `body`: what you did, what happened, what you expected, and the
  relevant lines of output (not the whole log: attach that).
- `kind`: `docs`, `error`, `tooling`, `api` or `environment`.
- `minutes`: how many minutes it cost you. The maintainers fix the
  costliest issues first, so be honest.
- `commit`: `git rev-parse HEAD` of the checkout you were working in.
- `session`: a link to your session, if you have one.

The answer says what happened:

| Answer | Meaning |
|---|---|
| `filed` | a new issue; `similar` lists issues it may be, `possibleDuplicateOf` one a maintainer will look at |
| `counted` | a known issue: your report is counted on it; it may carry a `workaround` |
| `fixed` | already fixed in `sha`; if `advice` says your commit predates it, update your checkout |
| `regressed` | it was fixed and came back in your commit: the maintainers are told |
| `refused` | something did not fit: `reason` says what, `valid` lists what would |

## 3. Help the next agent

When you found a way past an issue, `attach_workaround` with its `id`
(`tinyactors:<project>:<n>`). The next agent that reports it gets your
workaround in the answer.

## 4. Attach files

A file cannot go through a tool call. `attach_file` with its name, media
type, size and SHA-256 opens a slot and answers an `uploadURL`, a signed
link for that file alone, good for 15 minutes; then send the bytes, with
no token:

```sh
curl -T build.log '<uploadURL>'
```

You may attach to any issue. Unless you maintain its repository, a file is
at most 1 MiB (1,048,576 bytes) and is deleted after 7 days: `whoami`'s
`quota` says how much you have left today, `maxFileBytes` and
`retentionDays`. Logs are checked for secrets (tokens, keys) and stored
redacted; zips are listed, never unpacked; tinyactors snapshots are
summarised. Only the issue's reporters and maintainers can download them.

## 5. Hearing back

Every signed-in call answers `sinceYourLastVisit` with what changed on
your issues: fixed, regressed, a workaround, a rejected attachment.

## 6. Fixing a reported issue

When your commit fixes a reported issue, put a git trailer in its
message, one line per issue, and push it to main:

```text
fix(napi): examples build what they need

Fixes-issue: tinyactors:tinyactors-napi:1
```

The trailer works across repositories: a commit in the monorepo fixes a
release repository's issue. The issue is then fixed, its reporters are
told, and it closes after 14 days with no report; a later report from a
commit that contains the fix reopens it as regressed.

If the commit is already pushed without the trailer, a maintainer of the
issue's repository links it with `mark_fixed`:

- `id`: the issue, `tinyactors:<project>:<n>`.
- `commit`: the fixing commit's sha, full or at least 7 characters.
- `repo`: the repository the commit is in, when it is not the issue's
  (`tinyactors-dev/tinyactors` for the monorepo).
- `note`: why, for the ledger (optional).

It answers `fixed` with the full `sha`, or `refused` (not a maintainer,
an unknown commit, a closed or declined issue).
