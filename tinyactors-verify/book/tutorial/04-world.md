# 4. Put a fault in the world

[Book](../README.md) / Tutorial · [Previous · Choose what a person can supply](03-data.md)

Open [count.verify.mjs](../examples/support/count.verify.mjs). From here on use the supplied files so your edits in the previous exercise stay available for comparison.

You are going to refuse a single catalog write. Which one?

If you fail the first write after boot, the catalog may still be recording repository inventory. If you fail the next report unconditionally, Ann may never get an ID. Pick a point in the protocol where the application has told you what it is trying to do.

```js
t.intercept({
  port: 'catalog',
  event: 'ledger.append',
  when: d => d.kind === 'counted'
}, oneOf('pass', 'refuse'))
```

The runner installs the rule after Cy opens the issue. No request has been selected yet. When the issue chart sends an append of kind `counted`, the processor has the real issue ID, person and cost in hand. The only remaining choice is whether this write goes through.

```mermaid
sequenceDiagram
    participant C as Cy
    participant S as Support
    participant P as Catalog processor
    participant D as SQLite
    C->>S: report_issue
    S->>P: ledger.append(counted)
    alt pass
        P->>D: append and project
        D-->>P: committed
        P-->>S: ledger.written
    else refuse
        P-->>S: error.communication
    end
    S-->>C: receipt or failure
```

Try both branches with `ta-verify run count.verify.mjs --strategy enumerate --events`. Expect a nonzero exit. Keep the failing output. In the refusal branch you should see `reply.failed` before another `call.report_issue`. The rule has one use. The second write passes.

The chart retains the report after failure. The episode chooses to retry once.

```js
const answer = await t.act('cy', 'describe')
if (answer.answer === 'failed') await t.act('cy', 'retry')
```

On success the reporter proceeds to a read. On failure it waits for a decision, so the failed tool reply is the last result of the turn. The call site works in both cases.

## A fault worth keeping separate

Try sketching the expected count if the database commits the record and only the acknowledgement disappears. The service might time out and Cy might send another request. Now there could be *two* legitimate inserts under the protocol. You would need an operation identity and a retry policy to call that a duplicate. Refusing before SQL gives us a sharper claim. Exactly one of Cy's writes can have contributed to the count.

---

[Next · Keep an independent count](05-monitor.md)
