# Processors and adapters

[Book](../README.md) / Reference · [Support contract](support.md)

An adapter gives a target a place in the world. A processor handles one class of I/O. A driver may call an application that itself consults several processors before it answers.

## Interception

`t.intercept({ port, event, when }, action, { times = 1 } = {})` installs an episode-local rule. `port` and `event` are exact strings. The optional pure predicate `when(data)` sees a copy of the request payload. Match rules in installation order. Only the first matching rule runs. Consume one use when the request arrives, even if the operation later fails. Expired rules are removed. Unmatched calls pass through unchanged. No matching request means no generated decision.

```js
t.intercept({
  port: 'catalog', event: 'ledger.append',
  when: data => data.kind === 'counted'
}, 'refuse', { times: 2 })
```

The action can be a domain. Resolve it after matching and before invoking the delegate. A rule must use an action supported by the port.

| Action | Delegate | What the caller sees |
|---|---|---|
| `'pass'` | Once | Actual answer or failure |
| `'refuse'` | Never | Processor failure, mapped to `error.communication` by the support adapter |
| `'silent'` | Never | No response |
| `'unavailable'` | Never | A domain-specific unavailable reply on a port that defines it |
| `{ delay: '3s' }` | Once, at receipt | Actual completion held for three logical seconds after completion |
| `'loseReply'` | Once | Successful reply withheld. A failed delegate still reports its failure |

Observation of a delegate's committed write takes place at commit, even if its reply is delayed or lost. Cancellation invalidates a pending delivery. It cannot reverse a write. `omit` instead removes one observation on the verifier side. Missing evidence and missing application responses are independent faults.

## Adapter interface

Use `adapter(spec)` from `@tinyactors/verify` as the `target`. List concrete external event names once in `spec.observations`. An undeclared publication is an adapter error. Verify matches these names against chart descriptors. Implement the following functions on the object returned by `open`. Methods may return promises. Only advertise capabilities you can exercise.

```js
import { adapter } from '@tinyactors/verify'

export function localTracker(makeClient) {
  return adapter({
    capabilities: [],
    observations: ['reply.issue'],
    async open(env) {
      const client = await makeClient()
      return {
        async call({ request, role, tool, args }) {
          const result = await client.call(role, tool, args)
          if (result.answer === 'issue')
            env.observe('reply.issue', { ...result, request, person: role })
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
