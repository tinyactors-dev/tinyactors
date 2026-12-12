# 1. Can we trust the number on a receipt?

[Book](../README.md) / Tutorial

Ann is following a programming tutorial. The first example won't start. She spends twenty minutes trying to find out why. Eventually she asks her coding agent to report the problem.

The agent files an issue called *Examples fail on first run*. The tracker gives it a number, **#1**. Now someone else can refer to the same problem without having to describe it all over again.

Later, Cy loses fifty minutes to the same problem. Ann sends Cy the link to #1. Cy opens it and asks their own agent to add a report.

Before you read on, try filling in the two blanks.

> Issue #1 · ___ reports · ___ minutes lost

If you got **2 reports and 70 minutes**, you already know enough about this product to write a useful test. Bob, who maintains the examples, uses these numbers to decide what needs attention.

## Watch it happen

Open the [support lab](https://ta-verify.exe.xyz/lab?case=0) and press **Run experiment**. If you're reading offline, the table below has everything you'll need.

You'll see a list of events. Each line records something that happened during the test. For now, skip the lines about Bob editing the issue. Look for these three events around Cy's report.

| Event | What happened |
|---|---|
| `call.report_issue` | Cy's agent asked the tracker to add a report. |
| `commit.counted` | The database confirmed that it saved the report. |
| `reply.counted` | The tracker told Cy how many reports it had counted. |

We’ll call the tracker's answer a **receipt**. Expand the receipt and look for `count`. It should say 2. Near the end, find `reply.issue`. That's what Cy sees on opening the issue again. It should show the same count and 70 minutes.

Why go to the trouble of looking twice? Imagine that a shop printed the wrong total on a receipt but charged your card the right amount. You could miss the mistake entirely if you only checked your bank statement.

## From one example to a rule

Our first test could simply ask, “Does the receipt say 2?” Let's make it useful tomorrow, when somebody else might have reported the issue in the meantime.

> Whenever the tracker gives someone a count, it should agree with the number of reports the database has saved for that issue.

A rule we expect to hold across many examples is called a **property**. Testing the rule with different inputs and sequences of events is **property testing**.

For the first few chapters we'll let one person finish before another starts. That gives “the number saved” a clear meaning when a receipt arrives. Later we'll see [why two people typing at once makes this harder](../guides/monitors.md).

In the next chapter, we'll give Cy just enough memory to follow Ann's link.

---

[Next · Give a reader a memory](02-people.md)
