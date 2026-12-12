# 14. Verify a fix before shipping

[Book](../README.md) / Tutorial · [Previous · Can Alice still postpone?](13-postpone.md)

Put two times on a scrap of paper. The first is 09:00, when Charlie originally expected the post. The second is noon, the time Alice asked for.

Which one should the monitor use?

Keep 09:00 while Alice waits. If the service refuses, keep 09:00. Only a confirmation changes the time. If Alice asked for noon and the server confirmed 11:00, flag that discrepancy too. Otherwise a faulty answer could quietly rewrite the test.

## Give the monitor a memory

Open [embargo.scxml](../examples/superstack/embargo.scxml). Each copy follows one post for one reader. The verifier gives it the requested time and the time in the reply separately.

```xml
<transition event="confirmed">
  <assign location="release" expr="_event.data.requested"/>
  <if cond="_event.data.promised !== release">
    <send type="urn:findings" event="wrongPromise"/>
  </if>
</transition>
```

The monitor then listens for `visible`. A mailbox insertion and a preview containing the headline are both observations of visibility. Each carries a channel name and the time the information first became available. If that time is earlier than `release`, the chart emits `early`.

At noon exactly, the post may appear. At 12:20 we check what **did** arrive. Try [cancel everything](https://ta-verify.exe.xyz/postpone?case=silent). A system that never releases the post is excellent at avoiding early delivery. It fails five checks for Charlie.

## Change the design

Give the schedule a version. Alice's first schedule is version 1. A successful postponement records version 2 and prepares a new job. The old job can still wake up.

| At 09:00 | Old worker | Fixed worker |
|---|---|---|
| Read the queued job | Version 1 | Version 1 |
| Consult the current schedule | Skips this step | Finds version 2 |
| Result | Sends the old email | Discards obsolete work |

[Try the fixed worker](https://ta-verify.exe.xyz/postpone?case=fixed). The deployment and the stale job are still present. We changed the decision at release.

The version comparison must be part of claiming permission to publish. Otherwise a worker could check version 1, pause, let Alice postpone, then resume and send. The [reference service](../examples/superstack/reference.mjs) can check the schedule and make its local channel records visible in a single database transaction.

An external email gateway can't take part in that transaction. Before making an irreversible request, a worker needs to claim the release durably. A postponement that wins first invalidates the old job. A claim that wins first makes the edit too late, unless the gateway can confirm cancellation. If the outcome is unknown, show Alice that it is still being checked. Don't display a successful postponement.

## Make the bug a permanent test

From the monorepo root, install the Node binding once and run the [test file](../examples/superstack/embargo.test.mjs).

```sh
(cd tinyactors-support && npm ci --omit=dev --ignore-scripts)
node --test tinyactors-verify/book/examples/superstack/embargo.test.mjs
```

The first test tries five channels, both orders of handoff and postponement, and the old and corrected policies. That makes twenty histories. For the old policy, the test requires an early exposure on the selected channel. For the corrected one it checks **both** the decision and what Charlie saw. A button that always refused would fail the case where postponement was still possible.

The other tests cover a wrong confirmation, a one-millisecond leak, the exact boundary, duplicate observations, missing mail and incomplete evidence. Try [a gap in the feed](https://ta-verify.exe.xyz/postpone?case=gap). An observer that went offline cannot give Alice a clean bill of health.

These checks tell us what the policy should do. The next question is whether the application we built actually does it.

---

[Next · Connect the verifier to test accounts](15-accounts.md)
