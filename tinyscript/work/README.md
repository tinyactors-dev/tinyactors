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
| `mise run work --check` | the files only: schema, ids, priorities, evidence paths, the plan's moved packets |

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
- `<ref path>` is relative to `tinyscript/` and must exist; `lines` is `N` or `N-M`, where
  the audit read it at the audit's commit (not checked: code moves under them).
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

How the core is worked (the maintainer, 2026-12-15: no flurry, nothing half-finished, no rework):

- **One agent at a time changes the core** (`src/`, `builtins/`), and the same agent carries its
  context from one move into the next. Nothing else touches those directories meanwhile; side
  work is limited to files the move cannot reach (tooling, the grammar, documents).
- **Delete first.** A move starts by deleting the mechanism it replaces; the compiler lists what
  breaks, and each broken site is written against the contract below. Where existing code stands
  in the way of the clean shape, the function is written again from the contract, not adapted.
  No second path, no shim, no adapter kept "for now".
- **Main always holds a whole state.** Every push passes `mise run test` and leaves one way to do
  each thing it touched; a step that cannot be made whole stays local until it is. Whole
  increments are pushed at once.
- **A move ends with a review and a checkpoint.** A reviewer who built none of it reads the result
  against the contracts, and `mise run counts` compares the counted suites with
  `tests/counts.txt` (`--write` records a count that got better). The next move starts when both
  hold.

Speed, memory, image bytes and the documents' numbers are measured once, at the end, against
`bench/before.md`, the record of the commit the rework started from.

## The three contracts

Every change to the call path, the natives and the built-ins is built to these. They are the
coordinator's; an agent that finds one wrong says so and does not build around it.

**1. One call.** `ta_call` is the whole call: receiver, callee, new.target, arguments, where the
frame's values start, the return mode and the truth flag. One function of exec is the only way C
calls a function value. It decodes the callee, switches realm, fits the arguments, and enters the
frame or calls the native. `ta_callee_of` is the only decoder of a function value, and its record
has a kind (program, linked, built-in, bound, proxy, native) and the prepared function. Nothing
writes a frame's header after entry. A function's width and lanes are fields, computed once at
prepare. The runtime never starts an image's `dispatch` function: C calls a native as C.

**2. A built-in is its TypeScript; a C kernel is a leaf.** A built-in that can run guest code is
defined in `builtins/*.ts`. A C kernel works on primitives and ordinary records, never calls guest
code, and never answers UNSUPPORTED to mean "this needs the full algorithm". Whether a call runs
the kernel directly or the TypeScript is decided in one place, from the native's row, by one
predicate on the operands (ordinary: no proxy, no accessor, no user coercion), never by a
predicate at a call site. C never builds half an object for TypeScript to finish. Numbers the two
sides share (operations, well-known symbols, hints) are generated into one TypeScript constants
file from the declaration the C enum comes from. A built-in's exports are named by their file's
prefix and what they do (`objCoerce`, `rxTest`); no name carries a plan packet's id.

**3. One row per native.** A native is declared once: id, name, length, receiver requirement,
whether it counts its arguments, constructs or takes a receiver, its TypeScript entry and argument
shape if it has one, and its kernel. Dispatch, the frame a native gets and the route to TypeScript
are read from the row; no second table repeats part of it, and no ladder of id tests finds it.

## What cleared means

An item is cleared when its Done text is true. Its measure counts the remaining uses of the old
mechanism, not the absence of one spelling; a measure that can be met while the Done text is false
is fixed before the item is cleared. A fix in code that a move will replace is either the planned
abstraction or names the item that deletes it. A reviewer who built none of it reads each move's
result against the contracts before the next move builds on it.
