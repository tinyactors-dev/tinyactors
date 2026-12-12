# 7. Give delivery a deadline

[Book](../README.md) / Tutorial · [Previous · Why neither choice works](06-counterexample.md)

At 09:07 Charlie has no mail. Has the campaign failed?

He might be looking at a perfectly healthy queue halfway through its work. He might also be the one person a broken worker forgot. We need a time when those stories should have become distinguishable.

## Make the deadline a product decision

For this exercise Alice promises delivery by 09:20. The lab assumes the gateway recovers by then and has enough capacity to finish. All arrivals at 09:20 are processed before we check.

| What happened | Finding |
|---|---|
| A second copy arrived at 09:03 | Duplicate immediately |
| No copy at 09:07 | Still waiting |
| No copy after the 09:20 deliveries | Missing at the deadline |
| First copy arrives at 09:21 | Late. Keep the missed deadline in the record |
| The observer disconnected at 09:19 | Inconclusive without another complete source |

“Missing by 09:20” says something we can verify. “This message will never arrive” says much more.

## Move the clock deliberately

A **virtual clock** lets us reach 09:20 without spending twenty minutes at the keyboard. Imagine the clock starts at 09:00.

```js
await t.advance('2m')
await t.advance('8m')
await t.restart('restart')
await t.advance('10m')
```

At 09:10 we replace the workers. The gateway retains its memory. Charlie keeps any email he has already received. The deadline still belongs to the original campaign.

Try changing **Gateway returns** in [the lab](https://ta-verify.exe.xyz/lab?policy=expire). Pick 09:11 and then 09:12. The message was accepted at 09:02 in history A. The provider forgets its key at exactly ten minutes. A one-minute difference changes Charlie’s morning.

## When the dependency stays down

If the gateway is offline all day, a twenty-minute promise can fail even with perfect retry logic. Keep two questions separate. Did Charlie get his copy on time? Did the workers recover within their allowed interval once service returned?

You can answer the first with an inbox clock. The second also needs a trustworthy observation of recovery.

---

[Next · Who should still get the post?](08-notice.md)
