# 6. Why neither choice works

[Book](../README.md) / Tutorial · [Previous · Remember what Charlie is owed](05-monitor.md)

A customer sends you two copies of *Spring tides*. A colleague replies, “I checked the job table. It says delivered once.”

Both people can be right.

The job table describes how the worker finished. The inbox describes what happened to Charlie. To see how they came apart, start with the history that sent two copies. Then remove everything you can.

## The shortest useful story

1. Charlie is owed a copy.
2. The gateway accepts it and delivers it. The receipt never reaches the worker.
3. The worker times out and tries again.
4. The gateway treats the retry as fresh work. Charlie receives another copy.

The typo and the deployment disappeared. The duplicate survived. Making a failure easier to explain this way is called **shrinking**.

Now take away the first acceptance too. Keep the worker's input exactly as it was. In this history the retry is the only thing standing between Charlie and an empty inbox.

## Look through the worker’s eyes

| Information available when deciding | A | B |
|---|---|---|
| Delivery key | Same | Same |
| Submission attempted | Yes | Yes |
| Receipt recorded | No | No |
| Timeout | Yes | Yes |
| Copies already delivered | Hidden | Hidden |

A choice based only on these inputs has to work in both histories. Sending again can violate **at most once**. Stopping can violate **at least once**. Waiting forever avoids a decision and misses the deadline. A coin toss only changes the odds.

This argument depends on the gateway treating each submission independently, with no dependable way to learn its outcome. It also assumes the original acceptance will lead to one delivery. Under these conditions no local retry policy can guarantee exactly one copy.

## What a failing test can teach us

We started with a bug report. We ended up with a question for the person choosing an email provider.

> Can I give two attempts the same identity, and how long will you remember it?

A database transaction inside Superstack cannot answer that question for a separate gateway. We’ll try a provider that can in chapter 11. First we need to decide how long Charlie should wait.

---

[Next · Give delivery a deadline](07-time.md)
