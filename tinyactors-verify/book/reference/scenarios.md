# Scenario modules

[Book](../README.md) / Reference · [Complete example](../examples/support/count.verify.mjs)

A **scenario** is one test file describing who takes part, which application they use, what you want to check and the steps of the story. The file ends in `.verify.mjs`. Here is a complete example for [Ann's first report](../tutorial/01-first.md).

```js
import { scenario, driver, monitor } from '@tinyactors/verify'
import { support } from '@tinyactors/verify/examples/support'

export default scenario({
  target: support(),
  drivers: { ann: driver('reporter.scxml') },
  monitors: { receipts: monitor('receipts.scxml') },
  require: { checked: 1 }
}, async t => {
  const { id } = await t.act('ann', 'encounter', {
    repo: 'tinyactors-dev/tinyactors-napi', component: 'examples',
    title: 'Missing addon', kind: 'tooling', minutes: 20
  })
  await t.call('public', 'get_issue', { id })
})
```

Read the block from `target` to `require` first. The application is support. Ann uses the reporter chart. The receipts chart checks the numbers. We need to see at least one comparison. Now read the two actions at the bottom. Ann encounters the problem, and a reader opens the issue using the ID from her answer.

The function starting with `async t` describes one **episode**, a visit or sequence of visits we might want to repeat. `await` gives each action a chance to finish before the next one starts. To see why `require` matters, remove the final call. Nobody reads the count, so the monitor never gets to compare it. The result becomes inconclusive.

## `scenario(options, episode)`

Export one default scenario per file. Each process running tests loads that file once and can use it many times. Put changing values inside the episode or in actors so one run can't accidentally change the next.

| Field | Meaning | Default |
|---|---|---|
| `target` | A function that connects Verify to a fresh copy of the application for each world | Required |
| `drivers` | Map from stable role names to `driver` specifications | Empty |
| `monitors` | Map from stable names to `monitor` specifications | Empty |
| `require` | Minimum number of times each named observation, finding or monitor completion must occur per episode | Empty |
| `limits` | Partial bounds from [execution](execution.md) | Default bounds |

Paths in specifications resolve beside the scenario file. Relative `invoke` sources resolve beside the invoking chart. Names must be unique within their map. The support fixture reserves `public` for an anonymous reader. An episode is an async function that returns after its last intended action. Use the supplied operations for choices, delays and I/O. Unrecorded randomness or file reads break replay.

## `driver(source, inputs = {})`

`source` names an ordinary SCXML file. Each input key is a concrete, externally supplied event. Its value is a [domain](generators.md), a literal payload, or a function from the visible driver context to a domain. Verify never manufactures replies just because transitions mention them.

A role owns its login across driver invocations. A driver instance starts on the first action. It keeps its data until the chart ends, the world closes or the instance is cancelled. A subsequent action after a top-level final starts a fresh instance. The role stays available to `t.call` after its chart ends. An idle driver stays alive across episodes in a persistent world. Use distinct roles for concurrent sessions with independent knowledge.

## Episode operations

| Operation | Result and timing |
|---|---|
| `t.draw(label, domain)` | Synchronously select a value. Repeated labels are distinguished by their occurrence within the episode |
| `t.lastInput(role)` | Read the last external driver input `{event, data}` sent to this role, even if the chart has since finished. Initially undefined |
| `await t.act(role, event, payload)` | Deliver one driver input with that literal data. A script may supply an explicit external event even when there is no generator binding |
| `await t.act(role, event)` | Draw from that event's binding. A missing binding is an error |
| `await t.act(role)` | Select an eligible bound event and payload, in declaration order for enumeration. No eligible input makes this step blocked |
| `await t.call(role, tool, args)` | Make a client request through the adapter, returning its structured result and publishing the same observations as a driver request |
| `await t.world(event, data)` | Deliver an external change to the environment and settle. The adapter defines the allowed changes |
| `t.intercept(match, action, options)` | Install a [processor rule](processors.md). Returns a function that removes it |
| `t.omit(name)` | Suppress the next observation of this exact name before fan-out. The application still receives the original I/O result |
| `await t.advance(duration)` | Advance virtual time through every intervening deadline and settle at the destination |
| `await t.restart(mode)` | Ask the adapter to recover the application. External drivers, monitors and clock continue |
| `await t.parallel(branches)` | Run labeled branches under the scheduler. Returns a map of branch results after all complete |

`act` settles work runnable at the current time and returns the last structured tool result for that driver turn, or `undefined` if there was none. If a driver sends a report and then reads the issue, the result is the **read**. Every reply is still observable. A driver waiting for a delayed answer stays in that state. Advance the clock before supplying its next input. Direct `call` waits for a reply. Give another branch control of time if the reply needs a future deadline.

`parallel` accepts a plain object of async functions taking a branch-local `t`. Branches share the world. Use different roles if their actions can overlap. An uncaught script error aborts the episode as a harness error. A domain refusal, such as a tool answering `failed`, is a regular result.

## Source of truth

An external input is eligible for automatic selection if the active driver configuration has a matching event descriptor and the binding has values to offer. Verify includes ancestor states and active parallel regions. Guards that depend on a payload are decided by the interpreter when the input arrives. A discarded input consumes an action and earns no transition coverage. Send the event once even when several transitions match.

For a fixed journey, explicit `act` is useful for preconditions. Put automatic choice at the points where either branch has a meaning. The [title experiment](../examples/support/title.verify.mjs) fixes who visits first and leaves retitling and linking open.

[Next · Generators](generators.md)
