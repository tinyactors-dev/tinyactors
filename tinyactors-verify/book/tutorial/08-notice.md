# 8. What does a missing event mean?

[Book](../README.md) / Tutorial · [Previous · Wait for a fix to arrive](07-time.md)

Ann's screen says “Fixed.” Your monitor has no record of the database saving the fix. Is the tracker wrong?

Before you answer, imagine that you were on a phone call with Bob. You asked him to save the fix. The line went quiet for a moment. You didn't hear him say “Done.” Perhaps he didn't save it. Perhaps you missed his answer.

The same distinction matters when we test software.

## Try two experiments

1. Run [Refuse the fix write](https://ta-verify.exe.xyz/lab?case=5). The lab turns down the database request. No fix is saved.
2. Run [Hide a successful write](https://ta-verify.exe.xyz/lab?case=6). The database saves the fix normally. The lab leaves one event out of the copy it sends to the monitor.

In both runs, find `notice.fixed`. Look back for `commit.fixed`. You won't find it in either run.

The lab labels what it did for your benefit. The monitor doesn't receive those labels. From where it sits, the two stories look identical so far. A monitor that reported a bug right now would accuse a healthy tracker in the second experiment.

## Give the monitor a small memory

A commit has an identifier, often called a SHA. We want to remember whether we saw this particular change saved for this particular issue. Verify can keep a separate copy of the monitor for each pair.

```js
const publication = monitor('monitor.scxml', { by: ['id', 'sha'] })
```

Inside each copy, a single yes-or-no value called `saved` is enough. It starts as `false`. Here are the first few lines of [the chart](../examples/support/monitor.scxml).

```xml
<state id="watching">
  <transition event="commit.fixed">
    <assign location="saved" expr="true"/>
  </transition>
  <transition event="notice.fixed" cond="saved" target="consistent"/>
  <transition event="notice.fixed" target="investigating"/>
</state>
```

Two arrows answer to `notice.fixed`. Read them from top to bottom. If `saved` is true, the first applies and the chart goes to `consistent`. Otherwise it takes the second and goes to `investigating`.

That last state gives us room to say something useful and honest. “We saw a notice that needs checking.”

What if the notice never comes? This chart waits. To test whether people get news on time we'd also need to say when we expected it. That's a [different property](../guides/time.md). For now, let's look at the information an ordinary reader could gather about the notice Ann did receive.

---

[Next · Ask a second reader to check](09-investigate.md)
