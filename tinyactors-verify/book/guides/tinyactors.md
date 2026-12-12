# Watch a TinyActors application save a report

[Book](../README.md) / Guides

Begin with one question. When the application says it has saved a report, where could someone else see that the save succeeded?

In support, a chart sends a message to the catalog processor. A processor is the part of the application that turns a message into work outside the chart. Here it writes to SQLite. The answer `ledger.written` tells the chart that the write succeeded.

## Listen at that point

The [support tests](../../../tinyactors-support/test/stack.mjs) already know how to make a private catalog. We can put a function around the operation they use. This example assumes the same synchronous database operation as the test catalog.

```js
function observeCatalog(catalog, env) {
  const write = catalog.processor
  catalog.processor = (event, data) => {
    const answer = write(event, data)
    if (event === 'ledger.append' && answer?.event === 'ledger.written') {
      env.observe('commit.' + data.kind, {
        id: data.key, seq: answer.data.seq,
        minutes: data.record.minutes ?? 0, sha: data.record.sha ?? null
      })
    }
    return answer
  }
}
```

The function keeps the original operation in `write`. It calls that operation once. If the answer confirms a save, it sends a copy of the important fields to Verify with `env.observe`. Then it returns the original answer to the application.

Install the wrapper once, before creating the application. If you wrap the same catalog again each time you restart the application, the monitor will count the same save twice. Add the names you publish to [the adapter's list of observations](../reference/processors.md).

## Follow the other side of the conversation

Open [lab.mjs](../examples/support/lab.mjs) and find `ioProcessors`. A **host** runs a group of actors. The lab gives the people and monitors a host of their own. When the reporter sends to `urn:support`, the lab looks up the person's login, calls the tool and returns the answer. When the monitor sends to `urn:findings`, the lab records what it found.

Keeping the hosts separate matters. If the application restarts while Cy is reading an issue, Cy should still remember the title.

## Check your connection

File one issue. You should see one request, one save and one receipt. Next, refuse the write. The save should disappear. Finally, let a write succeed and lose its reply. The monitor must still see the save.

For that last experiment, wrap the observed operation with `env.process('catalog', event, data, delegate)` at the point where the application can wait for an answer. The processor can then delay a reply after the database operation has finished. Simply making a synchronous database function wait would hold up everything else too.

[Back to the book](../README.md)
