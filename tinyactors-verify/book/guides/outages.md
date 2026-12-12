# Interrupt a gateway call

[Book](../README.md) / Guide

Start with one recipient, one scheduled send and a healthy gateway. Establish that the mailbox observer sees a copy. Then interrupt the first call for that recipient.

```js
const remove = t.intercept({
  port: 'gateway', event: 'submit',
  when: request => request.subscriber === 'charlie'
}, 'loseReply', { times: 1 })
```

Install the rule before Alice publishes. Leave it in place until Charlie's first submission. Call `remove()` to take it out early if the episode changes direction.

## Check the boundary

| Experiment | Gateway work | Worker evidence | First mailbox arrival |
|---|---|---|---|
| Normal | Accepted | Receipt | Yes |
| `silent` | None | Timeout | No |
| `loseReply` | Accepted | Timeout | Yes |
| Omit `mail.arrived` from monitoring | Accepted | Receipt | Yes, hidden from the monitor |

The table assumes the lab provider. Its first acceptance always delivers. In a real integration, collect the provider's acceptance and the inbox observation separately.

## Extend the outage

Leave the gateway unavailable for several retry intervals. Record when each attempt becomes eligible, including attempts that the rate limiter holds back. Restore capacity gradually and keep observing after the queue first appears empty. A reply already in transit can race a replacement worker.

Ask for coverage of both the matched rule and the next real submission. If the gateway never receives another attempt, you have tested the timeout path alone.

[Compare the two loss modes](https://ta-verify.exe.xyz/lab?policy=retry) or look up [processor actions](../reference/processors.md).

[Back to the book](../README.md)
