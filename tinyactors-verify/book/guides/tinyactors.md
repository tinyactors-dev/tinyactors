# Connect a TinyActors application at its I/O processors

[Book](../README.md) / Guides

Use the application's normal host factory. In support the [test stack](../../../tinyactors-support/test/stack.mjs) already owns a catalog, simulated clock, stand-ins and a tool gateway. [The lab](../examples/support/lab.mjs) creates a second host for the people and monitors. Keeping that host alive during a service restart lets Cy remember yesterday's link.

## Observe one fact

Start with the catalog processor. The following wrapper fits the synchronous stand-in used by support. Install it on a private catalog before building the stack.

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

Declare each emitted name in the [adapter dictionary](../reference/processors.md), or restrict the wrapper to the declared kinds. Install it once per catalog. A second wrapper after restart would double every occurrence.

To support fault injection, put the **observed delegate** inside `env.process('catalog', event, data, delegate)` in the asynchronous transport. Only apply it to append requests. The ordering matters. If a successful answer is lost, the commit must already have been observed. Translate delivery and failure into the application's normal processor protocol. A synchronous stand-in cannot implement a parked asynchronous answer on its own.

## Connect the other direction

On the driver host, `urn:support` looks up the sender's role, invokes the normal tool and replies on that send. Publish participant observations before delivering the answer. The `urn:findings` processor collects monitor emissions. Keep invoked readers on their own channels. The lab's `ioProcessors` object shows both directions using the pinned Node binding.

Verify the wiring before exploring. A normal filing should yield one call, one commit and one receipt. A refused write should lose only the commit and change the answer. A lost successful reply should preserve the commit. Check that the application still runs its own timers.

Only then advertise virtual time, recovery or structure. A list of transition labels can improve exploration. An application variable in a monitor predicate ties the promise to an implementation detail and can make a broken service agree with itself.

[Back to the book](../README.md)
