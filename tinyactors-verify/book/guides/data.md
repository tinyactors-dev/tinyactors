# Generate related inputs from what people know

[Book](../README.md) / Guides

Start with a sentence you expect to stay true when the data changes. “The same person reporting the same symptom twice contributes two occurrences.” Then ask which values make those two reports the same.

## Bind the smallest independent choice

In [chapter 3](../tutorial/03-data.md), both reports need a repository and component that belong together. The person chooses a workspace first. Use `flatMap` to choose a valid location inside it.

```js
import { pick, record, integer, frequency } from '@tinyactors/verify'

const workspace = pick([
  { repo: 'tinyactors-dev/tinyactors-napi', parts: ['examples', 'lib'] },
  { repo: 'tinyactors-dev/tinyactors', parts: ['tinyactors-napi'] }
])
const encounter = workspace.flatMap(({ repo, parts }) => record({
  repo, component: pick(parts), kind: 'tooling',
  title: 'Examples fail on first run',
  minutes: frequency([8, integer(1, 10)], [1, 50])
}))
```

Use `driver('reporter.scxml', { encounter })` for Ann. Use `t.act('cy', 'open', { id })` to pass on her receipt. Cy reads the actual location and displayed title. Reusing the domain for Cy would draw a second workspace. Sharing a domain is different from sharing a value.

To model a list selection, bind `open: ({ last }) => pick(last?.issues ?? []).map(({ id }) => ({ id }))` after a listing by the same participant. An empty listing offers no choice. Give the driver another action or require a populated listing as part of setup.

## Challenge the opposite promise

Could different problems accidentally merge? Hold the component fixed and take these four pairs, with the classifier unavailable. Choose a row as a unit. The expected relationship comes from the meaning of the symptoms.

| First title | Second title | Expected issues |
|---|---|---:|
| Example fails to compile | Example fails to compile | 1 |
| Example fails to compile | Memory leak at runtime | 2 |
| 示例无法编译 | 示例无法编译 | 1 |
| 示例无法编译 | 运行时内存泄漏 | 2 |

Send independent reports of 20 and 50 minutes. Read `known_issues`. Require one issue with 70 minutes or two with 20 and 50. In the course tracker the last pair collapses into one. Inspect the exact-match path before blaming the model. A monitor that copied the application's title normalization would agree with the bug.

Shrink a failing pair within its labeled class. If removing characters makes both titles empty or changes the meaning, discard that reduction. See [generator semantics](../reference/generators.md).

[Back to the book](../README.md)
