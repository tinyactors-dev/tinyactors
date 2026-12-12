# 6. Explain the extra report

[Book](../README.md) / Tutorial · [Previous · Teach a chart to keep count](05-monitor.md)

Imagine you're writing to the person who maintains the tracker. Which of these would you send?

> The tracker saved Cy's report twice.

> After Cy retried, the receipt said three reports. Opening the issue showed two.

I'd send the second one. We have evidence for every word. The first one is a reasonable guess, but we saw the database save Cy's report only once.

## Read the evidence together

In [the retry experiment](https://ta-verify.exe.xyz/lab?case=1), expand `wrongCount`. You'll see `expected` and `observed`. The monitor expected 2 from the saved reports. Cy observed 3 on the receipt. Look just below for the answer to `get_issue`. It says 2 and 70 minutes.

This little history is a **counterexample**. We said every count should agree with the saved reports. Here is one occasion when it didn't. One is enough to show the rule can be broken.

The extra `checked` lines sometimes puzzle people. A check means a comparison took place. If you mark somebody's homework and find a mistake, you've still marked it. The monitor sends both `wrongCount` and `checked` for that comparison.

## Now look inside the application

You don't need to read the application's source to discover this bug. Once you have a good example, though, the [issue chart](../../../tinyactors-support/charts/issue.scxml) can help explain it.

The tracker keeps a number in memory that it uses to prepare answers. While handling a report, it increases that number before asking the database to save the change. If the write fails, the number in memory can stay one ahead. The issue page gets its count from the database. That explains how two answers given seconds apart can disagree.

We can test this explanation by making a prediction. If every failed attempt leaves one extra mark in memory, what will two failures do?

| Failed attempts before success | Saved reports including Ann's | Receipt | Issue page |
|---:|---:|---:|---:|
| 0 | 2 | 2 | 2 |
| 1 | 2 | 3 | 2 |
| 2 | 2 | 4 | 2 |

## Watch for a retry

Open the [live desk](https://ta-verify.exe.xyz/live). If you see a count mismatch, choose that visit. Tap **Monitor** and find the count for the issue in the finding. Compare it with the receipt. A different kind of mismatch can appear here too, so you can always use the [retry experiment](https://ta-verify.exe.xyz/lab?case=1) to see the counting bug.

Ann and Cy sometimes retry immediately. Sometimes they save a draft and come back later. In the second case, look for **Resume draft** and follow the link back to the first attempt. Only a saved report should increase the count.

You've followed a bug all the way from the user's experience to a testable explanation. Next we'll meet an example where the monitor can't decide what happened from the first few events.

---

[Next · Wait for a fix to arrive](07-time.md)
