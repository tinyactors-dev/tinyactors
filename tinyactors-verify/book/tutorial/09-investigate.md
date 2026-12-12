# 9. Ask the gateway for evidence

[Book](../README.md) / Tutorial · [Previous · Who should still get the post?](08-notice.md)

Suppose the provider offers a lookup by delivery key. The worker times out and an operator asks, “Did you accept Charlie’s message?”

Two different people have reasons to ask. A worker wants to decide whether to retry. A **test investigator** wants to explain a suspicious observation. Giving the investigator access to Charlie’s test inbox should never give the worker that same privilege.

## Start with a suspicion

The monitor has heard `send.timeout` for a key. It has yet to hear a receipt. It can ask a second chart to look up the key. This is a useful place to use SCXML’s `invoke`, which starts another statechart and lets a parent wait for its result.

```xml
<state id="investigating">
  <invoke id="lookup" src="investigator.scxml">
    <param name="key" expr="key"/>
  </invoke>
  <transition event="done.invoke.lookup" target="review"/>
</state>
```

In `review` we need the result the child returned. In a full chart, assign `_event.data` to a variable on that transition. See the [investigation guide](../guides/investigate.md) for the child and the timeout path.

## Interpret the answer carefully

| Answer | What we know |
|---|---|
| Accepted | The provider took responsibility. Delivery may still be pending. |
| No record in a delayed search index | The index may be behind. |
| Rejected, with the attempt permanently fenced off | This attempt can no longer deliver. |
| Lookup timed out | We still have the original uncertainty. |

Even an up-to-date empty result can be dangerous. An original request still travelling through the network could arrive a moment after the lookup. Retrying might produce two acceptances.

A useful contract would let us ask the gateway to settle the old attempt before we create another, or let it recognize both attempts as the same operation.

## Try this with the lab

The two inboxes give you stronger evidence than an ordinary sender has. Read only the worker lines in the expanded timeline. At what point can the worker prove that Charlie has read his email?

Never. Even our simulated mailbox proves arrival only. A read receipt would be another observation, with its own limitations.

---

[Next · Restart in the middle of a campaign](10-replay.md)
