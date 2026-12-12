# 4. Lose a request or lose its reply

[Book](../README.md) / Tutorial · [Previous · Choose a reader who belongs here](03-data.md)

Let's make the two failures from chapter one happen on purpose.

Alice sends Superstack a publishing request. A delivery actor then asks a gateway to send mail. We can intervene at either boundary. Only the second one puts us in Charlie’s situation.

```mermaid
sequenceDiagram
    participant W as Worker
    participant G as Gateway
    participant C as Charlie
    W->>G: Submit the post
    G->>C: Deliver one copy
    G--xW: Receipt lost
    Note over W: Timeout
```

Cover the line from the gateway to Charlie. Now imagine the first arrow never reached the gateway either. Both stories end with the worker waiting.

The [delivery actor](../guides/worker.md) starts an alarm when it sends. A timeout puts it in a state called `uncertain`. It can get a late reply even there.

## Give the world one choice

The code that carries a request out of a chart is an **I/O processor**. Verify lets the experiment put a rule around that processor. The [scenario file](../examples/superstack/timeout.verify.mjs) contains this choice.

```js
t.intercept({ port: 'gateway', event: 'submit' },
  t.draw('loss', oneOf('silent', 'loseReply')))
```

Read it from the outside in. Look for the next submission to the gateway. Choose what happens to it. The rule applies once, so a later retry can get through.

| Choice | Does the gateway do the work? | What reaches the worker? |
|---|---|---|
| `silent` | No | Nothing |
| `loseReply` | Yes | Nothing |

The worker's own timer produces the timeout. The test never tells the worker which fault it chose.

## A small trap

Imagine we disconnected the mailbox observer instead. The system would still send mail and get its receipts. We would simply be unable to tell what Charlie received. Losing evidence and losing a request call for different conclusions.

In [the lab](https://ta-verify.exe.xyz/lab?size=3), open **Follow the campaign minute by minute**. Look for the first entry that appears in A but not B. Notice who could have witnessed it.

The scenario describes the Verify interface. The browser runs a self-contained model of the two choices. You can inspect the [gateway code](../examples/superstack/mail.mjs) to see exactly where the first return happens.

---

[Next · Remember what Charlie is owed](05-monitor.md)
