# 5. Remember what Charlie is owed

[Book](../README.md) / Tutorial · [Previous · Lose a request or lose its reply](04-world.md)

Draw a box on a piece of paper. Write **Charlie · Field Notes · Spring tides** across the top. When Alice publishes, put a small circle inside. When Charlie receives his copy, fill the circle. If another copy arrives, put an exclamation mark beside it.

You just ran a **monitor**. It listens to events and remembers enough to check a promise as the story unfolds.

```mermaid
stateDiagram-v2
    [*] --> waiting
    waiting --> due: expected
    due --> received: mail.arrived
    due --> cancelled: cancelled
    due --> overdue: deadline
    overdue --> received: mail.arrived / late
    received --> received: mail.arrived / duplicate
    cancelled --> cancelled: mail.arrived / unwanted
```

## Where does the empty circle come from?

The test world witnessed Charlie subscribe. It also witnessed Alice publish. Together those facts give us `expected`. We can create the circle before the first delivery worker starts.

Suppose instead we drew circles only when workers asked the gateway to send. A bug could skip Charlie entirely and we would have no blank circle to show for it.

## Keep listening after success

Here is the most important line in the [full chart](../examples/superstack/expectation.scxml), shown with its surrounding state.

```xml
<state id="received">
  <transition event="mail.arrived">
    <send type="urn:findings" event="duplicate"/>
  </transition>
</state>
```

This excerpt leaves out a check on the edition of the post. The transition has no target. It records a finding and keeps waiting in `received`. A worker can finish after one receipt. The monitor still has a job.

## One circle per promise

Use a separate box for each combination of publication, post and subscriber. We'll call that combination a **delivery key**. In our small example it looks like `field-notes/42/charlie`.

A retry gets a new attempt number. It keeps the same box. If you included the attempt number in the key, every duplicate could look like a first delivery.

Try [the three-reader campaign](https://ta-verify.exe.xyz/lab?size=3). Trace Charlie’s box with your finger for each history. Then try another box for the reader who leaves.

---

[Next · Why neither choice works](06-counterexample.md)
