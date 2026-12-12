# Test just before and after a deadline

[Book](../README.md) / Guides

The tracker closes a fixed issue after fourteen days without a new report. Suppose Ann installs a version that includes the fix. The problem comes back. Will Bob see it in his list of open issues?

Try writing down what you think should happen just before the fourteen days are up. Now try just after. If you aren't sure whether your answers should differ, you've found a good question for the person who owns the [product promise](../../../tinyactors-support/README.md).

## Make a version we know contains the fix

Use the [first example](../reference/scenarios.md). Save the initial report as `problem` and the issue number as `id`. Import `around` from the Verify package. Set `limits.steps` and `limits.choices` to 200000 so the project has time to check for changes every ten minutes.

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

The two long strings stand in for Git commit IDs. The test repository has a simple history. We add the fix first, then a later build on the same branch. In a real repository you would also need to check the second build contains the fix.

`around('14d')` gives us three choices. We can try a millisecond before the deadline, the deadline itself and a millisecond after. Use `--strategy enumerate --events` to see all three. Make sure Bob's fix was accepted and that both issue reads ran.

## Look at the page Bob actually uses

Just before closure the tracker marks the problem `regressed`, meaning it has come back. After closure it can add a report and still leave the issue closed. Check the list from `known_issues`. Bob can miss the report even though Cy got a successful receipt.

At exactly fourteen days, `advance` lets the scheduled closure run before the next line of the test. If the real question is what happens when two events arrive together, you'll need to test their possible orders separately.

## When the deadline belongs to the test

For “reply within five seconds,” remember which request is waiting and when its five seconds are up. If an answer exactly on time counts, let all answers at that instant arrive before declaring it late. Cancel the timer when you're done. [The publication monitor](../examples/support/monitor.scxml) shows how to keep a timer inside one state.

A timeout tells you what you observed. If part of the event feed was missing, you might have missed an on-time reply.

[Back to the book](../README.md)
