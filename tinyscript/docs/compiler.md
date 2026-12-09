# How the Tinyscript compiler works

Tinyscript runs JavaScript and TypeScript inside an application, for example
the expressions and scripts of a statechart. Its compiler lowers source text
into a typed, optimized intermediate representation (`ta_ir`) and emits **two
independent backends**:

- **Backend A — Register Bytecode (`src/emit-bc.c`):** compact 8-byte
  register bytecode (`ta_bc_op`) for Tinyscript's built-in freestanding C11
  interpreter (`ta_run_bc`). This is the primary embedded engine: zero JIT,
  runs everywhere including iOS, preserves fuel `YIELD`, host `EFFECT`s,
  generators, and ~1 KB session parking.
- **Backend B — Standard WebAssembly (`src/emit.c`):** clean standard
  WebAssembly modules for external JIT-compiling WebAssembly hosts (browsers,
  Node.js, Workers, Wasmtime), standard inspection tools, and optional
  build-time AOT compilation.

The compiler is the only way code reaches the interpreter: there is no second
evaluator that reads source or walks a syntax tree. It is part of the
library: an application calls it before it runs anything, and a program
reaches it again at run time when it builds code with `eval` or
`new Function`.

This document explains the compiler end to end, from source text through
lowering, shapes, and image linking. The mid-level IR optimizer, declarative
rewrite rules, and dual-backend emission are specified in full in
[`docs/ir.md`](ir.md). It assumes you know JavaScript and have a rough idea
of what a compiler does. It does not assume you know WebAssembly or
Tinyscript's code. Code names such as `ta_compile_module` refer to functions
in `tinyscript/src/`.

## Goals

The compiler exists to serve five concrete goals:

1. **Speed ahead of QuickJS-ng and significantly ahead of `quickjs-wasi`.**
   Compiled programs must retire fewer Callgrind instructions than the
   vendored native QuickJS-ng on every benchmark and corpus workload, and
   deliver substantially faster wall-clock execution than `quickjs-wasi`
   (measured with `mise run bench:report`). Ahead-of-time compilation,
   unboxed scalar representations, register execution, and optional
   TypeScript typehints are the levers that widen that gap.
2. **Zero extra session memory.** Compilation work and compiled metadata
   live in the shared image, never per session. Resident bytes per live
   session stay at or below QuickJS in the same SCXML host, and hibernated
   sessions hold zero engine bytes.
3. **High-conformance strict JavaScript and erasable TypeScript.** Target
   over 99% pass rate on strict-mode test262, 191/191 W3C SCXML fixtures,
   and unmodified real-world packages (`zod`, `xstate`, Pi), with
   compilation transparent to guest code: no observable behavioral
   difference between ahead-of-time and runtime compilation, and valid
   erasable TypeScript never fails because of a type annotation.
4. **Fast, freestanding runtime compilation.** The same compiler runs
   inside live invocations (`eval`, `new Function`, dynamic `import()`,
   `tinyscript:compiler`) using only a caller-supplied workspace arena with
   no heap allocator of its own, bounded memory, and low latency.
5. **Compact, spec-driven C11.** Keep the compiler auditable and
   deterministic by generating IR definitions, grammar enums, protocol
   drivers, and tables from `spec/tinyscript.xml` and tinyparse grammars.

## The whole path in one picture

The compiler lowers every function to a typed `ta_ir`, optimizes it once
(C dataflow/type analysis in `src/ir-opt.c` plus spec-generated rewrite rules
in `build/ir-rewrite.inc`), and emits either or both backends:

```
 source text (.js, .ts)
      │  tinyparse, with parsers generated from its standard grammars
      ▼
 syntax tree ── one per source file
      │  scan: the program's functions, imports and declarations
      │  resolve pass: scopes, bindings, captured variables, the call graph
      ▼
 side tables, keyed by the start byte of a tree node
      │  for each function, callees first:
      │    walk its tree → build ta_ir → optimize (ir-opt.c + ir-rewrite.inc)
      │                                → place conversions (ta_ir_represent)
      ▼
 optimized ta_ir, with a summary for each function
      ├─────────────────────────────────────────┐
      ▼                                         ▼
 Backend A: Register Bytecode (src/emit-bc.c)   Backend B: WebAssembly (src/emit.c)
   ta_bc_op directly (tinyscript.bc)              clean standard .wasm module
      │                                         │
      ▼                                         ▼
 Native C11 Register VM (ta_run_bc)             External WASM host / inspection / AOT
   zero JIT, runs everywhere (incl. iOS)          V8, Wasmtime, wasm-tools, disassemble
   + precompiled built-ins (builtins/*.ts)
   + scheduler drivers (src/driver.c)
```

The register VM also runs the reentrant built-ins. `tools/compile-builtins.c`
compiles the strict TypeScript of `builtins/*.ts` with this same pipeline at
build time into one read-only module, `static const ta_builtins_module`, which
a native enters with `ta_call_builtin_bc` once its fast path in C meets guest
code; see [`docs/native-drivers.md`](native-drivers.md).

Each stage hands the next one a data structure: the tree, the side tables,
the optimized IR. Only the chosen backend writes bytes. See
[`docs/ir.md`](ir.md) for the IR optimizer, rewrite rules, and the transition
packets completing 100% Backend A coverage (`p2-bytecode-backend`) and
external WASM host linking (`p4-wasm-host`).

## What goes in and what comes out

An application compiles with `ta_tinyscript_compile` (declared in
`include/tinyscript.h`). The request holds:

- **sources**: name and text pairs, and which one is the entry;
- **a resolver**: a function the compiler calls for an import it does not
  have yet, with a canonical relative path;
- **scripts**: classic, non-module scripts to compile as entries;
- **layouts**, also called hints: the field order the application expects
  for a record, such as an SCXML event (see "Object shapes");
- **session variables**: names the host keeps in each session, such as an
  SCXML chart's `<data>` elements, each with a slot and a read-only flag;
- **a workspace**: one block of memory the compiler works in and gives
  back when it returns.

The result is an image or a diagnostic: a message, the source, and the byte
offset. The status is one of these:

- `INVALID`: the program is not valid JavaScript;
- `UNSUPPORTED`: Tinyscript does not compile this construct, and says so
  instead of guessing. The message is `not lowered yet: ` followed by what
  it met: a grammar symbol such as `for_of_statement`, an operator such as
  `.`, or a kind of function such as `generator function`;
- `LIMIT`: a workspace or a table was too small.

The command-line tool (`tools/main.c`) wraps the same call: `tinyscript
compile`, `run` and `disassemble`.

An image is an ordinary WebAssembly module, which keeps it inspectable with
standard tools. These sections carry what Tinyscript needs beyond standard
WebAssembly:

