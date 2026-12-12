# 10. Restart in the middle of a campaign

[Book](../README.md) / Tutorial · [Previous · Ask the gateway for evidence](09-investigate.md)

At 09:10 an operator rolls out a new version. The new workers need to finish a campaign that began ten minutes earlier.

Imagine two teams. The first saves a row for each subscriber at publication. The second saves a number, “processed through row 3,412,” and reads the current list again on startup. Both can finish a test where nobody subscribes or leaves.

## Make the list move

Try this smaller example on paper.

| Before restart | After Ben leaves |
|---|---|
| 1. Ada | 1. Charlie |
| 2. Ben | 2. Dana |
| 3. Charlie | 3. Eli |
| 4. Dana | 4. Fay |
| 5. Eli | |
| 6. Fay | |

The first two sends succeeded. A worker resumes by skipping the first two rows in the new list. Eli is next. Charlie and Dana disappear from the campaign.

An inbox monitor that created their expectations at publication still knows both are waiting. A monitor initialized from the recovered worker’s remaining jobs couldn't discover the error.

## Compare the same morning twice

Open [the restart experiment](https://ta-verify.exe.xyz/lab?policy=rotate). The lab stores individual jobs, so the pagination bug above stays on paper. This experiment changes a different recovery decision.

1. Clear **Redeploy at 09:10**. The gateway recognizes the retry in A.
2. Select it again. Expand the timeline and compare the two worker submissions.
3. Find the extra `/v2` on the second key. From the gateway’s point of view this is a new message.

The subscriber hasn't changed. The publication hasn't changed. The only difference is how the new code names the work.

## What to save to reproduce it

Keep the published audience, edition, withdrawals, first submission, provider memory, pending jobs and worker versions. Record which response went missing and when the deployment occurred.

A **replay** repeats those choices. A **comparison** deliberately changes one of them. Start by changing only how the worker reconstructs its delivery key. Keep the original gateway and mailbox histories on both sides of the comparison.

---

[Next · How long does a delivery key last?](11-repair.md)
