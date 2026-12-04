# tinyscript: types as facts, a program's types compiled to JavaScript

**Status:** Sketch (2026-12-04). An outline from a discussion with the
maintainer, for much later; nothing here is scheduled. No fresh agent
has tried to refute it yet. A prototype in Bun
([experiments/types-as-facts](../../experiments/types-as-facts/README.md))
tests it: section 9.
**Touches:** tinyscript (on its `tinyscript` branch: the compiler's
front end gains a pass that writes a program's types as JavaScript and
runs it; the lowering reads its facts; the profile gains hints),
tinyscript's corpus and gates.
**Not a plan:** ADRs and roadmaps win; tinyscript's plan is
`tinyscript/spec/tinyscript.xml`'s `<plan>`.

## The question

TypeScript's type system is Turing complete: its type-level expressions
are a small functional language. The maintainer asked whether a
program P's types could be translated into JavaScript, P_t, which
tinyscript runs, so that P_t becomes P's type checker; and if shipping
TypeScript's checking is too much, whether P_t can at least make
tinyscript's compilation better. The goal, in the maintainer's words:
squeeze the most out of compilation with the least effort.

The answer this sketch gives: **P_t is a checker specialized to P**
(Futamura's first projection), written as JavaScript and run by
tinyscript at compile time under fuel. Its relation is not tsc's but a
small sound one, unification over a few types with row variables, so
the facts it proves are true, and everything else falls back to what
tinyscript compiles today. It rejects no program.

## Whom it serves, what exists, who pays, what is out

**First, the application developer, and the model writing code for
them:** the same TypeScript runs faster, and the compiler says where an
annotation would make it faster still. **Then the C embedder and the
developer shipping WebAssembly**, whose instruction counts and machine
code improve on both targets (the interpreter, and an engine ahead of
time: [the standalone proposal](tinyscript-standalone.md)).

**What exists:** tinyscript erases types, but already uses them as
guesses with a guard and a fallback: a parameter's layout hint
(`tinyscript.layouts`, `ta_tinyscript_compile_request.layouts`) tries a
slot first and looks the property up when the key differs; numeric
entries are tried first for unannotated parameters; dense integer
`switch`es lower to `br_table`. The instruction gate (g-instructions:
fewer instructions than QuickJS-ng on every workload) measures any
gain.

**Who pays:** tinyscript's maintainers, for a front-end pass, a small
runtime of types written in JavaScript, and the lowering's reading of
facts. Nothing per event or per session: the pass runs at compile time,
and a fact removes work at run time.

**Out of scope:** TypeScript's checking (agreement with tsc, its error
messages); conditional, mapped and template literal types as facts
(they stay dynamic, section 5); reading libraries' declaration files.

## 1. Types are a program, and P_t is the checker specialized to P

Write a runtime `T` that represents types as values, interned so that
equal types are the same object, and translate each type-level
construct into JavaScript over it:

| Construct | P | P_t |
|---|---|---|
| an alias | `type Order = { id: string; total: number; status: "open" \| "paid" }` | `const Order = T.object({ id: T.string, total: T.number, status: T.union(T.lit("open"), T.lit("paid")) })` |
| a generic alias | `type Box<V> = { value: V }` | `const Box = T.alias("Box", (V) => T.object({ value: V }))`, memoized per instantiation |
| a conditional type | `X extends string ? true : false` | `T.distribute(X, (x) => T.assignable(x, T.string) ? T.lit(true) : T.lit(false))`, deferred while `X` is generic; `[X] extends [string]` without `distribute` |
| `infer` | `A extends (infer E)[] ? E : never` | `const m = T.match(a, T.array(T.infer("E"))); return m ? m.E : T.never` |
| recursion | `Reverse<L>` over `[infer H, ...infer R]` | a recursive JavaScript function |
| a mapped type | `{ -readonly [K in keyof O]?: O[K] }` | `T.mapped(O, T.keyof(O), (K) => ({ type: T.index(O, K), optional: true, readonly: false }))` |
| a template literal | `` `order.${S}` `` | `T.template(["order.", S])`, the cross product over unions |
| a function body | `function total(o: Order) { return o.status === "paid" ? o.total : 0 }` | `function check_total() { const o = Order; const paid = T.narrow(o, ["status"], T.lit("paid")); return T.union(T.property(paid, "total"), T.lit(0)) }` |