| Section | What it carries |
|---|---|
| `tinyscript.abi` | how each exported function takes and returns values |
| `tinyscript.positions` | the source line and column of every call and throw, for error messages |
| `tinyscript.dispatch`, `tinyscript.coercion`, `tinyscript.functions` | where the generated drivers are, and the kind, arity and name of each callable |
| `tinyscript.session-variables` | the session variables the program reads, so code compiled at run time sees them too |
| `tinyscript.layouts`, `tinyscript.regexp`, `tinyscript.namespace`, `tinyscript.promise` | layout predictions, compiled regular expressions, module namespaces, promise support |
| `tinyscript.intrinsics` | which families of built-ins (typed arrays, Proxy) the program can reach, so preparing it builds only those; absent, every family is built |
| `tinyscript.sources` (debug builds) | the source text |

## Parsing: one tree per source

The parsers are not written by hand. They are generated from tinyparse's
standard grammars: `tinyparse/grammars/std/javascript/grammar.scm`, and for
TypeScript `std/typescript/grammar.scm` over it, plus one extension of
Tinyscript's own, `grammar/typescript.scm`, whose header says why it is not
in tinyparse. At build time `tools/generate-parser.c` runs the tinyparse
parser generator over them and writes C parsers. The compiler picks a
parser by file extension and parses each source into a syntax tree: every
node has a grammar symbol, such as `binary_expression`, and named fields,
such as `left`, `operator` and `right`.

A generated parser carries its grammar as static, constant tables in
tinyparse's own layout, with every cache the engine would build at its
first parse already filled. Loading a grammar only hands out an address, so
it costs a compile no workspace and no time, which matters for code
compiled at run time.

The compiler names symbols and fields by generated enums, not by their
text. At build time `tools/generate-parser.c` writes each grammar's names
and node types, and `tools/grammar-symbols.xq` turns them into
`build/grammar-symbols.h`: one constant per name, such as
`TA_GRAMMAR_binary_expression` or `TA_GRAMMAR_FIELD_left`, shared by
JavaScript and TypeScript where both grammars have the name, and a table
per grammar from the ids its trees report to the constants. A grammar
change that renames a symbol the compiler uses fails the build.

TypeScript's types are read for the facts they give, such as an
annotation, a record's fields or a literal type. They are then erased:
they never reach the image.

Imports are found as each module is read. A specifier such as `./util.js`
is matched against the sources the compiler already has, and otherwise
the resolver is asked for it. The built-in modules `tinyscript:host` and
`tinyscript:compiler` are part of the library. Each module's top level
runs after its dependencies' top levels, depth first from the entry.

An `import()` with a string literal names a module that is read with the
program but evaluated only when the `import()` runs. Each module that only
an `import()` reaches, and the namespace module of each imported module,
gets an evaluator: a generated function that runs the module's top level
once (a flag global marks it), its dependencies' evaluators first. The
`import()` itself calls `dynamicImport`, a generated module's function,
which calls the evaluator from a promise reaction, so the module runs in a
later job and its namespace object fulfills the promise. An evaluation
that throws rejects that `import()`, and a later `import()` of the same
module, with its error; any other `import()` after it traps, since a module
the two share may be left half evaluated. A JSON module (`with { type:
"json" }`) is a generated module whose default export is `JSON.parse` of
its text, which is checked at compile time.

Specifiers resolve as Node's ES module loader resolves them, at compile
time, through the resolver: `./` and `../` paths exactly; `#` names through
the `imports` field of the nearest `package.json`; and a package's name
through `node_modules/<name>/package.json` in the importer's folder and
each folder above it, its `exports` (conditions `import`, then `default`,
and `*` patterns) or else its `main`. A package's target stays inside the
package. `node:` and Node's built-in modules are refused; an `import()` of
one rejects when it runs. A TypeScript importer's relative specifiers
resolve as tsc's `bundler` resolution does: one without an extension tries
`.ts`, `.js`, `/index.ts` and `/index.js`, and a missing `.js` tries `.ts`.

A CommonJS module (a `.cjs`, or a `.js` without ES module syntax that uses
`exports`, `require` or `module`, under a package whose `type` is not
`module`) is compiled as a generated wrapper (`src/commonjs.c`): the
original text runs once, at the module's place in the evaluation order, as
the body of a function of `exports`, `require`, `module`, `__filename` and
`__dirname`. Each `require` of a string literal is an import of the
wrapper's, resolved as Node's `require` resolves a relative path (the file,
`.js`, `/index.js`); a `require` of anything else is refused. The wrapper's
default export is `module.exports`, and its named exports are the names
Node's cjs-module-lexer would find. The wrapper's text sits on the original's
first line, before it, so a diagnostic or a stack position in the module is
shifted back into the original text.

## The scan

Right after a source is parsed, the scan (`ta_scan` in `src/source.c`)
walks its tree once and records what the rest of the compilation needs
about the program as a whole:

- **the functions**: every function, method and class, with its
  parameters, whether it is a generator or async, and where its body is;
  each becomes an entry of the program's function table;
- **the imports and exports**, and the module's top-level declarations;
- **TypeScript's declarations**: the type aliases and interfaces that
  annotations name;
- **TypeScript's enums**: each enum declaration and its members, with the
  value of each member whose initializer is a constant (`src/lower-tree-enum.c`);
- **a token list** of the source, which gives each call and throw its
  *site* (the position an error reports) and each literal its text.

The scan also runs the resolve pass on the same tree, described next. Then
the tree is freed: a function's tree is parsed again when the function
compiles ("Memory while compiling").

## Values and their representations

JavaScript has one kind of value, and any variable can hold any of them.
An interpreter that treats every value as "anything" pays for that on
every operation. Tinyscript instead works out, where it can, that a value
is always a number or always a boolean, and keeps such a value in a
WebAssembly local of that type. Each value has one of these
*representations*:

| Representation | WebAssembly type | Used for |
|---|---|---|
| number | `f64` | a value that is always a number |
| boolean | `i32` | a value that is always `true` or `false` |
| handle | `i32` | a value that is always a string, an object, an array, a function, and so on: an index into the session's heap |
| dynamic | `i64` | a value of more than one type: a *tagged* word |
| void | none | an expression whose value is not used |

A tagged word stores a number as its own 64 bits. Any other value is
stored in the space of negative quiet NaNs, which a number never uses
once the compiler has made every NaN the same. That space has room for a
type and a 32-bit payload, which covers a handle, a boolean, `null` and
`undefined`. Moving a value from a typed representation to the tagged one
is *boxing*. Moving it back is *unboxing*.

The compiler decides a representation for each variable, each parameter
and each function's result:

- TypeScript annotations give it directly.
- A function with no annotations has its parameters and result inferred.
  An unannotated parameter is first tried as a number; a function whose
  returns are all numbers returns `f64`.
- When a guess turns out wrong, the value is widened to dynamic and the
  function is compiled again ("Compiling a function").

The run time must work whichever choice the compiler made: a wrong guess
costs speed, never a wrong answer.

## Resolving names

Before a function is lowered, the compiler has to know what every name in
it means. This is the job of the *resolve pass*, which runs during the scan.
A name is looked up in this order:

