# TinyActors Verify

[Read the book](book/README.md) · [Watch the live desk](https://ta-verify.exe.xyz/live) · [Run an experiment](https://ta-verify.exe.xyz/lab)

What happens when someone clicks “Try again” and the tracker counts their report twice? The [first chapter](book/tutorial/01-first.md) walks through one example. You can follow the whole tutorial without installing anything.

The hosted reader is private to its exe account. To run your own copy, follow the steps below.

## What runs today

The book describes the full Verify toolkit in the present tense. The `@tinyactors/verify` package, its general adapters and the `ta-verify` commands are designs. The browser lab and live desk work today using the [support application](../tinyactors-support/), its test services and ordinary SCXML charts on TinyActors.

The **lab** starts fresh for each experiment. The **live desk** keeps one issue in a local SQLite database. Ann and Cy report the same problem by link, exact title or a description in their own words. Bob reviews it and updates the workaround. Tap any of them to inspect the running chart and its data. Tap the ledger to see saved changes or the local classifier to see how it matched a report to the issue.

Each attempt to save a repeat report has a 23% chance of refusal until two attempts have failed on that visit. The monitor compares successful saves with receipts and issue pages. Only those observations determine a mismatch. The participants’ private memories help explain what you see and start empty when the worker restarts.

## Run the reader and live desk locally

From the monorepo root, with Node.js 24 and npm, install the dependencies once.

```sh
(cd tinyactors-support && npm ci --omit=dev --ignore-scripts)
(cd tinyactors-verify/site && npm ci --ignore-scripts)
```

In one terminal, start a single worker. It runs independently of the website. Keep one worker per data directory.

```sh
cd tinyactors-verify
node site/desk.mjs
```

In another terminal, from the monorepo root, start the reader.

```sh
cd tinyactors-verify
node site/server.mjs
```

Open [the book](http://127.0.0.1:8000/), [the live desk](http://127.0.0.1:8000/live) or [the lab](http://127.0.0.1:8000/lab). For a different port set `PORT` on the reader. Use `VERIFY_DATA` on both processes to point at the same private directory. The default is `desk-data` under the working directory. These examples use simulated accounts and no production credentials. Keep the reader behind authentication if you bind it beyond localhost.

## What persists

| Part | What survives |
|---|---|
| Browser | Pausing holds the displayed visit in this tab. The worker keeps running. |
| Tracker | The worker rebuilds the application from the same database after a discrepancy. Only one request runs at a time. |
| Monitor | The monitor keeps its tally through a tracker rebuild. On worker startup it reads saved report events from the ledger to recover the count. |
| History | The page keeps the last 20 visits, latest mismatch and cumulative statistics. Interrupted visits are marked. This is a short history for reading, with no general replay guarantee. |

The worker uses real pauses between actions. The support test clock stays fixed. The SQLite ledger grows with each saved report, and reads of a very old issue can take longer. Check disk use and response time on a long installation. The sample systemd units under `site/` use the layout on `ta-verify` and keep the reader separate from the worker.

## Check the examples

From this directory, `mise run test` checks local links, embedded samples, JavaScript syntax and XML well-formedness. With the support dependencies installed, run `node --test site/desk.test.mjs` for an accelerated restart test. The [lab instructions](book/examples/support/README.md) cover the eight examples and the 24 recovery histories.

The application, runtime and [conformance suite](../tinyactors-test/) need no changes. The reader and worker pay the cost of hosting the charts, observing the requests and storing the evidence.
