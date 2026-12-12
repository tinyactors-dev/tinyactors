# Check that a test could have failed

[Book](../README.md) / Guide

Suppose all runs pass and the dashboard says “10,000 messages delivered.” Can the test detect a duplicate that happens to replace a missing copy?

## Give the test a known mistake

Start with a correct stream for Dana and Charlie. Replace Charlie’s arrival with a second arrival for Dana. Keep both expectations and both original timestamps. The total is unchanged.

A useful monitor produces two different findings. Dana's second arrival triggers `duplicate`. Charlie’s partition remains due until the deadline and reports `missing`. If only one finding appears, check when you retire partitions and where you create them.

## Require opportunities

```js
const requireEvidence = {
  expected: 1, 'send.timeout': 1, deadline: 1
}
```

This is a minimum for a timeout test. A campaign with no audience cannot satisfy it. To test retries, require a second attempt for the **same key**. Two submissions somewhere in a large campaign don't establish that relationship. Have a monitor emit `retried` when it sees the second attempt for its own key.

## Vary the fault position

Try losing a request, losing a reply, dropping an observation and delaying an arrival past the deadline. Predict each finding before running. Include a case that should succeed because the provider remembers the key. A monitor that always cries duplicate will fail this control.

Keep a small table of the relevant combinations reached. If every deployment happened after the last send, running a million episodes wouldn't cover recovery of a pending job.

[Back to the book](../README.md)
