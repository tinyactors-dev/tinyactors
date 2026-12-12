# Save a bug so you can test the fix

[Book](../README.md) / Guides

Suppose a colleague has ten minutes to look at the [extra report](../tutorial/06-counterexample.md). You want to give them a test they can repeat, along with a short explanation of why the result is wrong.

## Keep the starting point

A **seed** is a number that lets a generator repeat a sequence of choices. It's useful while you're editing a test. Once the application or the list of choices changes, the same number can lead somewhere else.

For a bug report, keep the **journal**. It's a record of the choices, timing and outside answers that led to a failure. Keep the matching application version and any checkpoint the journal starts from.

```sh
ta-verify run count.verify.mjs --strategy enumerate --out retry
ta-verify inspect retry
ta-verify replay retry/failures/1.journal
```

In the course example the replay reports `wrongCount` and exits with code 1. That's the result we wanted at this stage. A colleague can see the same mistake.

## Find a shorter story

```sh
ta-verify shrink retry/failures/1.journal --out retry-small.journal
ta-verify replay retry-small.journal
```

**Shrinking** means trying simpler versions of the test and keeping those that still show the same mistake. It might remove a visit, reduce a number or shorten a delay. A timeout in a different part of the test doesn't count as reproducing the wrong receipt.

Keep the read after the receipt in your explanation, even if the shorter test leaves it out. That extra answer is how we know the database still has the right total.

## Try the candidate fix

Use `ta-verify replay retry-small.journal --scenario corrected.verify.mjs` with your corrected version. Look for a completed comparison and a correct receipt. Run the ordinary case as well.

If Verify reports **divergence**, it couldn't follow the recording. Look at the first decision it couldn't make. Did someone rename a person or remove a choice? Run the old version to establish the starting behavior, then test the changed version directly. A recording that no longer fits can't tell you whether the bug was fixed.

Before sharing a journal, check it for private information. A small example with invented names and data is often the easiest one for a colleague to keep as a permanent test.

[Back to the book](../README.md)
