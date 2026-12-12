# Support lab

Two reporters, one maintainer and a local copy of [tinyactors-support](../../../../tinyactors-support/). Six SCXML documents exercise the same flows as the [tutorial](../../tutorial/01-first.md). The lab uses the application's pinned Node binding directly. The files named `*.verify.mjs` are the complete Verify scenarios for the book.

## Run the charts directly

From the repository root, with Node 22.23 or 24 and npm, install the support dependencies if needed.

```sh
(cd tinyactors-support && npm ci --omit=dev --ignore-scripts)
node tinyactors-verify/book/examples/support/lab.mjs
```

If you already have a separate support checkout with those dependencies, pass the path to its `tinyactors-support` directory as the last argument of the Node command. The lab runs entirely in process. It uses SQLite in memory, the test login, stand-in GitHub and Jev, and simulated time. No credentials, live MCP endpoint or network access are needed after installation.

## Read the output

Here is the baseline from the support code at monorepo revision `f6eeb4f3e`. The pinned binding is `@tinyactors/node` 0.5.0. Run on a newer service, the same monitors can report different findings.

```text
ordinary           checked checked repeatChecked checked
retry              checked wrongCount(2,3) repeatChecked checked checked
rename             checked classifierConsulted splitAtCommit wrongIssue missingAdvice repeatChecked checked
link               checked checked repeatChecked checked
saved              consistent
refused            suspect noticeContradicted confirmed
lost observation   suspect corroborated
silent probe       suspect inconclusive
```

`checked` means a comparison ran, even when it found a mismatch. `wrongCount(2,3)` means two commits and a reply claiming three. `classifierConsulted` is a diagnostic. The lab exits successfully when the experiments execute their checks, including cases that demonstrate a product defect. The tutorial explains the stricter exit policy for verification runs.

## Reproduce the recovery table

```sh
node tinyactors-verify/book/examples/support/lab.mjs --matrix
```

The same drivers and monitors exercise all 24 histories from [chapter 10](../../tutorial/10-replay.md). This run uses a fresh temporary directory for each installation's snapshots and removes it afterward. It keeps the catalog, external services and monitor host alive while restarting the application. Cy signs in after recovery. The lab checks the title and workaround from Cy's read before accepting a comparison.

```text
histories       24
comparisons     24
consulted        4
wrongIssue       2
missingAdvice    2
```

The last two lines describe the same two histories. Filter the printed rows by `rename describe`. The service splits the issue when the classifier is unavailable in the live and snapshot cases. The rebuild case counts it directly. This matrix uses only the support code in the supplied checkout.

## Find the source

| Open | Follow |
|---|---|
| [lab.mjs](lab.mjs) | The isolated support stack, external choices, observation delivery and driver identities |
| [reporter.scxml](reporter.scxml) | The same report survives a retry |
| [maintainer.scxml](maintainer.scxml) | Bob accepts or retitles an issue and shares a workaround |
| [receipts.scxml](receipts.scxml) | Committed reports accumulate into a count and total time |
| [repeat.scxml](repeat.scxml) | A reader's next report uses the title they just saw |
| [monitor.scxml](monitor.scxml) and [investigator.scxml](investigator.scxml) | Ann's notice starts an investigation only when evidence is missing |

The small lab broadcasts observations to two monitors and uses a single issue and fix key for the third. It drives one client request at a time. It advances the service clock to the GitHub poll and, separately, the monitor clock for the silent probe. No application actor is inspected. See [observation semantics](../../reference/observations.md) before extending the examples to concurrent writes.