1. **a local** of the function, including its parameters;
2. **a module binding**: a top-level `let`, `const`, `var`, `function` or
   `class`, or an import;
3. **a session variable**, which the host keeps per session;
4. **a global**: a built-in such as `Math`, or a property of `globalThis`.

Code reads and writes a session variable with the `session_read` and
`session_write` intrinsics, whose operand is an `i32`. A direct eval's code
reaches its caller's module bindings through the same two intrinsics, with
the operand's top bit set:

| Bits | Meaning |
|---|---|
| 31 clear, 0-30 | the session variable's realm slot |
| 31 set | a module binding of the program |
| 0-14 (bit 31 set) | the index of the binding's global |
| 15-30 (bit 31 set) | one past the index of its dead zone's flag global; 0 when it has none |

A read or a write of a binding whose flag is still 0 throws a
`ReferenceError`. The eval code reads a binding whose global holds a
dynamic value, or a `const`'s number. Any other module binding is refused
where the eval code reads it: an import, a module's function, a `const` of
another literal, or a binding a type annotation fixes. A program with more
than 32767 globals cannot name the rest this way, and refuses them the same
way.

A local that a nested function also uses is *captured*. A captured local
lives in a *cell*, a small heap object that the outer function and every
closure share, so that a write in one is seen in the other. A local that
nothing captures stays a plain WebAssembly local, which costs nothing.

The resolve pass also records:

- which declarations are lexical (`let`, `const`, `class`), and so have a
  temporal dead zone;
- the names a destructuring pattern binds;
- the name a function or class gets from where it is assigned (its
  *inferred name*);
- a class's members;
- **the call graph**: which functions call which, by name.

Names are compared by their code points, not their raw text, so `b\u{63}`
and `bc` are the same name (`ta_resolve_same_name`).

The pass is `ta_resolve` (`src/resolve.c`, its tables in `src/resolve.h`).
It walks the tree three times, each walk a loop over a cursor with a stack
of frames, never recursion. The first counts identifiers, nodes that may
open a scope, and the tree's depth, so that every table is allocated once,
at its largest. The second declares: scopes, bindings, functions, classes
and class elements. The third resolves: each identifier that is not a
declaration, a label or a type finds its binding from the innermost scope
outward, a binding used from another function is captured, and a name
called is a call. TypeScript's types and declarations that are erased hold
no reference and are not walked.

Its results are side tables; the tree itself is not changed. A node has no
id of its own in tinyparse's tree, so a table entry starts with its node's
start byte, and every table is in document order: `ta_resolve_find` finds
an entry by binary search. The tables stay for the whole compilation; the
walk's own stack of frames is given back when the pass returns.

`mise run resolve-check` builds the compiler with `TA_RESOLVE_CHECK` and
compares the pass's facts with the scan's on every source the gates
compile, test262 included. The kinds of difference it knows are listed,
with the reason for each, in `mise/lib/tinyscript/resolve_check.rb`.

## Object shapes

A *shape* is the order of an object's fields, as far as the compiler can
see it. Shapes make property access fast. When the compiler knows that
`order.total` is the third field of every order, it writes a read of slot
2 instead of a search by name. The prediction is only a hint: the run time
checks that slot 2 of this object really holds `total`, and when it does
not, it falls back to an ordinary property lookup. A wrong shape costs
time, never a wrong answer.

### Where shapes come from

A shape is an ordered list of at most 32 field names, and for each field,
the shape of its own value when that is known. The compiler gets these
lists from three places:

