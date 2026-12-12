# 5. Keep an independent count

[Book](../README.md) / Tutorial · [Previous · Put a fault in the world](04-world.md)

Look at the [receipts monitor](../examples/support/receipts.scxml). It starts with an empty desk. The first committed filing gives it an ID, the first cost and a sequence number. Each committed occurrence for the same issue adds one report and its cost.

```xml
<transition event="commit.counted commit.regressed"
            cond="_event.data.id === id">
  <assign location="reports" expr="reports + 1"/>
  <assign location="minutes" expr="minutes + _event.data.minutes"/>
  <assign location="seq" expr="_event.data.seq"/>
</transition>
```

Where is the transition for a failed write? There isn't one. The monitor's count is a sum of committed occurrences. It needs no compensation for an attempt.

At each relevant receipt or read, the monitor compares the count. A discrepancy sends a finding to an I/O processor.

```xml
<if cond="_event.data.count !== reports">
  <send type="urn:findings" event="wrongCount">
    <param name="id" expr="id"/>
    <param name="expected" expr="reports"/>
    <param name="observed" expr="_event.data.count"/>
    <param name="lastCommit" expr="seq"/>
  </send>
</if>
```

The comparison leaves the chart in `tracking`. A later correct read can show that the customer received two inconsistent answers. It cannot erase the earlier finding.

## Walk the stream by hand

Cover the last column. For each incoming observation ask which assignment fires. You should be able to throw away each row as soon as you process it.

| Observation | Payload, abbreviated | Reports, minutes |
|---|---|---|
| `commit.filed` | #1, 20 | 1, 20 |
| `reply.issue` | #1, count 1 | 1, 20 |
| `reply.failed` | change could not be written | 1, 20 |
| `commit.counted` | #1, 50 | 2, 70 |
| `reply.counted` | #1, count 3 | 2, 70 |
| `reply.issue` | #1, count 2 | 2, 70 |

The external registration is just `monitor('receipts.scxml')`. Verify reads the event descriptors from the chart and routes matching observations. The adapter knows where a commit becomes observable. The chart knows which facts to remember. Neither has to repeat the other's vocabulary in a subscription list.

## Break the monitor on purpose

In a copy of the monitor change `reports + 1` to `reports + 2`. Point the scenario at the copy. Even the ordinary successful case must now fail. Restore the original. If the mutation had passed, I would check the observation wiring and the activation count before trusting any result.

This property assumes a single writer at a time. A receipt for an earlier commit can legitimately arrive after a later writer has committed. The [concurrency guide](../guides/monitors.md) shows where to move the comparison.

---

[Next · Read the first counterexample](06-counterexample.md)
