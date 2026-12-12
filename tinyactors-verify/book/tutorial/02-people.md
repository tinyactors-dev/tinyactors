# 2. Give Ann and Cy a memory

[Book](../README.md) / Tutorial · [Previous · Count the reports](01-first.md)

Cy can learn about the issue from Ann. The server assigns the ID. Ann gives Cy the link. Cy opens it and uses the displayed title in a new report.

Open [reporter.scxml](../examples/support/reporter.scxml). You run this same document twice. Give each instance a separate identity.

```mermaid
stateDiagram-v2
    [*] --> available
    available --> submitting: encounter
    available --> opening: open
    opening --> reading: issue
    reading --> submitting: describe or link
    submitting --> deciding: failed
    deciding --> submitting: retry
    deciding --> finished: leave
    submitting --> checking: receipt after reading
    submitting --> finished: first filing
    checking --> finished: issue
    finished --> [*]
```

The chart declares two pieces of data. `issue` is what the person read. `report` is what they decided to send. The distinction matters on retry. Suppose Bob edits the title while Cy is waiting. Rebuilding the payload from a fresh query would silently change Cy's request.

This transition captures what Cy actually saw.

```xml
<transition event="issue" target="reading">
  <assign location="issue" expr="_event.data"/>
</transition>
```

When Cy chooses `describe`, the chart constructs a report using that response. Only the minutes come from Cy. When Cy chooses `link`, it includes the issue ID too. Both paths enter the same state.

```xml
<state id="submitting">
  <onentry>
    <send type="urn:support" event="report_issue">
      <content expr="report"/>
    </send>
  </onentry>
  <transition event="failed" target="deciding"/>
  <transition event="filed counted" cond="issue !== null" target="checking"/>
  <transition event="filed counted" target="finished"/>
</state>
```

The chart accepts either receipt. A new issue is a perfectly intelligible answer to a human. Whether that answer is correct depends on what happened to other participants. Leave that judgment with the monitor.

## Hand over the link

In `first.verify.mjs` add `cy: driver('reporter.scxml')` to `drivers`. Replace the public read with these lines.

```js
await t.act('cy', 'open', { id: filed.id })
await t.act('cy', 'describe', { minutes: 50 })
```

Set `require` to `{ checked: 3 }` and run again. Look for three comparisons.

| When | Count | Minutes known to the monitor |
|---|---:|---:|
| Cy opens the link | 1 | 20 |
| Cy gets a receipt | 2 | 70 |
| Cy rereads the issue | 2 | 70 |

The receipt gives a count. The last read gives both count and minutes. The input to `describe` causes two calls because a person can check their work. `t.act` returns the last result. The observation stream includes both.

Try using `link` instead. The output should still agree. Later, these two paths separate a routing defect from a problem saving data.

---

[Next · Choose what a person can supply](03-data.md)
