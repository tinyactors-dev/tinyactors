# 7. Follow a commit across ten minutes

[Book](../README.md) / Tutorial · [Previous · Read the first counterexample](06-counterexample.md)

Ann has another question. “The maintainer pushed the fix. Why hasn't my agent heard anything?”

Open [notice.verify.mjs](../examples/support/notice.verify.mjs). Ann files the issue against the Node release repository. A maintainer pushes to the **monorepo**, where the source lives.

```js
await t.world('github.push', {
  repoID: 1001,
  sha: 'd'.repeat(40),
  message: 'Build examples\n\nFixes-issue: ' + id
})
```

The fixture now has a commit. The application still knows exactly what it knew before the push.

Read the [project chart](../../../tinyactors-support/charts/project.scxml). Intake and synchronization run in parallel. The synchronization region enters `idle` after a successful poll and schedules `sync.tick` in 600 seconds. On its next `commits.since` response it examines trailers. A trailer can name an issue in another repository. The tracker routes the mention to the owning project.

```mermaid
sequenceDiagram
    participant G as GitHub
    participant S as Support
    participant C as Catalog
    participant A as Ann
    Note over G: Commit exists
    S->>G: commits.since
    G-->>S: Fixes-issue trailer
    S->>C: ledger.append fixed
    A->>S: whoami
    S-->>A: sinceYourLastVisit
```

A single `t.advance('10m')` visits earlier deadlines on the way. Then `t.call('ann', 'whoami', {})` gives Ann a chance to receive her updates. No test sent an internal `fixed` event.

## Find the edge

In a copy select `const variation = 'saved'` in place of the four-way draw. Replace the ten-minute advance with the following lines.

```js
await t.advance(599999)
await t.call('public', 'get_issue', { id })
await t.advance(1)
```

Keep Ann's visit and the final five-second advance. Run with `--events`. On a fresh course fixture with healthy initial polling, the public read sees `new`. One logical millisecond later the poll delivers the commit, and the subsequent visit carries the fix.

Why use an anonymous read? Any signed-in tool call can consume that person's unseen updates. Even an innocent diagnostic read by Ann can change what her next visit tells you. Remember that when you build the investigator.

---

[Next · Tell a refused write from a missed observation](08-notice.md)
