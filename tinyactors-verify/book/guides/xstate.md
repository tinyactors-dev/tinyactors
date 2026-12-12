# Use a chart you wrote in XState

[Book](../README.md) / Guides

Suppose your application already runs in XState. You can keep it there. All the reporter needs is a way to ask a question, and all the monitor needs is a trustworthy copy of the question and the answer.

## Get your bearings

If [Cy's chart](../examples/support/reporter.scxml) is your first encounter with SCXML, compare this small piece of XState v5 with [chapter 2](../tutorial/02-people.md).

```js
import { createMachine, assign } from 'xstate'

const reader = createMachine({
  initial: 'opening',
  context: { issue: null },
  states: {
    opening: {
      on: {
        issue: {
          target: 'reading',
          actions: assign({ issue: ({ event }) => event.data })
        }
      }
    },
    reading: {}
  }
})
```

An event like `{ type: 'issue', data: { id: 7 } }` moves the reader from `opening` to `reading`. The action puts the answer in `context.issue`. In the book's SCXML you'll see `event="issue"`, `target="reading"` and `<assign>` in the corresponding places. Both versions can remember the same answer.

## Pass a request to your application

An **adapter** is the small piece of code that translates between the test and your application. Start by writing down how your own machine accepts a request and where it returns an answer.

For this example, assume you have a function `makeMachine`. It takes a callback for completed requests. Our application accepts `tool.call` events and calls back with `{ request, result }` when done. Those names belong to this example. Use the message names your own application understands.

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

Think of `pending` as a stack of numbered claim tickets. When the answer arrives, the number tells us who was waiting. We put the ticket in the map before calling `send` because the machine might answer immediately.

Create the connection inside the adapter's `open` function. Publish one observation for the request and another for the reply, as in [the MCP example](mcp.md). Start with `--clock real`. Before using this small example in a busy service, handle errors, missing replies, cancellation and timeouts too.

## If you have an SCXML export

Try the same requests against the original machine and the exported one. Do both send the same messages and give the same answers? Check a delayed action that gets cancelled and an action that runs JavaScript. An export can keep the arrows but lose what an action did.

If the export is a driver, you can use `driver(path, bindings)` once its expressions and messages work in the chosen interpreter. For a whole application, use the [adapter interface](../reference/processors.md). The same approach works with other statechart libraries.

[Back to the book](../README.md)
