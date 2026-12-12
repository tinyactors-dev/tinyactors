# 8. Tell a refused write from a missed observation

[Book](../README.md) / Tutorial · [Previous · Follow a commit across ten minutes](07-time.md)

Run the unedited notice scenario.

```sh
ta-verify run notice.verify.mjs --strategy enumerate --events --out notices
```

There are four worlds. In all four, the application tells Ann the issue is fixed. In only one does the catalog reject the write. In two others the verifier deliberately misses a successful observation.

| Variation | Real effect in the fixture | What reaches the monitor before the notice |
|---|---|---|
| `saved` | Write commits | `commit.fixed` |
| `refused` | Write never reaches SQLite | Nothing |
| `hidden` | Write commits | Nothing |
| `silent` | Write commits, inquiry gets no reply | Nothing |

The second and third rows look identical to a passive monitor. That is the most important fact in this exercise. A monitor that convicts on a missing observation would file a false incident.

## Place the fault precisely

```js
t.intercept({
  port: 'catalog', event: 'ledger.append',
  when: d => d.kind === 'fixed'
}, 'refuse')
```

This changes what the application experiences. The handler returns a communication failure and skips SQL. For the third world use `t.omit('commit.fixed')` instead. The database and application exchange their normal messages. Only the verifier misses one.

The monitor has an independent memory of the write. The runner opens a partition for each pair of issue ID and fixing SHA. Its first input can be a notice when the commit was never observed.

```xml
<state id="watching">
  <transition event="commit.fixed">
    <assign location="saved" expr="true"/>
  </transition>
  <transition event="notice.fixed" cond="saved" target="consistent"/>
  <transition event="notice.fixed" target="investigating"/>
</state>
```

The first transition on `notice.fixed` has priority when its condition holds. SCXML chooses it deterministically. The only choice we generated was in the surrounding world.

This monitor has a narrow job. It asks whether an observed announcement calls for investigation. It cannot detect a notification that never arrives. The scenario separately requires a notice and a completed monitor. A general service-level promise about notification delay needs an [obligation with a deadline](../guides/time.md).

---

[Next · Send an investigator](09-investigate.md)
