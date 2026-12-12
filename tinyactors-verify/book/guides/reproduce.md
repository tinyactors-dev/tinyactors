# Turn a failure into a regression test

[Book](../README.md) / Guides

A seed is a good handle while editing a scenario. A durable regression also needs the world it started in, the decisions it consumed and the symptom that must survive simplification.

## Choose a witness

```sh
ta-verify run count.verify.mjs --strategy enumerate --out retry
ta-verify inspect retry
ta-verify replay retry/failures/1.journal
ta-verify shrink retry/failures/1.journal --out retry-small.journal
ta-verify replay retry-small.journal
```

The two replays should exit 1 on the teaching build. Check the first failing event. For `wrongCount`, retain the issue's origin in Ann's filing, the refused pre-commit write, the successful retry and the receipt. A timeout is a different failure, even if a test runner also colors it red.

The shrinker can try removing the public read after the bad answer. Keep that read in the engineering report. It distinguishes a wrong receipt from a corrupt total. The most informative example sometimes has one more step than the smallest failing one.

## Read a divergence

If the report says the decision labeled `classifier` changed, compare the offered values before investigating application behavior. A different branch order, a renamed role or a removed domain member changes the meaning of a recording. Restore the matching module and fixture, then change one dependency at a time.

Never force a replay to succeed by feeding a recorded application reply into the monitor. Replay the external answer from a dependency when it was controlled, then let the application produce a fresh response. If its behavior changes which decision comes next, the original recording may no longer apply. Run the scenario afresh and compare the observable results.

## Keep two tests

1. Pin a reviewed, sanitized witness and its compatible starting image. Replay with `--scenario` against the candidate. Require exit 0 and a completed comparison on the corrected build.
2. Keep a source scenario with both ordinary and refused writes. Enumerate it on every change. Require the intended branches to complete even when the old journal diverges.

A journal from the middle of a long installation may depend on yesterday's checkpoint. Keep its content digest and retention policy together with the witness. Reconstruct sensitive cases using synthetic data before sharing them. See [run files and statuses](../reference/cli.md).

[Back to the book](../README.md)
