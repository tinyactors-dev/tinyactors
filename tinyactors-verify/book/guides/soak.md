# Operate a world for weeks

[Book](../README.md) / Guide

Start each simulated morning with yesterday’s unfinished work. Give Alice a weekly newsletter, Bob a nightly edition and Dana subscriptions to both. Let address changes, gateway outages and deployments happen on their own schedules.

## Give each day a purpose

| Interval | What to exercise | Evidence to keep |
|---|---|---|
| First morning | Ordinary campaigns | Baseline delivery latency |
| Next outage | Queues, withdrawals and deferred edits | Oldest unsent key and last consent change |
| Recovery | Competing publications | First and last arrival by campaign |
| After retention expires | An old worker wakes up | Whether its key is still recognized |

Draw intervals around meaningful boundaries as well as sampling typical days. If you model human behavior, state where the rates came from. A stress scenario can deliberately concentrate unusual overlaps.

## Keep the world recoverable

Checkpoint the audience, actor jobs, timers, gateway records, mailbox observations, monitor partitions and random choices together. Periodically resume a copy and compare the next episode against an uninterrupted run. A monitor that loses its memory on restart can turn a duplicate into a first arrival.

Keep the original cause and the later symptom together. A key issued on Monday may first become dangerous on Thursday. Retain a compact index of outstanding and completed promises plus the detailed history around each finding.

Stop or declare the interval inconclusive when observation falls behind, storage fills, or a required partition expires. Report coverage of the overlaps alongside elapsed time. A week with no pending job at deployment gives very little evidence about recovery.

[Back to the book](../README.md)
