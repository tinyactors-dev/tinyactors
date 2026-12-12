# Processors and adapters

[Book](../README.md) / Reference · [Superstack contract](superstack.md)

When Alice publishes, Superstack may ask a database to save the post and an email gateway to send it. Each has its own **processor**, the code that carries out a particular kind of request. An **adapter** connects the whole application to Verify. It translates the messages a test sends and reports what happened.

To change the outcome of one send, start with the rule below. To connect your own application, skip to [the adapter interface](#adapter-interface).

## Interception

`t.intercept({ port, event, when }, action, { times = 1 } = {})` changes a matching request for this episode. This example withholds the first successful gateway reply for Charlie.

```js
t.intercept({
  port: 'gateway', event: 'submit',
  when: data => data.subscriber === 'charlie'
}, 'loseReply', { times: 1 })
```

`port` and `event` must match exactly. The optional function `when(data)` gets a copy of the request. It should answer yes or no without changing anything. Verify tries rules in the order you installed them. The first match uses up one turn even if the operation later fails. Unmatched calls go through as usual.

An action can itself be a choice. Verify draws it only when the rule matches. In the table, **delegate** means the original operation, such as the database write. Each processor supports its own subset of actions.

| Action | Delegate | What the caller sees |
|---|---|---|
| `'pass'` | Once | Actual answer or failure |
| `'refuse'` | Never | Processor failure, mapped to `error.communication` by the Superstack adapter |
| `'silent'` | Never | No response |
| `'unavailable'` | Never | A domain-specific unavailable reply on a port that defines it |
| `{ delay: '3s' }` | Once, at receipt | Actual completion held for three logical seconds after completion |
| `'loseReply'` | Once | Successful reply withheld. A failed delegate still reports its failure |

Observation of a delegate's committed write takes place at commit, even if its reply is delayed or lost. Cancellation invalidates a pending delivery. It cannot reverse a write. `omit` instead removes one observation on the verifier side. Missing evidence and missing application responses are independent faults.

## Adapter interface

Use `adapter(spec)` from `@tinyactors/verify` as the `target`. List concrete external event names once in `spec.observations`. An undeclared publication is an adapter error. Verify matches these names against chart descriptors. Implement the following functions on the object returned by `open`. Methods may return promises. Only advertise capabilities you can exercise.

```js
import { adapter } from '@tinyactors/verify'

export function localPublisher(makeClient) {
  return adapter({
    capabilities: [],
    observations: ['post.published'],
    async open(env) {
      const client = await makeClient()
      return {
        async call({ request, role, tool, args }) {
          const result = await client.call(role, tool, args)
          if (result.answer === 'published')
            env.observe('post.published', { ...result, request, person: role })
          return result
        },
        async close() { await client.close() }
      }
    }
  })
}
```

This minimal adapter supports direct calls and one observation. A driver that sends to an I/O processor also needs a transport binding.

| Method | Contract |
|---|---|
| `open(env)` | Fresh isolated instance. `env.now()` reads milliseconds. `env.observe(name,data)` publishes one fact. `env.process(port,event,data,delegate)` applies matching rules around a zero-argument delegate |
| `call({request,role,tool,args})` | One structured result. Adapter publishes its domain observations exactly once |
| `send({type,event,data,role,request}, reply)` | Dispatch a driver send. In virtual time return after scheduling. In real time the method may await the operation. Use `reply(name,data)` at most once on this channel. A child investigator gets a separate role. Route failures as defined by the port |
| `world(event,data)` | Change an external dependency, for targets with `world` |
| `settle()` | Drain current work and park effects awaiting future input. Required for virtual time |
| `now()`, `nextDeadline()`, `advanceTo(ms)` | Absolute logical milliseconds. Return `undefined` for no deadline. The scheduler visits every deadline in order |
| `restart(mode)` | Recover the target, preserving the surrounding world |
| `save()`, `restore(image)` | A consistent cut of target, external dependencies and undelivered effects. The runner saves driver and monitor state separately |
| `structure()` | Return stable chart, state and transition labels and taken edges for guidance. No domain property depends on this feed |
| `close()` | Release resources, including outstanding callbacks and local storage, on success, error and cancellation |

Capabilities are `world`, `effects` (named processor interception via `env.process`), `time`, `recovery`, `checkpoint`, `structure` and `replay`. The last asserts reproducible reconstruction under the recorded environment. Verify rejects a run requiring an absent capability. A target without `time` can be driven in real time. The test doubles and all bookkeeping in a checkpoint obey the same isolation rules as the application.

[Next · Observation routing](observations.md)
