# TinyActors Verify

[Read the book](book/README.md) · [Try the Superstack lab](https://ta-verify.exe.xyz/lab) · [Run the charts](book/examples/superstack/README.md)

Alice publishes to 10,000 subscribers. The gateway stops replying. Should Superstack try again? The [first chapter](book/tutorial/01-first.md) follows one subscriber through two possible histories. You can follow the whole tutorial without installing anything.

## What runs today

The book describes the full Verify toolkit in the present tense. The `@tinyactors/verify` package, general adapters and `ta-verify` commands are designs. The [Superstack campaign](book/examples/superstack/mail.mjs) runs locally in the browser. A [Node harness](book/examples/superstack/check.mjs) exercises real SCXML charts using the TinyActors binding. Superstack and its gateway are simulated. No real mail is sent.

To run the reader only, install the site dependencies and start the server from this directory with Node.js 24.

```sh
(cd site && npm ci --ignore-scripts)
node site/server.mjs
```

Open [the local reader](http://127.0.0.1:8000/). The hosted copy is private to its exe account.

The [scheduling walkthrough](book/tutorial/13-postpone.md) uses a running SCXML monitor with both a model and a small HTTP service. [Run it in the browser](https://ta-verify.exe.xyz/postpone) or [configure test accounts](book/reference/accounts.md). The service captures all five outputs locally, including email and push. The hosted HTTP experiments need the Node binding from the support workspace as well as the reader dependencies.

For the [running service experiment](https://ta-verify.exe.xyz/postpone?case=running-old), start two independent [test installations](book/reference/accounts.md#run-the-service-locally). Set `SUPERSTACK_CONFIG` and `SUPERSTACK_OLD_CONFIG` on the reader to the absolute paths of the guarded and stale account files. The hosted reader uses [two service instances](site/superstack@.service), `superstack@guarded` and `superstack@stale`. The reader can run the episode against these preconfigured targets. It accepts no credentials or target addresses from the browser.

## Separate example · Support desk

[Support lab](https://ta-verify.exe.xyz/support-lab) · [Live desk](https://ta-verify.exe.xyz/live) · [Support contract](book/reference/support.md)

The **lab** starts fresh for each experiment. The **live desk** keeps working when the browser closes. Ann is following the guides and building examples. Cy is trying to keep the build green. Bob, the maintainer, reads the open queue and prioritizes regressions and time lost. Tap a person to see their goal, current chart state, saved links and next appointment.

The [workload](site/journeys.mjs) follows the [support reporting guide](../tinyactors-support/skills/reporting-tinyactors-issues/SKILL.md). A working workaround ends a visit. A failed one can lead to a report, a request for a teammate to reproduce the problem or a draft that gets sent after Bob ships a fix. The tracker decides whether the reporter needs an update or the issue has come back. An update about one ticket can arrive during a call about another.

The [reporters](site/visitor.scxml) and [maintainer](site/editor.scxml) call the support gateway with simulated accounts. The server runs its actual issue charts and SQLite catalog. GitHub, the classifier, local builds and their outcomes are simulated. The workload uses five recurring problems in one repository. The choice weights describe a test scenario and have no calibration against real users.

The lab refuses 23% of repeat report writes and 12% of fix writes in expectation. The [monitor](site/audit.scxml) tracks each issue independently. It compares saves with receipts, search results and issue pages. If a refused fix appears in a notice or reply, an independent reader fetches the issue before recovery. Only observations at the application boundary determine findings.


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

Open [the book](http://127.0.0.1:8000/), [the live desk](http://127.0.0.1:8000/live) or [the support lab](http://127.0.0.1:8000/support-lab). For a different port set `PORT` on the reader. Use `VERIFY_DATA` on both processes to point at the same private directory. The default is `desk-data` under the working directory. These examples use simulated accounts and no production credentials. Keep the reader behind authentication if you bind it beyond localhost.

## What persists

| Part | What survives |
|---|---|
| Browser | Pausing holds the displayed visit in this tab. The worker keeps running. |
| Tracker | The worker rebuilds the application from the same database after a discrepancy. Only one request runs at a time. |
| People | The worker saves appointments, drafts, checkouts, test results and links. A restart signs in again and replays the simulated commit history. |
| Monitor | The monitor keeps its tally through a tracker rebuild. On worker startup it reconstructs each issue from the ledger. Refused attempts leave no ledger entry. |
| History | The page keeps the last 20 visits, latest mismatch and cumulative statistics. Interrupted visits are marked. This is a short history for reading, with no general replay guarantee. |

The worker advances the support clock to the next appointment between visits and refreshes expiring sessions. Tracker rebuilds can lose pending notifications and restart the automatic closure timer. The ledger and simulated commit history grow over time. Check disk use and response time on a long installation. The sample systemd units under `site/` use the layout on `ta-verify` and keep the reader separate from the worker.

For a repeatable run, start with an empty `VERIFY_DATA` directory and set `VERIFY_SEED=11 VERIFY_VISITS=20 VERIFY_BEAT_MS=1` on the worker. These settings choose the same workload, stop after twenty visits and shorten the pauses between calls.

## Check the examples

From this directory, `mise run test` checks local links, embedded samples, JavaScript syntax and XML well-formedness. With the support dependencies installed, run `node --test site/desk.test.mjs` for an accelerated restart test. The [support lab instructions](book/examples/support/README.md) cover the eight examples and the 24 recovery histories.

The application, runtime and [conformance suite](../tinyactors-test/) need no changes. The reader and worker pay the cost of hosting the charts, observing the requests and storing the evidence.
