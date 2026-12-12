# Run ordinary SCXML with TinyActors

[Book](../README.md) / Guide

The simplest way to use the charts today is to run the small Node harness. It uses the TinyActors binding pinned by the monorepo’s support project.

```sh
(cd tinyactors-support && npm ci --omit=dev --ignore-scripts)
node tinyactors-verify/book/examples/superstack/check.mjs
```

The check exercises Alice’s chart, then compares the JavaScript mailbox audit with the SCXML verdict for Charlie across 120 campaigns. Open [check.mjs](../examples/superstack/check.mjs) alongside [expectation.scxml](../examples/superstack/expectation.scxml).

## Follow a message through the host

The host compiles named documents with `compileCharts`. An instance of `author` sends a publishing request through `urn:superstack`. The harness records that request and supplies a `published` reply. Alice uses the returned post identifier when she corrects the text.

For each simulation, the harness then creates a fresh monitor. The essential loop looks like this.

```js
const actor = host.spawn('expectation')
for (const {name, data} of observations) actor.send(name, data)
await host.idle()
```

Only Charlie’s records enter this instance. The harness registers `urn:findings` when constructing the host. Capture any send data you need while the processor is handling it. Close the host in a `finally` block.

## Replace one boundary

Keep the chart and change where the observations come from. For a real TinyActors application, observe the publishing request and the test mailbox processor. Supply subscription events independently. If the production application runs in another process, feed the observations over a recorded channel.

Look at state and context when diagnosing a driver. Keep the verdict reproducible from the external observations alone.

[Back to the book](../README.md)
