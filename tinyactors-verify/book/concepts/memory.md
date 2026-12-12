# How much history does a property need?

[Book](../README.md) / Concepts

Imagine you're keeping the tally in [chapter 5](../tutorial/05-monitor.md). You've just counted the hundredth report. Someone asks how many there are. Would you start counting again from the first row?

You probably wrote down “100” as soon as you heard about the last save. That's what the monitor does too. It remembers a small summary and updates it as each message arrives. If you've used JavaScript's `reduce` on a list, imagine doing one step at a time as new entries appear.

## Let the question decide

| If someone asks… | The monitor needs to keep… |
|---|---|
| Does the receipt have the right count? | A running count, assuming one request at a time |
| Did the retry change the wording? | The original report until the retry comes |
| Did the reader get the advice they saw? | The issue, the advice and which request to check |
| Has everyone heard about the fix? | The people still waiting for news of that fix |
| Have we ever seen this operation number before? | A way to look up every number we've seen |

That last question might need a lot of storage. Keeping only the last week would change the meaning of “ever.” A statechart gives a useful shape to the work, but it doesn't make all memories small.

## Why save a history at all?

Suppose the monitor tells you “expected 2, saw 3.” That's enough to know something went wrong. To help a colleague reproduce it, you also want to remember the earlier failed write, the retry and the answer on the issue page.

This is why there are different records in Verify. **Monitor state** lets you check the next answer. A **finding** tells a person about a specific problem. A **journal** keeps the decisions and outside events needed to repeat an experiment.

The live desk keeps a shorter record for reading in the browser. It has recent visits and the latest mismatch. Its database holds the saved reports, so the worker can rebuild the tally if it restarts. You can watch a new visit without waiting for the whole history to scroll past.

[Back to the book](../README.md)