The last row is where type-level code ends: checking a body is an
abstract interpretation of P over types, one generated function per
function of P, following its control flow. Together the rows are a
checker C partially evaluated on P: **P_t = C specialized to P**.
Everything P_t calls in `T` (`assignable`, `match`, `narrow`,
`property`, inference at calls) is the relation, and the relation is
the checker.

P_t is JavaScript, so tinyscript runs it: at compile time, in a realm
of its own, **under fuel**. A Turing-complete type language gets a
hard bound from the mechanism that bounds every guest; a type that does
not finish within its fuel stays dynamic, and the compiler guesses
less. With the compiler available at run time (`tinyscript:compiler`,
the plan's p2-dynamic-code), the same holds for code compiled inside an
invocation.

Since every input of C is known at compile time, specializing further
(a residual program P_tr with the applicable rules inlined) buys
nothing: running P_t answers every question. A residual program would
pay only for checking again after edits, which is an editor's concern.

## 2. Whose relation: not tsc's

TypeScript's relation is not one clean rule. The checker of TypeScript
7 (the Go port, `microsoft/typescript-go`, read on 2026-12-04;
development continues in `microsoft/TypeScript`) is 60,479 lines in
`internal/checker`: `checker.go` 32,296, `relater.go` 5,044 (189
functions), `inference.go` 1,684, `flow.go` 2,764. Its special cases
are deliberate:

- unsound by choice: bivariant method parameters, excess property
  checks on fresh object literals only, weak types, `{}` accepting
  primitives, `any` as top and bottom, `void` returns accepting
  anything;
- several relations (identity, subtype, strict subtype, assignability,
  comparability), each used somewhere specific;
- shortcuts whose answers are semantics: measured variance used in
  place of structure, "deeply nested" recursion assumed related,
  instantiation limits;
- inference by priorities and passes, literal widening and freshness,
  a catalogue of narrowing forms, compiler options that change answers.

It cannot be translated into `T` mechanically. Its types hold symbols
and resolve their members lazily from declarations (about 9,900
references to the syntax tree), a relation carries state that changes
its answer (`maybeKeys`, the source and target stacks), and error
reporting is woven through its branches (`reportErrors` 196 times in
`relater.go`). Translated whole, it is tsc as a library again.

So `T`'s relation is ours: small and sound. tsc stays what checks a
program's correctness; tinyscript's pass only proves facts.

## 3. The relation: sound unification with rows

**The types facts are made of:**

- primitives: `number`, `string`, `boolean`, `bigint`;
- literal unions of one primitive (`"open" | "paid"`), as enums;
- `T | null | undefined`, as an option;
- records, with a row variable for the fields not named, so passing
  `{id, total, status}` where `{id}` is expected unifies without
  subtyping;
- discriminated unions of records, as tagged sums;
- arrays and tuples;
- functions, with let-polymorphism for generics.

**Everything else is dynamic:** other unions, intersections, `any`,
casts, overloads, conditional and mapped types left after the aliases
are expanded. Dynamic is not an error: it is the tagged representation
with guards that tinyscript compiles today.

**Annotations are constraints, not trust.** An annotation that unifies
with what the code does becomes a fact; one a cast or an `any`
contradicts makes the value dynamic. TypeScript's unsoundness does not
matter, because no type is believed before it is verified.

**No program is rejected.** Where a fact cannot be proved, the
compiler emits a hint instead: "annotate `order` here: its reads
compile without guards". A model that follows the hints gets faster
code, and the annotations it adds are checked by tsc too.

## 4. Libraries are boundaries

A library's declaration files are never read, so the type-level
machinery of zod, xstate or the AI SDK never enters P_t. A value from a
library is dynamic. A local annotation where it enters
(`const user: User = UserSchema.parse(input)`) becomes one shallow
shape check there, a few slot comparisons against `User`'s layout, and
a fact after it; tsc checks the same line statically against the
library's real types, so the two agree where the declaration files are
right and the check catches where they are not. A callback a library
calls gets the same check at its parameters. Checks are shallow: the
outer shape when a value enters, never a wrapper around a function,
which is what made sound gradual typing slow (Takikawa et al., "Is
sound gradual typing dead?"; Reticulated Python's transient checks are
the precedent).

Tinyscript's own built-ins are not libraries: their signatures are
part of the profile, written in the subset, sound.

## 5. The one subtlety: aliasing

A fact about an object's layout holds only while no foreign code can
change the object. The cheapest sound rule: **a record's layout is a
fact from a check until the next call into foreign code**, so checks
sit at function entry for parameters and after foreign calls, never at
each read. Records the checked code made and never let escape need no
check (an escape analysis, later). Built-in prototypes are immutable in
the profile, as SES's lockdown makes them, so `xs.map` is a known
target.

## 6. The steps, most gain for least effort first

Each step is gated by the instruction gate (g-instructions) on the
corpus, on both targets.

0. **Count first.** On the corpus: how many parameters are annotated,
   and what share of property reads have a receiver whose type would be
   a closed record. That says what steps 1 and 2 can remove before any
   code is written.
1. **Facts from annotated parameters and returns** inside function
   bodies: unboxed numbers and booleans, known string operations,
   direct calls; replaces "try the numeric entry first" with certainty.
2. **Record layouts** from annotations and object literals with known
   fields: fixed slots, one check at entry instead of one per read,
   over the existing `tinyscript.layouts`.
3. **Literal unions as tags, discriminated unions as a dispatch** on the
   tag's slot: integer comparisons and `br_table`.
4. **Unification inside functions**, for locals and returns: the same
   facts from fewer annotations.
5. **Monomorphized generics**: a copy per instantiation, each with its
   facts; the largest gain ahead of time.
6. **Rows and escape analysis**: open records, and the remaining
   checks removed.
7. **Type-level expressions as P_t, run under fuel:** aliases and their
   instantiations expanded, simple mapped types (`Pick`, `Partial`,
   `Readonly`) normalized to records, so a fact survives a type written
   through them. Conditional types and the rest stay dynamic until the
   corpus shows they matter.

## 7. Later, and only if wanted: a profile that nudges

The hints can grow into a profile a model is held to: tsc's own flags
(`strict`, `isolatedDeclarations`, `erasableSyntaxOnly`,
`verbatimModuleSyntax`, `exactOptionalPropertyTypes`,
`noUncheckedIndexedAccess`), typescript-eslint's rules (no explicit
`any`, no type assertions, no non-null `!`,
`method-signature-style: property`), and the few rules of tinyscript's
own. Every change the profile asks for keeps the program valid
TypeScript, so tsc's checking gets easier, not different.

