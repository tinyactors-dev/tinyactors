# 5. Teach a chart to keep count

[Book](../README.md) / Tutorial · [Previous · What if the database says no?](04-world.md)

How many marks did you make for Cy? I made one. The first attempt failed before the write. Only the retry added a report.

We can turn that pencil-and-paper exercise into a little statechart. Its job is to listen to events and say when the numbers disagree. We'll call it a **monitor**.

## Decide what to remember

Start with an empty desk. Before anyone files an issue we have nothing to follow. Call this state `waiting`. When the first report is saved, write down its issue number, one report and twenty minutes. Now we're `tracking`.

Try covering the last column of this table with your hand. Work out the two numbers after each event, then check your work.

| Event | What the monitor heard | Reports and minutes |
|---|---|---|
| `commit.filed` | Ann's first report was saved | 1 and 20 |
| `reply.issue` | Cy read the issue | 1 and 20 |
| `reply.failed` | Cy's attempt failed | 1 and 20 |
| `commit.counted` | Cy's retry was saved | 2 and 70 |
| `reply.counted` | The receipt says **3 reports** | 2 and 70 |
| `reply.issue` | Cy read the issue again | 2 and 70 |

Did you feel the urge to change your count when the receipt said three? That's just where we want the chart to speak up.

## Read the monitor

Here is a transition from [receipts.scxml](../examples/support/receipts.scxml). Focus on the line with `reports + 1`.

```xml
<transition event="commit.counted commit.regressed"
            cond="_event.data.id === id">
  <assign location="reports" expr="reports + 1"/>
  <assign location="minutes" expr="minutes + _event.data.minutes"/>
  <assign location="seq" expr="_event.data.seq"/>
</transition>
```

The two names on the first line mean either event can trigger this transition. The second kind is a report that a previously fixed problem came back. Both add an occurrence. The `cond` is a **guard**. It checks that the event concerns the issue we're following. Finally, `seq` remembers where the database recorded the change so we can find it later.

There's no `target`. The chart can update its numbers while staying in `tracking`. It doesn't need to read the whole table again.

## Where do the events come from?

The lab listens at the database processor and at the place where answers reach a person. It gives the monitor a copy of each relevant fact. We call that copy an **observation**.

In Verify we register the chart with `monitor('receipts.scxml')`. Verify can read the event names in its transitions. That's how it knows the chart cares about `commit.counted`. We don't have to type out another list of events to subscribe to.

On each receipt, the chart compares its count with the tracker's. Look for `wrongCount` in the lab. That's a message the monitor sent about a disagreement. We call such a message a **finding**.

There's one more thing to notice. The monitor keeps listening after it finds the error. The last line in our table might be the most useful clue.

---

[Next · Explain the extra report](06-counterexample.md)
