# Choosing actions and values

[Book](../README.md) / Reference · [Recipe for dependent payloads](../guides/data.md)

`integer(1, 3)` describes three possible values. We call the set of choices a **domain**. Writing down the domain doesn't pick one yet. Verify chooses when a driver needs an input, when you call `t.draw`, or when a processor receives a matching request.

Import these functions by name from `@tinyactors/verify`. The last column tells you which simpler values Verify tries first when [shortening a failing example](../guides/reproduce.md). Choose values you can send as data to your application.

| Expression | Values | What Verify tries first when shrinking |
|---|---|---|
| `constant(x)` or literal `x` | One value | Keep it |
| `integer(lo, hi)` | Every safe integer in the inclusive interval | Zero if possible, then nearer bounds and smaller magnitude |
| `oneOf(...domains)` | One branch, then one value of that branch | Earlier branches first |
| `frequency([weight, domain], ...)` | Positive integer weights, normalized at selection | Declaration order, independent of weight |
| `pick(values)` | One entry of an ordered array | Earlier entries by stable key or index |
| `record(fields)` | Cartesian product of field domains in key order | Reduce one field at a time |
| `around(duration)` | One millisecond before, exactly at and one millisecond after, dropping negatives | Exact boundary first |
| `d.map(f)` | Apply a pure function to the selected value | Reduce the input to `f` |
| `d.flatMap(f)` | Select from the domain `f(value)` | Regenerate the suffix whenever its prerequisite changes |

A plain object is literal data. Use `record` for nested choices. Empty `pick([])` disables a candidate. If an explicit draw requires an empty domain the run is blocked. Reversed intervals, nonintegral weights, functions as selected values and zero branches in `oneOf` are configuration errors.

```js
import { pick, record, integer } from '@tinyactors/verify'

const domains = [
  { repo: 'tinyactors-dev/tinyactors-napi', parts: ['examples', 'lib'] },
  { repo: 'tinyactors-dev/tinyactors', parts: ['docs', 'website'] }
]
const report = pick(domains).flatMap(r => record({
  repo: r.repo, component: pick(r.parts),
  title: 'Examples fail on first run', minutes: integer(1, 2)
}))
```

There are eight combinations. There is no generated pairing of `lib` and the monorepo. The two possible minute values double the number of cases without adding new issue identities.

## Input functions

A driver binding can compute a domain from `({ role, last, now })`. `last` is that participant's most recent structured reply, initially `undefined`. `now` is the current logical millisecond. The context is immutable. For longer memories use declared chart data and actual messages. Functions must be deterministic for the same context. They cannot inspect the target.

To give two people the same outage duration, draw once and store the result in a variable. If you draw twice, the people can get different answers. Weights affect how often a choice comes up in a sample. During enumeration they can change which branch is tried first, but Verify still tries them all.

## Choice identity

The recording identifies each choice by episode, branch, person or processor, label and occurrence. It stores the answer and a fingerprint of the available choices. Keep labels stable when you reorganize test code. Replay stops if the choices have changed.

When shrinking, Verify can deliberately change an earlier choice and try the later choices again. For example, changing Ann's repository gives her a new list of components. If the shorter story no longer makes sense, Verify discards it. When the tracker assigns an ID, take it from the new reply each time.

[Next · Processors and adapters](processors.md)