- **TypeScript types.** An object type `{ id: string; total: number }`, a
  `type` alias or an `interface` that names one, an intersection `A & B`
  (the fields of `A`, then the new fields of `B`), an interface's
  `extends` list, `Record<"a" | "b", T>`, `Partial<T>`, `Required<T>`
  and `Readonly<T>`, and a type parameter's constraint (`T extends
  {...}`). Method signatures and index signatures add no field. A field
  whose type is itself one of these has a nested shape. A union `A | B`
  answers a field by the ordinal its members all agree on, and inside a
  narrowing of the binding by a discriminant (the consequence of
  `if (event.type === "paid")`, or `case "paid":` of
  `switch (event.type)`), by the member whose discriminant field has
  that string literal type; a union in a union's member answers nothing.
- **Object literals.** `{ id, total: 0 }` lists its fields in order, up
  to the first computed key, spread or `__proto__`. A field whose value is
  another literal has a nested shape.
- **The host.** An application can supply a layout for a top-level
  function's parameter or for a realm binding (the request's `layouts`).
  SCXML describes `_event` this way. A host layout has no nested shapes,
  and it wins over a TypeScript type for the same read.

A class's constructor is not a source: the fields it assigns to `this` do
not give `new Order()` a shape.

A shape attaches to a binding (a `let`, `const` or `var` with a type
annotation or an object literal as its whole initializer), to a parameter
(by its annotation, or by the host's layout), and to each step of a member
chain: in `order.customer.name`, the read of `customer` gets the nested
shape of that field, so `name` is predicted too. Each step is checked on
its own receiver at run time. A shape is used where a field is read or
written by a plain name: `order.total`, `order.total = 1` and
`order.total += 1`.

### How shapes are kept and used

The resolve pass has three tables for shapes:

| Table | One entry per | Holds |
|---|---|---|
| shapes | shape source | its kind (type, literal or host), its tree node, and the host's layout for a host shape |
| bindings | binding | among the binding's facts, its shape, or none |
| members | member expression whose receiver has a shape | the field's ordinal, and the nested shape for the next step of the chain |

An ordinal is the index of a name in the shape's field list, computed by
walking the shape's source with an explicit stack of at most 32 entries
and a step budget, so a cyclic or diamond-shaped type ends. Lowering reads
the members table at a member expression and writes the prediction. It
does not compute shapes itself.

In the IR a predicted read is a call of the intrinsic `shape_read` with
the receiver, the field's name and the slot; a predicted write is
`shape_write`, and an object literal of one to 32 named fields is built by
one `shape_literal` call. The check and the fallback live in the
intrinsics, and the interpreter recognizes them and caches their lookups.

The resolve pass fills the shapes and members tables. A member gets an
entry only when its receiver's shape lists the name, and only for an
ordinal below `TA_LITERAL_FIELDS`; any other member access is an ordinary
lookup by name. When a binding has both a host layout and a TypeScript
type, the host's layout wins, and the type is the fallback. In a chain
such as `o.a.b = v`, each step before the last reads by slot when its
receiver's shape lists the name.

## Lowering from the tree

To *lower* a function is to turn its part of the syntax tree into IR. The
lowering is a walk over the function's subtree driven by a table of
*cases*, one per grammar symbol (`src/lower-tree.h`):

- A case names a symbol, what to do on entering its node, and what to do
  on leaving it. Either step may be empty.
- The walk (`ta_tree_lower`) goes over the subtree with an explicit stack
  of frames, never recursion. Each node leaves its values on a stack of
  results: an expression leaves one IR node, a statement one or none, a
  piece of punctuation none. A node's leave step reads its children's
  values (`ta_tree_values`) and pushes its own (`ta_tree_push`); a node
  with no leave step passes its children's values up as they are, as a
  parenthesized expression does.
- The cases live in one array per family of constructs, each in a file of
  its own: `lower-tree-expression.c`, `lower-tree-statement.c`,
  `lower-tree-pattern.c` and `lower-tree-function.c`, plus the frame's own
  rows for punctuation and comments in `lower-tree.c`.
  `ta_tree_case_table` puts them together into one table by symbol. A
  family adds a construct by adding a row; nobody edits a shared switch.
- The same rows are the coverage. Before it lowers a function, the
  compiler checks that every node of the function's subtree has a case
  (`ta_tree_covered`). The first node without one is the compile error
  `not lowered yet: <symbol>`. A case may also refuse what it cannot lower
  (its step returns false), and the error then names that node.

Cases share helpers the frame provides:

- `ta_tree_resolve` says what a name means at that point: a local, a cell,
  or a top-level function called directly.
- `ta_tree_declare` and `ta_tree_declare_binding` give a binding a frame
  local of a type; `ta_tree_name_read` and `ta_tree_name_write` read and
  write it, through its cell when it is captured.
- `ta_tree_bind` (`lower-tree-pattern.c`) binds a destructuring pattern.
  Declarations, parameters, `catch`, the heads of `for-in` and `for-of`,
  and `=` with a pattern on its left all call it. Object patterns throw a
  `TypeError` on `null` and `undefined`; array patterns drive the
  iterator protocol in guest code and close the iterator when something
  inside the pattern throws (but not when opening it fails).
- `lower-tree-reference.c` writes names and member references for
  whatever writes to them: a name with its escapes decoded
  (`ta_tree_name_is`, `ta_tree_name_string`), and the object and key of a
  member target of any depth (`ta_tree_member_reference`), each property
  but the last read once.

### Top levels, units and libraries

- **A module's or a classic script's top level** lowers through the same
  cases as a function body, into the start function (`ta_tree_module`,
  `src/lower-tree-module.c`). A script declares first, as ECMA-262 16.1.7
  says: each top-level name is checked and created in the realm, `var`
  and `function` names are declared as globals, and the function
  declarations' closures are stored. Then its statements run. A script's
  top-level names are realm bindings reached by name, not module
  bindings; `this` at the top level is the global object in a script and
  `undefined` in a module.
- **Each function is a unit of its own.** A nested function captures the
  outer locals it uses as cells, in the order `closure_capture` lists
  them, and binds its parameters through `ta_tree_bind`, as a declaration
  does.
- **A closed nested declaration is also a definition.** A function
  declaration directly in a function's body, the only binding of its name
  there, never written, with no function or class inside it, and whose code
  refers to no binding of an enclosing function and makes no direct eval
  (`ta_resolve_lift`), is summarized as a module's function is
  (`ta_module_lifted`). A call by its name is then a direct call, with
  number-speculated parameters and inlining as for a top-level function;
  every other use of the name (a read, `new`, a property) still sees the
  closure the outer function makes. Only in modules: code compiled at run
  time may be sloppy. A `const f = (...) => ...` or
  `const f = function (...) {...}` binding (at any level), or a `let`
  one never written, is lifted the same way when the function is the
  declarator's value, a function expression has no name of its own, and an
  arrow names no `this`, `super`, `new.target` or `arguments`; a call of it
  reads the name first, so a call in its dead zone is still a
  ReferenceError.
- **The library's own functions**, such as the visitors behind
  `Array.prototype.map` or the promise jobs, are lowered from their trees
  like the program's (`lower-tree-library.c`). When a library function
  cannot be lowered, its diagnostic is reported at the program's token
  that first needed the library, with the library's message.

Two traps for whoever writes a case:

- **A node without a closing token ends at its last child.** Reading the
  byte after it reaches over whitespace to the next token, so a line break
  between them goes unseen. Statement ends come from tokens, not from node
  ends; this is what automatic semicolon insertion depends on (`return`
  followed by a line break returns `undefined`).
- **A value a statement leaves is dropped, not teed.** A `local.tee` whose
  result nobody reads becomes a `local.set`.

Statements (`src/lower-tree-statement.c`):

- **Only strict code is lowered.** A `with` statement is the early error
  "Strict mode code may not include a with statement".
- **A classic `for`'s captured `let` bindings are one per iteration**
  (ECMA-262 14.7.4.4): `ta_tree_iteration_cells` gives each captured
  binding of the head a new cell after the initialization and before each
  update, so `for (let i = 0; i < 3; i++) fs.push(() => i)` gives 0, 1, 2.
- **Types are erased by OPAQUE rows.** A type alias or an interface
  declaration lowers to nothing, wherever it appears, and so do type
  arguments outside a call.
- **A TypeScript enum is what tsc emits for it** (`src/lower-tree-enum.c`).
  Its name is a `var` at a function's or the program's top level and a
  `let` in a block; declarations of one enum in one scope merge into one
  object. The object gets each member by name, in order, and a member
  that is not a string constant also maps its value back to its name
  (`E[E.A] === "A"`). A member's value is folded at compile time when its
  initializer is a constant: number and string literals, `+ - ~`, the
  arithmetic and bitwise operators, and earlier members, named alone or
  through their enum. Any other initializer runs when the declaration
  does, a member it names read from the object. A `const enum` binds
  nothing: `E.A` and `E["A"]` are its constant, and any other use of the
  name is an early error. A `declare enum` binds nothing either, and is
  read by name at run time, as tsc emits it. An annotation that names an
  enum whose members are all numbers, or all strings, takes that
  representation.

## The intermediate representation

The compiler does not write WebAssembly while it reads the tree. It first
builds an *intermediate representation* (IR) of each function: a small
tree whose shape follows WebAssembly. For example:

```js
function clamp(x: number, limit: number) {
  if (x > limit) return limit;
  return x;
}
```

becomes, written out by the IR's printer (a node a line, its operands,
then its type; locals by slot, so `x` is 0 and `limit` is 1):

```
sequence : never
  if : void
    binary f64.gt : boolean
      local.get 0 : number
      local.get 1 : number
    then : void
      return : never
        local.get 1 : number
  return : never
    local.get 0 : number
