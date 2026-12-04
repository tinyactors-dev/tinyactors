# Types as facts: a prototype in Bun

**Experiment, not a release.** It tests the idea in
[docs/proposals/tinyscript-types-as-facts.md](../../docs/proposals/tinyscript-types-as-facts.md)
with Bun standing in for tinyscript. Nothing here is part of any project's build or tests.

The idea: translate a TypeScript program P into JavaScript, P_t. P_t is a checker specialized
to P (Futamura's first projection). Running P_t proves facts a compiler can use: a slot instead
of a property lookup, an unboxed number, a tag compared as an integer. The relation behind the
facts is not tsc's. It is a small, sound unification with rows, and what it cannot prove stays
dynamic.

```sh
bun install
bun run.mjs            # writes build/, prints the report (also build/report.md)
bun run.mjs --verbose  # also lists the built-in calls
```

It runs in about two seconds and exits non-zero if anything fails.

## What it does

For each sample in `samples/`:

1. **P → P_t.** `lib/gen.mjs` uses TypeScript's package as a parser only and writes
   `build/<sample>.pt.mjs`:
   - each type alias becomes a JavaScript function over `T` (`lib/t.mjs`), memoized per
     instantiation;
   - each function becomes a function that interprets its body over types (`lib/analysis.mjs`).

   TypeScript's utility types (`Partial`, `Pick`, `Omit`, `Record`, `ReturnType`, ...) are
   written in TypeScript in `lib/prelude.ts` and go through the same generator.
2. **The type-level half, against tsc.** Each `Probe*` alias in a sample is evaluated by P_t
   under fuel, then compared with the type tsc gives it. tsc's type is read into `T`
   (`lib/oracle.mjs`), so two types are compared, not two printers.
3. **P_t as P's checker.** Each exported function is run once as an entry, with its arguments
   from outside P. Every call inside P makes a copy for its argument types
   (monomorphization). Out come facts, hints and the proposal's step-0 counts.
4. **Soundness by execution.** `lib/instrument.mjs` rewrites P so that each fact is asserted
   and each check runs where the compiler would put it. `lib/facts-runtime.mjs` records what
   happens. The harness runs plain P and asserted P on the same scenarios (`samples/*.drive.mjs`)
   and requires:
   - the same results from both;
   - no violated fact.

   A check that fails at run time is the generic path a compiler would take, so the facts behind
   it are not asserted.
5. **Controls.** The same harness runs analyses with one rule switched off. Each must be caught
   violating facts; this shows the harness can catch an unsound analysis.

## Results (2026-12-04, Bun 1.4.4, TypeScript 5.9.3)

tsc reports no errors on the samples. The one expected error, TS2589 on `ProbeLoop`, is marked
`@ts-expect-error`.

**The type-level half:** P_t agrees with tsc on all 14 probes:

- recursion over tuples with `infer` (`Reverse<[1, 2, 3]>` is `[3, 2, 1]`);
- distributive conditionals (`IsText<"open" | 42 | string>` is `boolean`);
- template literal types in both directions (`` `order.${Status}` ``, and `infer` out of one);
- `Pick`, `Partial<Omit<...>>`, `Required`, `Record`, `ReturnType`, `Parameters`;
- a tail-recursive count to 10.

A type that never finishes (`Count<[]>`) runs out of fuel and becomes dynamic, which matches
tsc's `any`. The most fuel a finishing probe used was 88 steps.

**Facts, one row per sample:**

| sample | parameters annotated | read sites | slots: proved / after a check / own check | built-in | dynamic | copies (by allocation site / by layout) |
|---|---|---|---|---|---|---|
| orders | 6 of 6 | 19 | 4 / 13 / 2 | 0 | 0 | 20 / 12 |
| checkout | 4 of 6 | 22 | 0 / 9 / 4 | 3 | 6 | 8 / 6 |
| subscriptions | 8 of 8 | 15 | 4 / 7 / 3 | 1 | 0 | 11 / 7 |

Together: 46 of 56 read sites are slots. The facts also include:

- switches on a tag become jump tables, and tag compares become integer compares;
- numbers stay unboxed (`prorate`, `lineTotal`, `subtotal`);
- the generic `byId<R extends { id: string }>` gets one copy for plans and one for
  subscriptions, each with its own layout.

The 6 dynamic sites are in checkout:

- the reads behind `as Cart`;
- the two reads of the unannotated `discount(cart, percent)`.

For each, P_t prints a hint, for example:

> `cart` of `discount` is used as { total: number; shipping: unknown }: annotate it

`fromJSON` (cast) and `fromJSONChecked` (annotated) are the same function written both ways. The
cast leaves 4 dynamic reads. The annotation gives one boundary check and slots after it.

**Soundness:** 22 scenarios ran, and 0 facts were violated. They include:

- a library that adds a property to the cart it audits;
- a library that returns a receipt with a string amount;
- JSON in another key order;
- a line with a string price.

Plain P and asserted P gave the same result in every scenario. 109 reads were asserted. 16 took
the generic path after a failed check.

**Controls:** all three were caught:

- **No aliasing rule** (a foreign call leaves layouts alone), checkout: 3 violations. The first:
  `cart.customer` read as a slot of `{customer, currency, lines}` after `audit` had added
  `auditedAt`.
- **Casts trusted**, checkout: 2 violations. JSON in another key order broke the slot of `.lines`.
- **No aliasing rule**, subscriptions: 1 violation. `tag(note)` adds a property through
  `as any`.

## What the prototype changes in the proposal

- **A record's proof belongs to the flow, not to the record.**
  - Flow-sensitive: whether a record is proved (built by P), checked or stale. A check made in
    one branch says nothing in the other, and an element taken from an array is a new object
    each time it is taken.
  - Flow-insensitive, weakening only: a record's fields, whether its layout is fixed, and
    whether it escaped. The analysis repeats until no record changes (two passes on each
    sample).
- **Most slots in an entry function come after a check, not proved:** 29 of 46. The check at
  an entry or a boundary is where a fact costs something. The proved slots are in copies that
  P's own code calls with records it built.
- **Elements of an annotated array are checked one by one**, at their first read in each
  iteration (`report`'s `order.kind`). That is what a shallow check means for arrays.
- **Copies by allocation site multiply.** `lineTotal` has 6 copies, and the samples have 39
  copies where keying by layout would give 25. The prototype keys by allocation site because a
  callee's changes to a record then reach its callers. A compiler would key by layout and carry
  a summary of each copy's effects. That summary is not built or tested here.
- **A read of a dynamic value is a foreign call**, because the property may be a getter. Only
  values from `JSON.parse` and the built-in constructors are exempt. tinyscript can know more:
  objects its own literals made have no accessors.
- **An annotation of `any` constrains nothing,** and the precise value flows on. Copies follow
  the arguments, not the annotations.
- **Built-ins are part of the profile:** their effects must be modelled, not only their result
  types. `Object.assign` and `Object.defineProperty` change layouts, so they are not built-ins
  here, and a sample that used them would need them modelled first.

## What it does not show

- **Speed.** Facts are counted and asserted, not compiled. The gain is for the instruction gate
  (g-instructions) to measure on tinyscript.
- **The corpus.** The samples are mine and well annotated. Step 0 on tinyscript's corpus, which
  lives on its branch, decides whether steps 1 and 2 pay.
- **Constructs outside the subset:**
  - classes and `this`;
  - `async`, generators, `try`, `delete`;
  - closures that keep records past a call;
  - module-level mutable state;
  - records with optional fields (`Partial<...>` is dynamic as a fact);
  - intersections of unions, overloads.
- **The relation against tsc's.** Only the type-level half is compared with tsc. The facts are
  tested by running P, not against tsc's checking, which they do not try to match.

## Files

| file | what it is |
|---|---|
| `lib/t.mjs` | `T`: interned types, fuel, `alias`, `cond`/`distribute`/`match` with `infer`, `keyof`, `index`, `mapped`, `template` |
| `lib/gen.mjs` | P → P_t, for types and for function bodies |
| `lib/prelude.ts` | TypeScript's utility types, as lib.es5.d.ts writes them |
| `lib/analysis.mjs` | the abstract interpreter P_t calls: unification with rows, narrowing, records and their proofs, the aliasing rule, copies |
| `lib/oracle.mjs` | tsc: diagnostics, and its type of each probe read into `T` |
| `lib/instrument.mjs`, `lib/facts-runtime.mjs` | P with its facts asserted, and what the assertions call |
| `run.mjs` | the whole run and its report |
| `samples/` | orders, checkout (with a payment library as plain JavaScript), subscriptions; a `*.drive.mjs` per sample |
