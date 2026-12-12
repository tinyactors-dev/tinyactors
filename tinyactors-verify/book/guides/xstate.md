# Use an XState target or another SCXML interpreter

[Book](../README.md) / Guides

Keep the customer story constant while changing the application engine. Take the participant-side promise from [the repeat experiment](../examples/support/repeat.scxml). It needs a read, a matching report and its answer. The split-at-commit diagnostic is available only on a target exposing the write boundary.

## Run the installed machine

Suppose an XState v5 service accepts `tool.call` and uses an injected action to publish a final `tool.reply` with `request` and `result`. Wrap that contract. Here `makeMachine` takes the completion callback and returns the application's machine. The machine supplies the action that calls it.

```js
import { createActor } from 'xstate'

function connect(makeMachine) {
  const pending = new Map()
  const actor = createActor(makeMachine(({ request, result }) => {
    const entry = pending.get(request)
    if (!entry) throw new Error('Unmatched tool reply')
    pending.delete(request)
    entry.resolve(result)
  }))
  actor.start()
  return {
    call({ role, request, tool, args }) {
      return new Promise((resolve, reject) => {
        pending.set(request, { resolve, reject })
        actor.send({ type: 'tool.call', role, request, tool, args })
      })
    },
    close() {
      actor.stop()
      for (const entry of pending.values()) entry.reject(new Error('Closed'))
      pending.clear()
    }
  }
}
```

Create this bridge in `open`. Pass each adapter call through it, then publish the normalized observations from the [transport guide](mcp.md). Use real time until every timer and promise is under control. A bridge for production workloads must also handle actor error, cancellation, duplicate completions and client deadlines. Test a reply emitted synchronously on receipt. The pending entry must exist first.

## Use an exported chart

If your toolchain produces SCXML, load the exported artifact in the intended interpreter. Check event names, data expressions, raised events, history, invocation and delayed cancellation against the original engine. Run the same sequence of public requests in both and compare ordered effects and answers. An export that omits a JavaScript action can preserve a graph while losing the behavior that matters.

For a different interpreter, implement the same [adapter operations](../reference/processors.md). Supply stable labels for reached edges where available. Verify can use them for guidance. Keep guards, priority and conflict resolution with the interpreter. The drivers and monitors can stay on TinyActors throughout. You can also use a portable exported SCXML **driver** with `driver(path, bindings)` once its data model and sends run on that host.

[Back to the book](../README.md)