```

In this IR:

- **Each node carries its type**, the compiler's type code, which says its
  representation: number (f64), boolean (i32), a handle's kind such as
  string or record (i32), dynamic (a tagged i64) or void. A node that
  never completes, a branch, a `return` or a `throw`, is `never`.
- **Control flow is structured**, as in WebAssembly: `block`, `loop`,
  `if`, `br_table` and `try_table`. A branch names the block it leaves by
  reference. The emitter counts how deep the block is when it writes the
  bytes, so moving code into another block cannot break a branch. A
  label's node is made before the branches inside it, which name it.
- **A call names its target**: one of the library's intrinsics, such as
  `property_read` or `cell_new`, or another function of the program, by
  its definition.
- **A call or a throw remembers its site**, so a failing call or a throw
  can report its line and column. A conversion the compiler inserted has
  none.

The nodes sit in one flat array in the compilation's workspace and refer
to each other by index, never by pointer: each links to its parent, its
first and last child and its next sibling. With these links every walk
over the tree is a loop, so a deep expression needs no C stack. The array
lives only while its function is being compiled.

The specification declares the node kinds (`/tinyscript/ir` in
`spec/tinyscript.xml`): each kind's operands, its children and what each
child must be, and the steps that write its bytes. Short fixed sequences
the compiler repeats, such as boxing a number or calling the dispatch
driver, are declared there too, as *fragments*: trees with parameters.
`spec/ir.xsl` generates the kinds' enum, the tables the emitter and the
printer run, and a builder function for each kind and each fragment
(`build/ir.inc`); `src/ir.c` holds the representation pass, the emitter
and the printer.

## Compiling a function

Today, three steps turn a function into bytes (in the target pipeline of
[`docs/ir.md`](ir.md), **Optimize**—C type/dataflow analysis plus
spec-generated `<rewrite>` rules—runs between step 1 and step 2, and step 3
splits into the Register Bytecode and WebAssembly backends):

1. **Build** the IR by walking the function's tree ("Lowering from the
   tree"). Each JavaScript construct becomes the nodes that do what it
   means.
   - `a ?? b` becomes "keep `a` unless it is `null` or `undefined`, then
     use `b`".
   - `for (const x of items)` becomes a loop that asks `items` for its
     iterator, calls `next`, and closes the iterator when the loop is
     left early, by `break`, `return` or a throw.
   - A `switch` over dense integer cases becomes a `br_table`.
2. **Optimize and place conversions.** In the target pipeline,
   `ta_ir_optimize` (`src/ir-opt.c` + `build/ir-rewrite.inc`) folds
   constants, cancels redundant box/unbox pairs, prunes dead branches, and
   specializes operations from TypeScript types and shapes before
   `ta_ir_represent` inserts any remaining boxing, unboxing, or `drop`
   conversions (followed by a quick rewrite pass to fold constant boxes).
   Today, only `ta_ir_represent` runs here.
3. **Emit backend bytes** in one walk. Backend B (`ta_ir_emit`, today's
   sole emitter) resolves labels to WebAssembly branch depths, assigns
   intrinsic import slots, and leaves room for direct call targets. Backend
   A (`src/emit-bc.c`, [`docs/ir.md`](ir.md)) emits 8-byte `ta_bc_op`
   register bytecode directly from the same optimized `ta_ir`.

When a case finds that a binding needs a wider representation than the
one it was given, for example a local first assigned a number and later a
string, it asks for the binding to be widened (`ta_tree_widen`). The
function is then lowered again from its tree with that binding dynamic.
If a lowering fails with nothing to widen, it is tried once more with
every inferred parameter dynamic. Only then is the function an error
(`ta_tree_function` in `src/lower-tree.c`).

A generator or an async function lowers like any other function. Its
`yield` and `await` become calls of the runtime's intrinsics
(`generator_start`, `generator_yield`, `generator_return`,
`async_start`). The interpreter suspends by copying the running frame's
locals and operands into the generator's heap record, and resumes by
copying them back, with no stack switching and no C recursion
(`src/interpreter.c`). An async function is a generator that the promise
driver steps. The compiler builds no state machine of its own.

## Functions in order: callees first

Each function is compiled on its own. It needs only one thing from the
functions it calls: their *summary*, the representation of each parameter
and of the result. So the compiler works through the call graph callees
first (`ta_compile_functions` in `src/compiler.c`), with a work list
rather than recursion. When it reaches a function, every function that
function calls already has a summary.

Functions that call each other in a cycle, such as a recursive function
or two mutually recursive ones, cannot all go first. A call back into a
function still being compiled uses the representation that function
assumed, and is checked when that function finishes.

Modules work the same way, one level up. They compile in dependency
order, and each keeps the summaries of its exports.

This follows the compiler in chapter 5 of *Structure and Interpretation
of Computer Programs*: each procedure is compiled on its own into an
instruction sequence that carries a small summary, sequences are combined
through their summaries, and labels are resolved only when the code is
assembled.

## Linking and the image

After the last function, the compiler:

- **links direct calls.** A direct call was written with two placeholder
  bytes, because a function's final index depends on how many intrinsics
  the whole program imports. Now every call gets its target. An image
  holds at most 16384 functions and intrinsics.
- **adds the drivers.** A driver is a function the compiler adds that no
  source contains. Each one implements part of the language that has to
  call back into the program: calling a value whose kind is known only at
  run time, reading a property through a getter, iterating with a
  program's own iterator, or converting an object to a primitive.
  Because a driver is ordinary WebAssembly, the program can pause inside
  it as inside its own code. The drivers do not depend on the source, so
  they are declared once in the specification and generated.
- **writes the module's initialization.** Each module's top-level code
  runs in dependency order, and an `await` at top level makes the whole
  initialization asynchronous.
- **writes the sections**, the custom sections included.

## What is generated, and from what

What can be generated from compact data is generated, because generated
code is correct everywhere once its generator is correct. The
specification, `spec/tinyscript.xml`, declares the tables. The build
generates C from it with sxml, an XML toolchain, and `spec/validate.xq`
checks each declaration first.

| Generated | From | By |
|---|---|---|
| the instruction set and the pseudo-opcodes beside it, intrinsics, native methods and error names (`build/instructions.inc`) | the specification | `spec/instructions.xsl` |
| Unicode identifier tables (`build/unicode.inc`) | `grammar/unicode.xml` | `spec/unicode.xsl` |
| the JavaScript and TypeScript parsers, with their grammars as static tables | tinyparse's standard grammars and `grammar/typescript.scm` | `tools/generate-parser.c` |
| the grammar's symbol and field enums (`build/grammar-symbols.h`) | the generated parsers' names | `tools/grammar-symbols.xq` |
| the IR's node kinds, the emitter's and printer's steps, the builders (`build/ir.inc`) | the specification | `spec/ir.xsl` |
| declarative IR rewrite rules (`ta_ir_rewrite_node` in `build/ir-rewrite.inc`, see [`docs/ir.md`](ir.md)) | the specification's `/tinyscript/ir/rewrites` | `spec/ir-rewrite.xsl` |
| short fixed instruction sequences (*fragments*), with a builder each (`build/ir.inc`) | the specification, as IR written in XML | `spec/ir.xsl` |
| the protocol drivers (`ta_driver_*` in `build/ir.inc`): the descriptor, own-value, iterable and coercion drivers, the native table entries, the dispatcher and the construct entry; `lower-protocol.c` puts the coercion adapters together from fragments and writes the dispatcher's search-protocol prologue | the specification, as IR written in XML | `spec/ir.xsl` |
| the operator tables: each binary operator's opcode and precedence, the assignment operators' opcodes, the BigInt operation of an opcode (`build/instructions.inc`) | the specification's `<operators>` | `spec/instructions.xsl` |
| the ESTree form of a tree, which `tinyscript:compiler` returns | the `<estree>` mapping in the specification | `spec/estree.xq` into `build/estree.inc`, written by `src/estree.c` (`ta_estree_write`) |

Code whose choices depend on the source program stays C. A template that
could express those choices would be C written in XML.

## After the compiler: preparation and the interpreter

The compiler's job ends with the image. Two steps run it:

1. **Preparation** (`ta_tinyscript_program_open`) runs once per image.
   - It validates the WebAssembly module and decodes the stack
     instructions of each function without register code into
     `fn->instructions`.
   - When the image carries register bytecode from Backend A
     (`tinyscript.bc`, every image), it loads and validates each
     function's register stream (`ta_bc_op`) directly; such a function's
     WebAssembly body is never decoded (in a bytecode image it is a stub).
   - It builds the shared heap of built-in objects.
   - A prepared image can be kept and shared by every session that runs
     the same program.
2. **The interpreter** (`interpreter.c`) runs prepared code for a session,
   in that session's *realm*: its globals and heap.
   - A function with register code runs in the register loop
     (`ta_run_bc`), or as a transactional fast call
     (`ta_run_fast_function`) when it is small and loop-free. The
     built-ins in bytecode (`ta_builtins_module`), the scheduler's native
     drivers and linked bridges run and resume in the same loop.
   - A function without register code (a native driver's or a linked
     bridge's frame at its resume) is resumed in the same loop; any other
     is refused as `TA_TINYSCRIPT_UNSUPPORTED`.
   - It handles frames, exceptions, generators and promises.
   - It counts *fuel*, so that an application can bound how long a call
     may run.
   - It reports *effects*, such as a clock read or a message sent, for the
     host to perform.

Code compiled at run time, through `new Function` or the
`tinyscript:compiler` module, goes through the same compiler. Its result
is a *linked image*: it is prepared beside the program that made it, sees
that program's session variables, and is cached in the executor by its
text, so the same code is compiled once.

### Running ahead-of-time code without the compiler

A server that runs only images built ahead of time, by `tinyscript
build`, links `libtinyscript-runtime.a` in place of `libtinyscript.a`. It
holds preparation, the interpreter and the built-ins, and leaves out the
compiler and both parsers. Compiling at run time (`eval`, `new Function`,
`evaluateScript`, `tinyscript:compiler`) ends with `UNSUPPORTED`, as in
`tinyscript-runtime-core.wasm`. The archive needs nothing from the C
library but `memcpy` and `memset`, so it links with no flags:

```sh
tinyscript build order-total.ts          # writes order-total.tsb
cc -Iinclude server.c libtinyscript-runtime.a -o server
```

Each release tarball holds it as `lib/libtinyscript-runtime.a` with
`include/tinyscript.h`, built for its target, and `install.sh` installs
both under the prefix.

`examples/aot-server/` is such a server: it prepares an image once and
answers one call per line of input. Linked this way it is 4.3 MB
stripped on x86-64 Linux; linked with `libtinyscript.a` it is 6.3 MB,
because the run-time compile pulls in the compiler. `make
aot-server-test`, part of `make test`, builds it and checks its answers.

## Memory while compiling

The compiler allocates nothing of its own. Everything comes from the
workspace in the request. When the workspace runs out, the result is
`LIMIT` with a message that names what ran out. The command-line tool
starts with an 80 MiB workspace and a 2 MiB image buffer, and compiles
again with the one that ran out doubled until the two together would
pass its cap: the machine's memory, or `--max-memory`. Compiling at run
time compiles a source of up to 256 KiB in a 2 MiB scratch, with a
compiler the executor keeps in 2 MiB of its own, when the executor's
compile cache has at least 2 MiB. Otherwise, or when that runs out, it
starts at 16 MiB and grows four times at a time until the compile fits or
the executor's allocator refuses. Only a `LIMIT` whose message names a
workspace or the output buffer grows it; any other `LIMIT`, such as a
function with more parameters than the calling convention has, stops the
compile at once. The command-line tool's allocator refuses past its cap,
the machine's memory or `--max-memory`, which the program's heap shares.

A compilation works in one block of memory, its *arena*, used from both
ends like two stacks that grow toward each other: the *bottom* grows
upward and the *top* grows downward. Memory is given back only in the
reverse of the order it was taken, so each thing the compiler keeps lives
at the end that matches how long it lives:

| Lifetime | What lives there | Where |
|---|---|---|
| the compilation | the program's tables, the tokens, the resolve pass's tables, the code being written | the bottom |
| a source | its syntax tree | the parser's memory: blocks it takes from the bottom while the scan parses, as many as the largest trees need, and no more once lowering starts |
| a function | the walk's stacks and the function's IR | the top, given back when the function is done |
| a pass | a pass's scratch, such as the representation pass's | the top, above the function's memory, given back before it |

**The tree.** The scan parses each source, walks it and frees it, so the
parser's peak is the largest tree. When lowering reaches a function, it
parses the function's source again (`ta_tree_hold` in `src/lower-tree.c`)
and keeps that tree until a function of another source needs one, or the
compilation ends. The tree is never copied into the arena.

**The top.** A function takes its memory from the top and gives it back
when it ends; a pass inside it does the same, above it. Nothing else grows
at the top while a function holds it: a program-wide table that may grow
during a function (the functions, the literals, the shapes) is reserved
before the function starts, or grows only after its IR is given back.
Lowering keeps what it needs for one function in its own state, at the
top. What it allocates at the bottom outlives the function (a shape it
interns, the types of a function's locals past its first 256), and an
attempt that fails gives it back with the code it wrote
(`ta_restore_emission` in `src/code.c`).

A function may have at most 4096 locals, as many as one frame of the
executor's locals holds; they cover its parameters, its variables and the
compiler's own temporaries, and a function past them is refused as a
LIMIT that says so. Its first 256 locals' types are kept in the function,
the rest in a block of the arena taken when it first needs one, and a
prepared function keeps exactly its own. A function with 248 locals or more
runs without numeric blocks: a block's registers are bytes, for its
function's locals, eight temporaries and its constants. The walk's frames and the values its expressions and statements leave
have no bound of their own: the frames come in chunks of 64 that never
move, the values in a stack that starts at 256 and doubles, both at the
top, given back with the rest when the function is done.

### What a tree costs

Measured on 2026-12-08, on an Intel Xeon at 2.60 GHz with 4 CPUs and 7
GiB of memory, Linux 6.1, clang 22 at `-O2`. *Parse* is the smallest
compiler workspace (`ta_tinyscript_compiler_init`) in which
`ta_tinyscript_check_syntax` parses the source, found by bisection to the
KiB; it includes the engine's set-up. *Compile* is the smallest workspace
in which `ta_tinyscript_compile` builds the image, with a 2 MiB image
buffer, the command-line tool's. Times are the median of five runs of ten
parses each. The last two sources are made to stress the parser: 3,000
small functions, and 100,000 empty blocks `{}`.

| Source | Bytes | Parse | Per source byte | Parse time | Compile | Per source byte |
|---|---|---|---|---|---|---|
| xstate's `createActor-5e70ff4b.development.esm.js` | 279,191 | 4,564 KiB | 16.7 B | 8.0 ms | 18,802 KiB | 69 B |
| pi-durable's `harness/scheduler.js` | 150,132 | 2,249 KiB | 15.3 B | 3.8 ms | | |
| photon's `photon_rs.js` | 139,647 | 1,252 KiB | 9.2 B | 1.9 ms | 5,352 KiB | 39 B |
| zod's `v3/types.js` | 131,408 | 2,397 KiB | 18.7 B | 3.8 ms | | |
| diff's `dist/diff.js` | 84,070 | 1,184 KiB | 14.4 B | 2.2 ms | 5,088 KiB | 62 B |
| 3,000 functions | 246,001 | 11,404 KiB | 47.5 B | 19 ms | 34,133 KiB | 142 B |
| 100,000 empty blocks | 200,001 | 13,098 KiB | 67.1 B | 11 ms | 45,921 KiB | 235 B |

scheduler.js and types.js import other files, so they do not compile
alone. A node's record is 40 bytes, and the records live in segments of
1,024 that never move, so a tree costs its records and little more: an
empty block is three nodes and costs 132 bytes. Ordinary code needs 9 to
19 bytes of parser memory per byte of source. Lowering then needs more
than the parse: a compile takes
about 40 to 70 bytes per byte of ordinary code, and a small module about
600 KiB at least (pi-ai's `utils/overflow.js`, 11 KB, compiles in 635
KiB).

### Workspace sizes for a server

A server that compiles sources from many tenants gives each compile its
own workspace and image buffer, so its memory is the workspaces of the
compiles it runs at once. Every size below is a workspace with a 2 MiB
image buffer beside it, measured as above.

| Profile | Workspace | Compiles, measured |
|---|---|---|
| Tight | 8 MiB | ordinary modules up to about 140 KB (photon's 140 KB in 5.2 MiB, diff's 84 KB in 5.0 MiB, its 30 KB `diff.min.js` in 4.0 MiB) |
| Standard | 32 MiB | ordinary code up to about 300 KB (xstate's 279 KB in 18.4 MiB) |
| Large | 64 MiB | dense code, such as 246 KB of 3,000 small functions in 33.3 MiB, and 200 KB of empty blocks in 44.8 MiB |

A compile that runs out returns `LIMIT`, and the server compiles again
with a larger workspace or refuses the source; nothing past the workspace
is touched, so a hostile source costs at most the workspace it was given.
Pages the compile never touches cost nothing in a process that maps the
workspace lazily: compiling xstate's file in the command-line tool's 80
MiB workspace takes 0.16 s and 19 MiB of resident memory.

A run-time compile (`eval`, `Function`) grows its workspace as described
above, up to 256 MiB for a source of 512 KiB to 2 MiB. That bounds how
many empty blocks one `eval` takes: 524,280 of them, 1 MiB of source,
compile and run in 0.6 s and 144 MiB of resident memory, and one more is
an execution resource limit. test262's
`staging/sm/regress/regress-610026.js` evals 4 MiB of them and stays an
expected failure.

A small run-time compile, the wrapper `ta_linked_build` makes for
`compile("a, b", "return a * 10 + b;")`, touches about 39 KB of its
workspace and takes about 0.2 ms, measured on 2026-12-05: the grammar
costs it nothing, and what it touches is the parse and the compiler's own
work.

## Tools for working on the compiler

- `tinyscript disassemble IMAGE` prints an image's functions and
  instructions.
- `mise run images [REF]` compiles the same inputs with the compiler of
  REF (by default the commit the workspace started from) and with the
  workspace's, and compares every image byte for byte: the test and
  benchmark sources through the command-line tool, every transcript
  through the replay driver, and the SCXML fixtures and W3C charts through
  the SCXML datamodel. Each image, or each refusal with its diagnostic, is
  written under `build/images/out/` (`ref/` and `workspace/`), so a
  difference can be read with `tinyscript disassemble`. It is a diagnostic
  for a change that should not alter output, such as moving code into
  generated tables; a change to lowering alters images and is judged by
  what programs do. Code compiled at run time is not compared.
- `mise run refusals` is the census of what the compiler refuses: it
  compiles every program of the suites (test262, run and also probed with
  each test's code and each harness file compiled apart, the transcripts,
  the CLI's tests and benchmarks, the SCXML charts) and groups them by
  their first refusal or run-time failure, most frequent first, with the
  programs each refusal blocks alone and examples with positions.
- `mise run resolve-check` checks the resolve pass ("Resolving names").
- `mise run estree` compares the ESTree form of every test262 test with
  acorn's; `tests/estree-known.txt` lists the known differences, each a
  place where the grammar reads the source differently.
- `mise run callgrind:compare` counts the instructions each benchmark
  runs, on two builds side by side.

## Why this design

**A tree, because the parser already builds one.** The grammar has
settled precedence, nesting and every form a construct can take. Lowering
from the tree reads those decisions instead of deriving them again, and a
construct is lowered the same way in every form the grammar gives it.

**An IR, because some decisions come after the code that depends on
them.** Whether a value must be boxed depends on who uses it, and the
depth of a branch depends on the blocks around it. Making those decisions
on a tree is simple. Making them on bytes already written means moving
those bytes.

**One arena-allocated IR, split cleanly into two backends.** The compiler
runs at run time too, so compile time and memory are paid by running
programs. Keeping `ta_ir` in one flat arena array keeps compilation cheap,
while adding a focused optimization layer (C type/dataflow analysis plus
spec-generated `<rewrite>` rules in `spec/tinyscript.xml`) and splitting
emission cleanly into a **Register Bytecode backend** (`src/emit-bc.c`) and
a **WebAssembly backend** (`src/emit.c`) eliminates the WASM decode/re-lift
inversion without forcing an expensive multi-pass SSA compiler onto runtime
`eval` or `new Function`. See [`docs/ir.md`](ir.md) for the full design.

**Summaries, because representation inference crosses functions.** A
function's best representation depends on its callees. Compiling callees
first against their summaries reaches the same answers without compiling
a caller's body again for each callee.

**A table of cases, because the language is large.** Each construct is a
row in its family's file, and the rows are also the coverage check, so
what the compiler accepts is exactly what it has a case for, and anything
else is a clear error rather than a guess.

**Not a one-pass compiler.** Tinyscript's sibling project staticjs uses a
streaming one-pass compiler with no tree. It infers nothing across
functions, so it needs no tree. Tinyscript infers across calls, has the
parser's tree for free, and must run fewer instructions than QuickJS-ng.
The IR is also where constant folding, removing dead branches and
inlining go.

## Pushing performance far past `quickjs-wasi`

`quickjs-wasi` runs a dynamic bytecode interpreter compiled to WebAssembly:
every JavaScript operation pays WebAssembly-hosted interpreter dispatch,
dynamic value tagging, and runtime property lookup. Tinyscript already
beats QuickJS-ng natively on numeric workloads by compiling to unboxed
scalars and prepare-time register blocks, but the [compiler
audit](audits/compiler-d1169c6c.xml) identifies five concrete paths to turn
that modest edge into a large, consistent performance lead over
`quickjs-wasi` (and native QuickJS-ng) on real-world JavaScript and
TypeScript once conformance crosses 99% (`p4-compiler-refactor`):

1. **Register bytecode as the blessed internal VM ISA (`p2-bytecode-backend`, `p4-compiler-refactor`).**
   Backend A (`src/emit-bc.c`) emits compact 8-byte register bytecode
   (`ta_bc_op`) directly from optimized `ta_ir` for `ta_run_bc`, for every
   IR construct; native drivers and linked bridges resume in the same loop,
   and the stack machine runs only images without register code. Richer
   `ta_ir` passes (SCCP, GVN,
   LICM, box/unbox cancellation, small-leaf inlining, and register allocation)
   widen the native interpreter's speed lead without adding any JIT.
2. **Typehint-driven specialization with guarded unboxing.** Today object
   shapes predict only slot ordinals (dropping primitive field types),
   shapes stop at call/return/index boundaries, and local
   primitive annotations are erased. Extending shapes to carry predicted
   field value types (`number`, `boolean`, `string`, nested shape),
   propagating shapes and scalar hints through function summaries, return
   types, locals, and typed arrays (`number[]`), and emitting guarded
   unboxed loads inside register loops lets typed TypeScript run at near
   native unboxed speed while preserving 100% erasable-TS soundness via
   deopt fallback.
3. **Specialized calling conventions for closures, methods, and recursion.**
   Every closure, class method, callback, and indirect call currently goes
   through `ta_generic_entry`, boxing all arguments into `TA_DYNAMIC` and
   padding every call to a module-wide `program->arity` (inflated to 16 if
   any source mentions `.apply` or `.bind`). Replacing global padding with
   per-arity or operand-stack-slice varargs, giving class methods and
   closures typed fast entries with monomorphic inline caches, and settling
   direct self- and mutual-recursion summaries via fixpoint brings unboxed
   speed to object-oriented and functional TypeScript (such as `xstate` and
   `zod`).
4. **Single-tree front end and compile-time hygiene.** Retiring the legacy
   `ta_token[]` array completely eliminates double-parsing of every source
   file and cross-module `ta_tree_hold` thrashing; precompiling embedded
   `Array.prototype.ts` visitors removes runtime visitor parsing; resolving
   binding types before emission eliminates whole-function retry-by-relowering;
   and reusing temporary locals prevents real-world functions from hitting
   `TA_MAX_LOCALS` or starving `prepare.c`'s register-block constant pool.
5. **External WebAssembly host execution (`p4-wasm-host`).** In environments
   that already ship a JIT-compiling WebAssembly engine—browsers, Node.js,
   Workers, Wasmtime—Backend B (`src/emit.c`) exports clean standard `.wasm`
   modules from the same optimized `ta_ir`, linked against the freestanding
   C11 runtime compiled to `tinyscript-runtime.wasm` under an explicit
   external-host ABI (shadow GC roots and suspension policy).

## Audits

Point-in-time architectural audits live in `docs/audits/` as XML documents
validated against [`docs/audits/audit.xsd`](audits/audit.xsd) (XSD 1.1).
Each audit records verified findings (with concrete scenarios and source
references) alongside design proposals—each proposal requires at least two
alternatives with goal-linked pros and cons and an explicit recommendation.

- [`docs/audits/compiler-d1169c6c.xml`](audits/compiler-d1169c6c.xml) —
  compiler architecture audit at `d1169c6c` (2026-12-05), feeding work packet
  `p4-compiler-refactor` in `spec/tinyscript.xml`.

Common audit commands (powered by `sxml`, run from `tinyscript/`):

- `mise run audit` — overview of the newest audit (counts, sections, proposals)
- `mise run audit:list` — list all audits in `docs/audits/`
- `mise run audit:check` — validate every audit against `docs/audits/audit.xsd`
- `mise run audit:findings [--kind ...] [--severity ...] [--area ...] [--status ...]` — filter findings
- `mise run audit:proposals [--status ...]` — list proposals and recommended alternatives
- `mise run audit:goals` — list project goals and how alternatives weigh against them
- `mise run audit:refs <id>` — show cross-references for a finding, proposal, alternative, goal, or section
- `mise run audit:show <id>` — render one entry in full Markdown
- `mise run audit:render [--level toc|summary|full|entry] [--entry <id>] [--output <file>]` — render an audit as Markdown at the chosen detail level

## Words used here

- **image**: a compiled program—carrying direct register bytecode
  (`tinyscript.bc`) for Tinyscript's native C11 interpreter, standard
  WebAssembly (Backend B) for external WASM hosts and inspection, and shared
  `tinyscript.*` metadata sections.
- **lowering**: turning a function's syntax tree into `ta_ir`.
- **case**: a grammar symbol and the steps that lower its node; the cases
  of all families are also the coverage check.
- **representation**: how a value is stored: number, boolean, handle,
  dynamic or void.
- **boxing**: converting a typed value to a tagged dynamic word.
  **Unboxing** is the reverse.
- **widening**: giving a binding the dynamic representation and lowering
  its function again.
- **intrinsic**: a function of the Tinyscript library that compiled code
  imports and calls, such as reading a property.
- **driver**: either a protocol function the compiler adds to an image, or a
  resumable C state machine (`src/driver.c`) of the scheduler (the promise
  jobs, async functions and generators, awaits, and the replay of a
  restartable native's conversions) that runs without holding a C stack
  frame below guest code.
- **built-in in bytecode**: a function of `builtins/*.ts`, compiled at build
  time into `ta_builtins_module`, that a native enters when its work calls
  guest code.
- **fragment**: a short, fixed instruction sequence declared once and
  generated.
- **summary**: what a function's callers need from it: its parameters'
  and result's representations.
- **site**: the source position a call or a throw reports.
- **cell**: a heap object holding a variable that a closure captures.
- **shape**: the order of an object's fields as the compiler predicts it; the
  run time checks each prediction.
- **realm**: a session's globals and heap.
- **register bytecode**: Tinyscript's primary 8-byte internal instruction
  stream (`ta_bc_op`), emitted directly from optimized `ta_ir` by Backend A
  (`src/emit-bc.c`) and executed by `ta_run_bc`.
