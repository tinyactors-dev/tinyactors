# Compare workers across a deployment

[Book](../README.md) / Guide

A useful upgrade test starts with unfinished work. Stop after the provider has accepted Charlie's request and before the sender knows the outcome.

## Separate two operations

A **worker restart** leaves the world running. Charlie keeps his first copy and the gateway keeps its key table. A **checkpoint** saves the entire isolated experiment so you can run two different futures from that moment.

Run the old and new versions against separate copies of the same checkpoint. Sharing one provider table across the two runs lets the first branch suppress the second branch’s messages.

## Compare visible outcomes

Use a view that retains every mailbox insertion. Sort independent keys if arrival order across subscribers is irrelevant. Keep repeated entries.

```js
export default events => events
  .filter(e => e.name === 'mail.arrived')
  .map(e => JSON.stringify([e.data.key, e.data.version]))
  .sort()
```

This view compares arrivals in the continuation. Keep the monitor’s pre-upgrade memory too, so the first new arrival can be recognized as a duplicate. If latency matters, compare a separate deadline verdict. Sorting throws away time.

Try [changing keys on deploy](https://ta-verify.exe.xyz/lab?policy=rotate). A second signature for the same post is enough to defeat provider deduplication. In your own system, test key encoding, address migration, subscriber pagination and recovery of the scheduled retry time separately.

A comparison can pass when both versions are wrong. Continue to check the original promises on each branch.

[Back to the book](../README.md)
