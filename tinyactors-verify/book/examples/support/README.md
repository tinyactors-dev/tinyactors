# Support lab

Start with [an ordinary report](https://ta-verify.exe.xyz/lab?case=0). Press **Run experiment**. Two people report the same problem. Find the receipt near the end of the list. Does it say two? Now try [a failed write and a retry](https://ta-verify.exe.xyz/lab?case=1). The receipt changes even though the same number of reports were saved.

Each press of Run gives you a new tracker. To see what happens when people return to yesterday's issue, open the [live desk](https://ta-verify.exe.xyz/live). It runs continuously. You can pause the view and read one visit at a time.

This separate example uses an issue tracker. The [Superstack lab](../superstack/README.md) accompanies the current tutorial. If you'd like to follow the code, start with the reporter and the receipts monitor in the table below. The `*.verify.mjs` files show how to describe similar experiments with the Verify API.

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

`checked` means a comparison ran. `wrongCount(2,3)` means the database saved two reports and the receipt said three. `classifierConsulted` tells us the tracker asked for help matching titles. The lab exits successfully when the experiments execute their checks, including cases that demonstrate a product defect. The [Verify command line](../../reference/cli.md) uses a different exit code for a failed property.

## Reproduce the recovery table

```sh
node tinyactors-verify/book/examples/support/lab.mjs --matrix
```

The same drivers and monitors exercise all 24 combinations of edit, lookup, recovery and classifier availability. This run uses a fresh temporary directory for each installation's snapshots and removes it afterward. It keeps the catalog, external services and monitor host alive while restarting the application. Cy signs in after recovery. The lab checks the title and workaround from Cy's read before accepting a comparison.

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
