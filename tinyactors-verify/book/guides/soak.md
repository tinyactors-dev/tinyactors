# Operate a world for weeks

[Book](../README.md) / Guides

A good installation changes while you watch. New projects enroll, fixes age, former maintainers lose permissions and agents come back carrying stale links. Decide which memories should survive each interval before choosing the interval length.

## Start from a known workload

Use the daily report in [chapter 12](../tutorial/12-long.md) as a canary. Give the long run its own output directory.

```sh
ta-verify run week.verify.mjs --world office --episodes 90 \
  --checkpoint 7 --strategy guided --seed 811 --out quarter
ta-verify inspect quarter
```

Here ninety days are simulated. To exercise process longevity, run a paced real-time client against an isolated deployment in a separate experiment. Remove virtual advances and use an external arrival schedule. A fast virtual quarter gives little evidence about memory growth per hour of real traffic.

## Set an operating budget

| Inspect at each checkpoint | Investigate when |
|---|---|
| Completed episodes, virtual date and wall duration | Time stops moving or a daily step approaches its limit |
| Live monitor keys, oldest open obligation and child count | Births keep exceeding retirements after traffic stops |
| Distinct participants and issue ages | Every visit still uses a fresh issue |
| Bytes per checkpoint, journal growth and restore duration | A witness may outlive the image it depends on |
| Completed checks by property | A change quietly removes a whole population of checks |

Pause after the first week and rehearse restoration. Preserve the preceding cut until its successor has restored successfully. Pin images referenced by unresolved findings. Separate disposable run data from reviewed regression fixtures.

## Give people things to remember

Keep a reader in `reading` overnight. Retitle the issue during another role's turn. Let the reader choose tomorrow between using the saved link and pasting the old description. A monitor requiring an exact **current** title must now account for that intervening edit. Run the old promise only when its preconditions still hold.

Mix high-volume ordinary days with specific maintenance days. During a simulated dependency outage, cap the number of simultaneous probes so the investigation cannot dominate the workload. Inspect the cap as an inconclusive outcome. Keep the daily control in a separate world so it retains its simple count.

When a new symptom appears, restore the last clean cut into a private fork and [shorten the continuation](reproduce.md). Preserve the original run to learn what happens after the failure.

[Back to the book](../README.md)
