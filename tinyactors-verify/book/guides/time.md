# Test a deadline on both sides of the boundary

[Book](../README.md) / Guides

Support closes a fixed issue after fourteen quiet days. A customer running a commit containing the fix reports the same problem. Does the maintainer see it again?

First agree whether an automatic closure ends the promise to reopen. Write down both possibilities before inspecting the result. The product's [public description](../../../tinyactors-support/README.md) makes this a useful question.

## Control the ancestry and the clock

Start with a fresh filing as in [chapter 1](../tutorial/01-first.md). Retain its arguments as `problem` and its returned `id`. Import `around` and raise `limits.steps` and `limits.choices` to 200000 to accommodate the intervening polls. Use the issue's own repository for both commits.

```js
const fix = 'a'.repeat(40)
const later = 'b'.repeat(40)
await t.world('github.push', { repoID: 1002, sha: fix, message: 'Repair' })
await t.call('bob', 'mark_fixed', { id, commit: fix })
await t.world('github.push', { repoID: 1002, sha: later, message: 'Next build' })
await t.advance(t.draw('age', around('14d')))
await t.call('public', 'get_issue', { id })
await t.call('cy', 'report_issue', { ...problem, commit: later })
await t.call('public', 'get_issue', { id })
await t.call('public', 'known_issues', {})
```

Require `reply.fixed` from Bob and two detail reads. Enumerate with `--events`. The healthy fixture processes the close timer at the exact boundary before the scripted report. Immediately before closure, the report regresses the issue. Immediately after closure, the course tracker can count the occurrence while leaving it closed. Inspect membership in the open list too. A maintainer can miss a report that received a successful receipt.

If the agreed promise extends beyond closure, arm a monitor on the witnessed fix, match the later request and check the next detail and list. Keep a control with an older build. Merely seeing a different SHA establishes no ancestry in a general Git graph.

## Put a deadline in a monitor

For “a promised reply arrives within five seconds,” retain the request key and deadline. Schedule a private wake-up and cancel it on exit as in [the publication chart](../examples/support/monitor.scxml). For an inclusive bound, compare the arrival timestamp to the saved deadline and finalize after the boundary drains. Treat a gap in the observation feed as missing evidence. A timeout in a completely observed world can establish lateness.

The investigation's own five-second patience is a separate operational decision. It establishes when to stop asking. It sets no promise for customers.

[Back to the book](../README.md)
