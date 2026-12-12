# The support fixture

[Book](../README.md) / Reference · [Application source](../../../tinyactors-support/README.md)

A **fixture** is the starting setup for a test. In the examples, `support()` from `@tinyactors/verify/examples/support` gives you a private issue tracker with three people, a database and a clock. A local copy of GitHub supplies commits. A second local service, the classifier, helps decide when two titles describe the same problem.

The course uses the application at revision `f6eeb4f3e` so you can study the bugs in that version. The [lab](../examples/support/README.md) runs the version in your checkout. Neither sends requests to the hosted tracker.

`support({ edition: 'reindexed' })` selects the experiment from [chapter 11](../tutorial/11-repair.md). This edition remembers the component when it creates or restores an issue. After a successful edit it tells the project the number, component and title. For an indexed issue the project removes the old lookup entries pointing to that number and adds the current one. This exercise assumes one edit at a time.

## Participants and facts

| Name | Identity |
|---|---|
| `ann`, `cy` | Signed-in reporters, GitHub IDs 501 and 503 |
| `bob` | Maintains repositories 1001 and 1002 |
| `public` | Anonymous reader, also the investigator's identity |
| 1001 | `tinyactors-dev/tinyactors`, the monorepo, with component `tinyactors-napi` |
| 1002 | `tinyactors-dev/tinyactors-napi`, with components including `examples`, `lib` and `src` |

The fixture supplies fresh logins when roles first act or need to sign back in. A new login cannot recover a lost notification. Reading a signed-in response can consume unseen updates. An anonymous probe leaves Ann's inbox alone.

## Driver transport

A send to `urn:support` uses the event name as a tool and its data as arguments. Replies to people use the tool's `answer` field as their event name. The investigator's restricted profile maps `get_issue` to `detail`, `known_issues` to `list` and unavailable results to `unavailable`. Both use the same public operations. An invocation receives its own reply channel.

| Tool | Inputs used here | Useful output |
|---|---|---|
| `report_issue` | `repo, component, title` and optional `kind, minutes, id, commit` | `filed` with generated `id`, `counted` with count and workaround, `fixed`, `regressed`, `failed` or `refused` |
| `triage` | `id` and optional `title, kind` | `triaged` on success |
| `mark_fixed` | `id, commit` in the issue's repository | `fixed` after GitHub confirms the commit |
| `attach_workaround` | `id, text` | `noted` on success |
| `get_issue` | `id` | `issue` with title, state, count, minutes, fix and workaround |
| `known_issues` | Optional `repo, component, state` | `issues`. Defaults to open issues |
| `whoami` | Empty object | Login and roles. Any signed-in result can carry `sinceYourLastVisit` |

An exact title comparison in the tutorial means the literal displayed title, same repository and component. The application also normalizes titles for matching. A model may judge near matches. No monitor has to implement that algorithm.

## Observation dictionary

| Event | Published when | Fields used by the charts |
|---|---|---|
| `call.<tool>` | Immediately before a client request | Arguments plus `person, request` |
| `reply.<answer>` | An answer reaches a participant | Structured fields plus `person, request` |
| `notice.<state>` | An update appears in a signed-in response | Update fields including `id` and, for a fix, `sha` |
| `commit.<kind>` | The catalog transaction has succeeded | Issue key as `id`, `seq`, occurrence `minutes` or fix `sha` as applicable |
| `decide.request` | The tracker consults the classifier | Diagnostic marker |
| `github.delivered` | A commit is in a successful poll response | `sha` and repository ID |

Use the tool name for replies with no `answer`. Probe reads use a private reply channel and never re-enter the participant feed. The publication monitor selects `commit.fixed` and `notice.fixed` by its transitions and partitions them by `(id, sha)`. The SHA belongs to the fixing commit, which may be in another repository. The fixture assumes one occurrence of this fix and one reporter for this check. With several reporters, keep the commit fact alive across notices or fan it out by recipient.

## Environment and effects

`t.world('github.push', {repoID, sha, message})` adds a commit to the named main branch. Polling delivers it. The target pulls every ten minutes while healthy. A `Fixes-issue: tinyactors:tinyactors-napi:1` trailer can name an issue across repositories. The fixture's synthetic commit order is linear within a repository.

| Port and event | Supported exercise |
|---|---|
| `catalog` / `ledger.append` | Pass, refuse before writing, delay or lose the successful reply. Match `kind`, `key` and `record` |
| `github` / `commits.since` | Pass, delay, silence or return `github.unavailable` with retry instructions |
| `decide` / `decide` | Pass, return `decide.unavailable` or stay silent. The project has a five-second choice timeout |
| `probe` / `get_issue` or `known_issues` | Pass, delay or silence the investigator's read |

`restart` preserves the application snapshot and store. `rebuild` preserves the catalog and reconstructs issues and projects. Roles sign in again. Closure and purge timers can restart from recovery. Do not compare exact timer positions across these two paths. See [recovery](../guides/recovery.md).

The course adapter parks delayed deliveries and supplies a virtual request deadline. The standalone lab only advances the service and monitor clocks at fixed points. The underlying service's `AbortSignal.timeout` uses real time. Advancing its chart clock alone cannot expire an unanswered gateway request.

[Back to the book](../README.md)
