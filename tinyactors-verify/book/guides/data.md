# Choose values that belong together

[Book](../README.md) / Guides

Imagine giving Cy a link to issue 19 in a project that has only one issue. We could learn something about broken links, but we won't learn whether Cy can report Ann's problem again.

When two pieces of information belong together, ask where someone would get the second one. Usually it comes from something they picked or something they were told.

## Use a previous answer

Let Ann file the issue. Give Cy the ID from her receipt. Then let Cy read the title from the issue page.

```js
const filed = await t.act('ann', 'encounter')
await t.act('cy', 'open', { id: filed.id })
await t.act('cy', 'link', { minutes: 50 })
```

The [reporter chart](../examples/support/reporter.scxml) remembers the reply to `open`. If the tracker starts assigning IDs differently tomorrow, this test will still use the one Ann got today.

## Make a choice in two stages

What about Ann's first report? Say she works in one of two repositories. Each repository has its own list of components. We want a person who picked the Node repository to be able to pick `examples` or `lib`. The other repository offers `tinyactors-napi`.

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

Read `flatMap` as “once you've picked a workspace, here's what you may pick next.” The function gets the chosen repository and its parts together. `record` builds a report using that particular list. The weights in `frequency` make shorter costs more common when sampling.

Bind this to Ann with `driver('reporter.scxml', { encounter })`. Drawing from the same generator for Cy would give Cy a new choice. Passing the chosen ID keeps the people connected.

## Check the opposite mistake

Two reports about different problems should stay separate. Pick a row from the table as a unit. With the classifier unavailable, file the two titles in the same component and read the issue list.

| First title | Second title | Expected issues |
|---|---|---:|
| Example fails to compile | Example fails to compile | 1 |
| Example fails to compile | Memory leak at runtime | 2 |
| 示例无法编译 | 示例无法编译 | 1 |
| 示例无法编译 | 运行时内存泄漏 | 2 |

The last pair means “Example fails to compile” and “Memory leak at runtime.” The course tracker combines them. A test that copied the tracker's spelling rules could miss the mistake. We know these are different problems because we chose the examples for their meaning.

See the [generator reference](../reference/generators.md) for more ways to make related choices.

[Back to the book](../README.md)
