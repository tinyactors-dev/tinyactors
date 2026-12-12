# 12. Keep the desk open

[Book](../README.md) / Tutorial · [Previous · Test an explanation](11-repair.md)

So far you’ve been able to press Run and start with an empty tracker. That makes a bug easy to repeat. Some questions only become interesting when a person comes back to the same installation.

Open the [live support desk](https://ta-verify.exe.xyz/live). Tap **Ann**. What is she trying to do? She might be running her first example or trying to follow a link in the guide. Now tap **Cy**. Cy often works on a shared build machine. A trick that works on Ann's laptop can be useless there.

The two reporters run the same chart. Each keeps a notebook with links, unfinished work and the version of the code they're using. When Ann sends Cy an issue to reproduce, she passes the link. Cy tries the steps in a different environment.

## Follow a piece of work

Choose a completed visit in **Recent visits**. The view pauses while the desk keeps running. Look for one of these stories.

* **Resume draft.** Follow the link beneath the goal to the visit where the reporter stopped. Compare the draft with the final report. Did Bob publish a fix in between? The reporter still needs to tell the tracker which version failed.
* **Ship a fix.** Tap **Bob**. Look back at the visit where he chose the work. How many minutes had the issue cost? A problem that has come back gets his attention first.
* **Follow up.** Read the outcome. If the workaround helped or the new build passed, nobody needed to file a report. The saved report count can stay still through several busy visits.

## Investigate a mismatch

Tap **Inspect this visit** under the latest mismatch. Look for the issue number in the finding. One visit can involve several issues.

A receipt can give a higher count than the **Monitor**. Tap **Ledger** and find the `counted` entry for that issue. A refused write adds nothing to the count, even when the person tries again.

Another possibility is a message saying a fix is ready. Suppose Bob's attempt to record the fix failed. The next time Ann searches for help, the tracker tells her about that fix anyway. The monitor recognizes the commit from the failed attempt. A separate reader opens the issue to see what everyone else can see. Look for `probe.issue` in the events.

After a mismatch the desk rebuilds the tracker from the saved changes. The monitor keeps its own count for each issue.

Press **Resume live** when you're ready. The page keeps the twenty most recent visits and the latest mismatch. If the worker itself restarts, it recovers the saved reports from the database. A visit interrupted in the middle stays marked as interrupted.

## What if a day passes between visits?

The live desk moves the simulated clock forward to the next person's appointment. A simpler way to start is to make one visit per simulated day. In Verify, each trip through a test function is called an **episode**. Several episodes can share one installation.

Here’s the daily routine. `problem` is the same twenty-minute report each day.

```js
const result = await t.call('ann', 'report_issue', problem)
await t.call('public', 'get_issue', { id: result.id })
await t.advance('1d')
```

After a week starting from an empty desk, we'd expect seven reports and 140 minutes. After two weeks, fourteen and 280. The [guide to longer runs](../guides/soak.md) has the full exercise, including how to stop at the end of a week and pick up again.

## Take one idea back to your application

Think about the last time you pressed a button twice because you weren't sure the first press worked. What could you check afterward? A booking might show up twice. An invitation might be missing. An invoice might have the wrong total.

Start with one person, one action and one answer you can check for yourself. Give a chart the job of remembering what you just did. Once that works, let the world interrupt you.

---

[Choose a guide](../README.md)