To see which of tsc's rules model-written code reaches, the Go checker
can be measured without changes: a `go build -cover` of tsgo run with
`GOCOVERDIR` over the corpus counts every branch of `relater.go`,
`inference.go` and `flow.go`. That is a census of the relation, not a
plan to implement it.

## 8. Open questions

- What step 0 counts: whether the corpus annotates enough for steps 1
  and 2 to pay.
- How often the corpus crosses a library boundary, which decides what
  the checks cost.
- Whether a model writes the boundary annotations reliably, once the
  hints exist (the blind corpus, `p0-corpus-blind`, can tell).
- Where P_t runs: in the compiler's own realm per compilation, or
  through `tinyscript:compiler` as guest code; and how much fuel a
  compilation grants it.
- Whether tsgo builds with `-cover` unchanged (unverified), should the
  census of section 7 be wanted.

## 9. What a prototype in Bun showed

[experiments/types-as-facts](../../experiments/types-as-facts/README.md)
generates P_t from three samples with Bun in tinyscript's place, then runs
P with every fact asserted (2026-12-04).

**What held:**

- **The type-level half agrees with tsc** on 14 probes: recursion with
  `infer`, distribution, template literals both ways, and the utility
  types from a prelude written in TypeScript and compiled by the same
  generator. A type that never finishes runs out of fuel and is dynamic.
- **The facts:** 46 of 56 property-read sites are slots, and no fact
  was violated in 22 scenarios, including a library that changes what it
  is given.
- **The controls:** dropping the aliasing rule, or trusting casts, was
  caught by the same harness.

**What it refines:**

- **Proofs are per flow.** Whether a record is proved, checked or stale
  belongs to the flow, not to the record. Its fields and its layout
  weaken globally until a fixpoint.
- **Most slots in entry functions follow a check** (29 of 46). An entry
  check, or a check where a value from outside P meets an annotation, is
  where a fact costs something.
- **Elements of an annotated array are checked one at a time.**
- **Copies keyed by allocation site multiply:** 39 against 25 by layout.
  A compiler needs copies by layout with a summary of each copy's
  effects, which the prototype does not test.
- **A read of a dynamic value counts as foreign code**, since it may be a
  getter.
- **Built-ins are part of the profile:** their effects on layouts must be
  modelled, not only their types.

**What it does not show:** speed, which is g-instructions' to measure,
and step 0 on the real corpus.

