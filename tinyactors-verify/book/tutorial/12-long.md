# 12. When everyone retries at once

[Book](../README.md) / Tutorial · [Previous · How long does a delivery key last?](11-repair.md)

At 09:13 the gateway comes back. Imagine every delivery actor has the same timer. Thousands wake up in the same second. The gateway begins rejecting requests again.

A retry can be perfectly sensible for one actor and harmful when everyone does it together.

## Give Bob a turn

Bob publishes *Night Shift* to 37 subscribers. His campaign joins the queue just as Alice’s resumes. Suppose the gateway accepts 100 messages per second. Alice has 6,570 ordinary sends left plus Charlie’s uncertain one.

If every one of those 6,571 attempts goes first, Bob waits about 66 seconds before the first slot opens. A service promising a first delivery within 30 seconds of recovery has already broken its promise to Bob. All the individual messages could still arrive exactly once.

Try two schedulers in [the load exercise](../guides/load.md). One drains an entire campaign at a time. The other shares capacity among publications. Measure the time until Bob's first arrival as well as the time until Alice's last one.

## Let tomorrow depend on today

Give each author a publishing calendar. Let readers change addresses and subscription preferences. Let a campaign keep waiting across a deployment. Advance the clock far enough for provider records to expire.

Every morning, ask four questions.

* Which readers are still owed a copy, and how long have they waited?
* Did any withdrawn address receive a **new submission** after withdrawal?
* Can a small publication still reach its readers during a large recovery?
* What happens to an uncertain job when its key is about to expire?

A week of generated activity is useful only if we can tell whether those situations happened. Keep a record of the opportunities each property had to fail. [Operating a world for weeks](../guides/soak.md) explains what to retain and when to stop.

## Take this back to your product

Pick a promise someone could complain about in plain language. Find the place where that person would see it broken. Give a chart the small amount of memory it needs to recognize that moment.

Now think of two ordinary events that could overlap. A deployment and a timeout. A publication and a withdrawal. An edit and a slow queue.

That's enough for a first experiment.

---

[Next · Can Alice still postpone?](13-postpone.md)
