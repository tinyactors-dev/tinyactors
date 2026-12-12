# 9. Send an investigator

[Book](../README.md) / Tutorial · [Previous · Tell a refused write from a missed observation](08-notice.md)

An agent has just told Ann to try the new version. An engineer looking at the run sees no evidence of a fix in the catalog. What could Ann check without administrative access?

Open [the publication monitor](../examples/support/monitor.scxml). Its first move is to preserve the reason for investigating. Its second is to lend the issue ID to a short-lived driver.

```xml
<state id="investigating">
  <onentry>
    <send type="urn:findings" event="suspect" namelist="id sha"/>
    <send event="deadline" delay="5s" id="limit"/>
  </onentry>
  <onexit><cancel sendid="limit"/></onexit>
  <invoke id="probe" type="scxml" src="investigator.scxml" namelist="id"/>
  <!-- The transitions in monitor.scxml interpret the answer. -->
</state>
```

Read [the child](../examples/support/investigator.scxml) from the top. It asks for detail anonymously and checks the ID. A detail that says `new` prompts a second question. Does the issue also appear on the repository's open list? The child learns the repository from detail. The parent keeps the expected SHA to itself. The child returns what it actually found through `donedata`.

## Decide what the evidence warrants

Inspect `ta-verify inspect notices`. Follow each `suspect` to the matching completion.

| Case | Probe observations | Outcome |
|---|---|---|
| saved | No probe | consistent |
| refused | Detail says new, open list contains ID | confirmed, with `noticeContradicted` |
| hidden | Detail says fixed by that SHA | corroborated |
| silent | No detail within five seconds | inconclusive |

The two public reads share a catalog. They establish a contradiction between user experiences in a quiet world. They do not independently establish the storage fault. You know where the fault was injected because you control this experiment. In a busy world check for an intervening regression before accusing the service.

The third row gives you confidence in what Ann can read **now**. It cannot tell you whether the write preceded her notification. Keep the suspicion in the record.

## Try taking the clock away

Remove the final `advance('5s')` in a copy. The silent child's parent remains in `investigating`. The required completion is missing. Restore the advance. Now the chart explicitly decides it has insufficient evidence. Both runs are inconclusive, for different reasons. The latter leaves no live child.

---

[Next · Explain why a rebuild repairs an issue](10-replay.md)
