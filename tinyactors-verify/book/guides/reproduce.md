# Save and shrink a failure

[Book](../README.md) / Guide

A report that says “sometimes after a deploy” is hard to act on. Save a run that identifies one subscriber, one post, the missing response and the first point where the mailbox violated the promise.

## Record a baseline

The [browser experiment](https://ta-verify.exe.xyz/lab?policy=rotate) updates its address as you change controls. Copy that address to share a deterministic example. A generated run needs more evidence, including the version of each chart, the generated choices, delivery order, virtual clock and dependency outcomes.

In the Verify command interface, use a fresh output directory for the first failure.

```sh
ta-verify run timeout.verify.mjs --strategy enumerate --out first
ta-verify replay first/failures/1.journal
ta-verify shrink first/failures/1.journal --out short.journal
```

## Keep the same failure

If the signature was a duplicate for one logical delivery, a shorter story that loses a message has changed the subject. Require the same monitor, finding and logical recipient. Regenerate assigned identifiers from the new replies.

Remove an unrelated publication. Remove the typo. Reduce the audience. Try removing the deployment last. A duplicate caused by a changed key should disappear when there is no upgrade. A duplicate caused by blind retry can survive.

Keep the smallest reproducible story you found, the original run and a healthy control. A random seed alone cannot reconstruct a different gateway's past responses. See [journal semantics](../reference/cli.md).

[Back to the book](../README.md)
