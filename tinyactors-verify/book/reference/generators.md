# Generator algebra

[Book](../README.md) / Reference · [Recipe for dependent payloads](../guides/data.md)

The following functions are named exports of `@tinyactors/verify`. A domain describes choices. Constructing one consumes no randomness. Selection occurs at an input binding, `t.draw` or a matching processor request. Values crossing an adapter must be serializable and accepted by its contract.

| Expression | Values | Reduction preference |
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

Use a named draw for a shared decision like outage duration. A local variable selected once and reused encodes correlation. Two evaluations of the same domain describe two choices. During enumeration weights affect traversal preference only. A run count is a probability sample only under a stated sampling policy.

## Choice identity

A decision record carries the episode, branch, role or processor, label, occurrence, selected alternative and a digest of its domain. Preserve semantic labels across refactors. Replay stops at a changed domain. A shrink trial may intentionally regenerate dependent choices and discard an invalid trial. Identity supplied by the target flows through replies again. A server-assigned ID is never a random integer merely because it contains digits.

[Next · Processors and adapters](processors.md)
