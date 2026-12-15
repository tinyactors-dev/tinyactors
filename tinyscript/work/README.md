# Outstanding work

`mise run work` lists what is outstanding in Tinyscript, most urgent priority first, and
measures each item as it lists it. This directory is its data; read and change it with sxml,
never with another language's XML parser.

| Command | What it does |
|---|---|
| `mise run work` | every outstanding item by priority, with its measure's value now and its target |
| `mise run work --show ID` | one item: problem, evidence, solution, done, the measure and its value |
| `mise run work --clear ID` | clears an item whose measure is met; `--reason TEXT` clears one the maintainer decided against |
| `mise run work --all` | cleared items and the kept properties too |
| `mise run work --priority ID`, `--audit ID` | one priority's or one audit's items |
| `mise run work --check` | the files only: schema, ids, priorities, evidence paths and lines, the plan's moved packets |

It exits 1 when a cleared item's measure fails again (REGRESSED) or a kept property's measure
fails (LOST).

## The files

- `priorities.xml`: the order of work, a `<priority>` per class, most urgent first.
- every other `*.xml`: one `<audit>` of a subsystem at a commit: its verdict, what to keep
  (`<keep>`), and what to change (`<item>`).
- `work.xsd` (the schema), `work.xq` (the queries), `clear.xq` (the update `--clear` applies).

## An item

```xml
<item id="w-payment-reply-settles-once" priority="fix-now" kind="bug" verdict="confirmed" effort="small">
  <title>One line: what is wrong</title>
  <problem>What the code does, and what a caller sees because of it.</problem>
  <evidence><ref path="src/realm.c" lines="3266-3268">what these lines show</ref></evidence>
  <solution>The change, concretely: which mechanism stays, which goes.</solution>
  <done>What is true when it is done, in words.</done>
  <measure at-most="0" baseline="3">grep -c 'pattern' src/realm.c</measure>
</item>
```

- `priority` is an id of `priorities.xml`; `kind` is bug, duplication, structure, limit, drift
  or gap; `verdict` is confirmed (read in the code) or suspected (the item's first step is to
  show it); `effort` is small, medium or large; `after` names items that come first.
- `<ref path>` is relative to `tinyscript/` and must exist; `lines` is `N` or `N-M` within the
  file.
- `<measure>` is a shell command run from `tinyscript/` (`sh -c`, `LC_ALL=C`, two minutes at
  most) whose last output line is an integer. The item is done when that integer is at most
  `at-most`, or at least `at-least`. `baseline` is the value on the day the item was written,
  and it does not meet the target: a measure that already passes measures nothing.
- A measure reads the tree: `grep -c`, `grep -rE ... | wc -l`, `awk`, `find`, `wc`, `sxml`,
  `ast-grep`, `git ls-files`. It builds nothing and runs no test. Where done means "a test
  exists", it counts the test by a name the item fixes; where done means "a mechanism is
  gone", it counts the mechanism's call sites or its definition.
- `<from packet="...">` names the plan packet (`spec/tinyscript.xml`) the item carries on from;
  that packet's status is `moved` and its `work` attribute names the item.
- `<cleared>` is written by `mise run work --clear`, never by hand.

## A kept property

A `<keep id="k-...">` records what an audit found right and why, so a later change does not
remove it by accident. With a `<measure>`, `mise run work` reports LOST when it fails.

## The rework, and its checkpoints

The items are worked in five moves, and the priorities are in that order:

1. `call-contract`: one callable record, one way into a frame.
2. `one-reentry`: the TypeScript built-in is the definition; replay, the call window's routing
   and the return modes go.
3. `semantic-ir`: IR nodes that say what JavaScript means; the pattern matchers and the stack
   machine under the register VM go.
4. `declare-once`, `honest-record`, `consolidate`: the sweeps over what survived.
5. `carried`: features and performance.

`fix-now` items in code that survives the moves are fixed first or alongside.

A move deletes the mechanism it replaces in the same change: no second path, no shim. Every
commit passes `mise run test`. Between moves, `mise run counts` runs the counted suites on a
clean export of HEAD and compares them with `tests/counts.txt`; a count that got worse is fixed
before the next move starts, and `mise run counts --write` records one that got better. Speed,
memory, image bytes and the documents' numbers are measured once, at the end, against
`bench/before.md`, the record of the commit the rework started from.
