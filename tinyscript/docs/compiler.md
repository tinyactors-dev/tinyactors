# How the Tinyscript compiler works

Tinyscript runs JavaScript and TypeScript inside an application, for example
the expressions and scripts of a statechart. Its compiler turns source text
into a WebAssembly module, which this document calls an *image*, and
Tinyscript's interpreter runs that image. The compiler is part of the
library: an application calls it before it runs anything, and a program
reaches it again at run time when it builds code with `new Function`.

This document explains how the compiler works, from the source text to the
image the interpreter runs. It assumes you know JavaScript and have a rough
idea of what a compiler does. It does not assume you know WebAssembly or
Tinyscript's code.

The compiler is being rebuilt in December 2026. The [last section](#status)
says which parts already work as described and which parts are still being
built. Code names such as `ta_compile_module` refer to functions in
`tinyscript/src/`.

## The whole path in one picture

```
 source text (.js, .ts)
      │  tinyparse, with parsers generated from grammar/*.scm
      ▼
 syntax tree ── one per source file
      │  resolve pass: scopes, bindings, captured variables, the call graph
      ▼
 side tables, keyed by tree node
      │  for each function, callees first:
      │    build the IR → place conversions → write bytes
      ▼
 function bodies in WebAssembly, with a summary for each function
      │  link direct calls, add the generated drivers, write the sections
      ▼
 image (a WebAssembly module with Tinyscript's custom sections)
      │  prepare: validate, decode, build register blocks
      ▼
 prepared image ── run by the interpreter, one realm per session
```

Every stage has one job, and each hands the next stage a data structure,
never text to read again. The stage after the tree reads the tree. The stage
after the IR reads the IR. Only the last step writes bytes.

## What goes in and what comes out

An application compiles with `ta_tinyscript_compile` (declared in
`include/tinyscript.h`). The request holds:

- **sources**: name and text pairs, and which one is the entry;
- **a resolver**: a function the compiler calls for an import it does not
  have yet, with a canonical relative path;
- **scripts**: classic, non-module scripts to compile as entries;
- **layouts**, also called hints: the field order the application expects
  for a record, such as an SCXML event. The compiler uses it to predict
  where a field lives, and the runtime checks each prediction;
- **session variables**: names the host keeps in each session, such as an
  SCXML chart's `<data>` elements, each with a slot and a read-only flag;
- **a workspace**: one block of memory the compiler works in and gives
  back when it returns.

The result is an image or a diagnostic: a message, the source, and the byte
offset. The status is one of these:

- `INVALID`: the program is not valid JavaScript;
- `UNSUPPORTED`: Tinyscript cannot run this construct yet, and says so
  instead of guessing;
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
| `tinyscript.sources` (debug builds) | the source text |

## Parsing: one tree per source

The parsers are not written by hand. The grammar of JavaScript is
`grammar/javascript.scm`, and TypeScript's adds `typescript-base.scm` and
`typescript.scm`. At build time, `tools/generate-parser.c` runs the
tinyparse parser generator over them and writes C parsers. The compiler
picks a parser by file extension and parses each source into a syntax
tree: every node has a grammar symbol, such as `binary_expression`, and
named fields, such as `left`, `operator` and `right`.

These grammars are, today, modified copies of the standard grammars that
come with tinyparse (`tinyparse/grammars/std/javascript` and
`std/typescript`). The modifications fill gaps in those grammars, so they
are moving into tinyparse itself, and Tinyscript will then generate its
parsers from the standard grammars (packet `p1-grammar-upstream`).

The compiler names symbols and fields by generated enums, not by their
text. At build time `tools/generate-parser.c` writes each grammar's
names and node types, and `tools/grammar-symbols.xq` turns them into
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
- A function with no annotations has its parameters and result inferred:
  a function whose returns are all numbers returns `f64`.
- When inference cannot prove one type, the value is dynamic.

The run time must work whichever choice the compiler made: a wrong guess
costs speed, never a wrong answer.

## Resolving names

Before a function is lowered, the compiler has to know what every name in
it means. This is the job of the *resolve pass*, which walks the tree
once. A name is looked up in this order:

1. **a local** of the function, including its parameters;
2. **a module binding**: a top-level `let`, `const`, `var`, `function` or
   `class`, or an import;
3. **a session variable**, which the host keeps per session;
4. **a global**: a built-in such as `Math`, or a property of `globalThis`.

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

Its results go into side tables keyed by tree node. The tree itself is
not changed.

The pass is `ta_resolve` (`src/resolve.c`, its tables in `src/resolve.h`).
It walks the tree three times, each walk a loop over a cursor with a stack
of frames, never recursion. The first counts identifiers, nodes that may
open a scope, and the tree's depth, so that every table is allocated once,
at its largest. The second declares: scopes, bindings, functions, classes
and class elements. The third resolves: each identifier that is not a
declaration, a label or a type finds its binding from the innermost scope
outward, a binding used from another function is captured, and a name
called is a call. A node has no id of its own in tinyparse's tree, so a
table entry starts with its node's start byte, and every table is in
document order: `ta_resolve_find` finds an entry by binary search.
TypeScript's types and declarations that are erased hold no reference and
are not walked.

The tables live in the compilation's arena. Until the new lowering reads
them, the pass runs only in the differential check: a build with
`TA_RESOLVE_CHECK` runs it on each source right after the scanner, reports
the differences, and releases the tables, so the arena is as it was.
`mise run resolve-check` runs that build on every source the gates
compile, test262 included. A difference is a finding, not a failure: each
kind is either the pass's, fixed, or the scanner's, recorded in
`mise/lib/tinyscript/resolve_check.rb` with why. The scanner's are its
known gaps: a word before `(` that is a key counts as a call, `f?.()`,
`` f`…` `` and `(f)()` do not, a local shadowing a module function
calls the function, a nested function's own `let` or a key still
captures an outer binding, a decorated class's name is not marked
lexical (the decorator's is), a class body starts at a comment before its
brace, and a `for (const x of …)` head is marked lexical by the token
compiler, not the scanner.

### Object shapes

A *shape* is the order of an object's fields, as far as the compiler can
see it. Shapes make property access fast. When the compiler knows that
`order.total` is the third field of every order, it writes a read of slot
2 instead of a search by name. The prediction is only a hint: the run time
checks that slot 2 of this object really holds `total`, and when it does
not, it falls back to an ordinary property lookup. A wrong shape costs
time, never a wrong answer.

#### What a shape fact is

A shape fact is an ordered list of at most 32 field names, and for each
field, the shape of its own value when that is known. The compiler gets
these lists from three places:

- **TypeScript types.** An object type `{ id: string; total: number }`, a
  `type` alias or an `interface` that names one, an intersection `A & B`
  (the fields of `A`, then the new fields of `B`), an interface's
  `extends` list, `Record<"a" | "b", T>`, `Partial<T>`, `Required<T>`
  and `Readonly<T>`, and a type parameter's constraint (`T extends
  {...}`). Method signatures and index signatures add no field. A field
  whose type is itself one of these has a nested shape.
- **Object literals.** `{ id, total: 0 }` lists its fields in order, up
  to the first computed key, spread or `__proto__`. A field whose value is
  another literal has a nested shape. The same list decides the literal's
  construction: a literal of one to 32 named fields is built by one
  `shape_literal` call.
- **The host.** An application can supply a layout for a top-level
  function's parameter or for a realm binding (the request's
  `layouts`). SCXML describes `_event` this way. A host layout has no
  nested shapes, and it wins over a TypeScript type for the same read.

Constructors are not a source yet. A class whose constructor assigns
`this.id` and then `this.total` has an obvious shape, and `new Order()`
could carry it. The new compiler keeps the old one's behavior, not its
bytes (decision `d-behavior-not-bytes`), so this new prediction can come
with the new lowering (`p1-lower-expressions`), measured. The table of
shape sources keeps a place for it.

A shape attaches to:

- **a binding**: a `let`, `const` or `var` declared in a function, with a
  type annotation that is one of the types above, or with an object
  literal as its whole initializer. A closure that captures the binding
  sees the same shape, because it refers to the same binding.
- **a parameter**: by its annotation, or by the host's layout for a
  top-level function.
- **a member chain**: in `order.customer.name`, the read of `customer`
  gets the nested shape of that field, so `name` is predicted too. Each
  step is checked on its own receiver at run time.

A shape is used where a field is read or written by a plain name:
`order.total`, `order.total = 1` and `order.total += 1`. A call
(`order.total()`) and a logical assignment (`order.total ??= 1`) look the
field up by name.

#### Where the resolve pass keeps it

The resolve pass already finds every binding and every member access, so
it computes the shapes as well. Three side tables hold them:

| Table | One entry per | Holds |
|---|---|---|
| shapes | shape source | its kind (type, literal, host, and later constructor), its tree node, and the host's layout for a host shape |
| bindings | binding | among the binding's facts, its shape, or none |
| members | member expression whose receiver has a shape | the field's ordinal, and the nested shape for the next step of the chain |

An ordinal is the index of a name in the shape's field list. The pass
computes it by walking the shape's source: the members of an object type,
then the types it intersects or extends, in source order, with an explicit
stack of at most 32 entries and a step budget, so a cyclic or
diamond-shaped type ends. A field the list does not reach (past 32, or
after a spread) has no ordinal.

Lowering reads the members table at a member expression and writes the
prediction. It does not compute shapes itself.

#### Field access in the IR

The IR keeps the intrinsic calls. A predicted read is a `call_intrinsic`
of `shape_read` whose children are the receiver, the field's name (an
interned string) and the slot, both `i32_const`. A predicted write is
`shape_write` with the value as a fourth child, and a literal is
`shape_literal` with one child per field. The representation pass boxes
the receiver and the value from the intrinsic's signature, as for any
intrinsic.

The alternative was a node kind per access, `field_read` and
`field_write`, with its own emitter steps. It would write the same call:
the check and the fallback live in the intrinsic, and the interpreter
already recognizes these intrinsics and caches their lookups. New node
kinds earn their place only when a shape is trusted without the check
and a field read becomes a plain load from the object. That is decided
at `p1-baseline`, with the measurements that justify it.

The pass does not fill the shapes and members tables yet; they come with
the new lowering of member expressions (`p1-lower-expressions`). Its
differential check will then compare the ordinal it predicts for each
member expression with the slot the token compiler writes there
(`ta_shape_slot` in src/hints.c, called from src/lower-expression.c), and
classify every difference: a bug of the pass, fixed, or a prediction the
new lowering wants differently, recorded.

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
  `if` and `try_table`. A branch names the block it leaves by reference.
  The emitter counts how deep the block is when it writes the bytes, so
  moving code into another block cannot break a branch. A label's node is
  made before the branches inside it, which name it.
- **A call names its target**: one of the library's intrinsics, such as
  `property_read` or `cell_new`, or another function of the program, by
  its definition.
- **A call or a throw remembers its source position** (its *site*, a
  token of the source), so a failing call or a throw can report its line
  and column. A conversion the compiler inserted has none.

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
(`build/ir.inc`); `src/ir.c` holds the pass, the emitter and the printer.

Three steps turn a function's tree into bytes:

1. **Build** the IR from the function's part of the syntax tree. Each
   JavaScript construct becomes the nodes that do what it means.
   - `a ?? b` becomes "keep `a` unless it is `null` or `undefined`, then
     use `b`".
   - `for (const x of items)` becomes a loop that asks `items` for its
     iterator, calls `next`, and closes the iterator when the loop is
     left early.
2. **Place conversions.** The representation pass compares each node's
   representation with what the node that uses it expects, and inserts
   boxing or unboxing where they differ: a box fragment where a tagged
   value is wanted, an unbox where a number or an i32 is wanted from one,
   a `drop` where a statement left a value. When an inference turns out
   wrong, for example a function that returned only numbers returns a
   string on one path, the compiler widens the representation and runs
   this pass again on the same IR.
3. **Write the bytes** in one walk. The emitter resolves labels to branch
   depths, gives an intrinsic its import slot the first time it is used,
   and leaves room for each direct call's target.

## Compiling functions one at a time

Each function is compiled on its own. It needs only one thing from the
functions it calls: their *summary*, the representation of each parameter
and of the result. So the compiler works through the call graph callees
first. When it reaches a function, every function that function calls
already has a summary.

Functions that call each other in a cycle, such as a recursive function
or two mutually recursive ones, cannot all go first. They take dynamic
parameters and results, which is always correct. A cycle whose
annotations say otherwise keeps its annotations.

Modules work the same way, one level up. They compile in dependency
order. Each keeps the summaries of its exports and drops its tree.

At any moment the compiler holds:

- one source's tree;
- one function's IR;
- the table of summaries.

This matters because the compiler also runs inside a running program,
for `new Function`, and its memory there is the program's memory.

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

A guiding rule of the project: what can be generated from compact data is
generated, because generated code is correct everywhere once its
generator is correct. The specification, `spec/tinyscript.xml`, declares
the tables. The build generates C from it with sxml, an XML toolchain,
and `spec/validate.xq` checks each declaration first.

| Generated | From | By |
|---|---|---|
| the instruction set and the pseudo-opcodes beside it, intrinsics, native methods and error names (`build/instructions.inc`) | the specification | `spec/instructions.xsl` |
| the library's array methods (`build/array-visitors.inc`) | the specification | `spec/array-visitors.xsl` |
| Unicode identifier tables (`build/unicode.inc`) | `grammar/unicode.xml` | `spec/unicode.xsl` |
| the JavaScript and TypeScript parsers | `grammar/*.scm` | `tools/generate-parser.c` |
| the grammar's symbol and field enums | the grammar | being built (`p1-tree`) |
| the IR's node kinds, the emitter's and printer's steps, the builders (`build/ir.inc`) | the specification | `spec/ir.xsl` |
| short fixed instruction sequences (*fragments*), with a builder each (`build/ir.inc`) | the specification, as IR written in XML | `spec/ir.xsl` |
| the protocol drivers (`ta_driver_*` in `build/ir.inc`): the descriptor, own-value, iterable and coercion drivers, the native table entries, the dispatcher and the construct entry; `lower-protocol.c` puts the coercion adapters together from fragments and writes the dispatcher's search-protocol prologue | the specification, as IR written in XML | `spec/ir.xsl` |
| the operator tables: each binary operator's opcode and precedence, the assignment operators' opcodes, the BigInt operation of an opcode (`build/instructions.inc`) | the specification's `<operators>` | `spec/instructions.xsl` |
| the static calls the lowering inlines (`Object.keys`, `BigInt.asIntN`, ...) and the instructions an inlined branch body may hold (`build/instructions.inc`) | the specification's members and instructions | `spec/instructions.xsl` |
| the ESTree form of a tree, which `tinyscript:compiler` returns | the `<estree>` mapping in the specification | `spec/estree.xq` into `build/estree.inc`, written by `src/estree.c`; `mise run estree` compares it with acorn over test262 |

Code whose choices depend on the source program stays C. A template that
could express those choices would be C written in XML.

## After the compiler: preparation and the interpreter

The compiler's job ends with the image. Two steps run it:

1. **Preparation** (`ta_tinyscript_prepare`) runs once per image.
   - It validates the module and decodes its instructions into a compact
     form.
   - It finds stretches of numeric code and turns them into *register
     blocks*, which the interpreter runs faster than the stack machine
     the image describes.
   - It builds the shared heap of built-in objects.
   - A prepared image can be kept and shared by every session that runs
     the same program.
2. **The interpreter** (`interpreter.c`) runs prepared code for a session,
   in that session's *realm*: its globals and heap.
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

## Memory while compiling

The compiler allocates nothing of its own. Everything comes from the
workspace in the request:

- the parser's tree;
- the program's tables;
- the code and data being written;
- the scratch space each function's IR uses.

When the workspace runs out, the result is `LIMIT` with a message that
names what ran out. The command-line tool gives the compiler 16 MiB.
Compiling at run time starts with 16 MiB and retries once with 64 MiB.

The parser gets half of the workspace that is left when the first source
is scanned. It loads the grammar there (0.63 MB for JavaScript), then
parses each source in turn. Today each tree is walked into tokens and
freed at once (`ta_scan` in src/source.c), and the next parse reuses its
memory, so the parser's peak is the largest tree plus the grammar. Only
the tokens live for the whole compilation.

A function may have at most 256 locals, which covers its parameters, its
variables and the compiler's own temporaries. Temporaries go back to a
free list when the statement that used them ends.

### Lifetimes in the new compiler

A compilation works in one block of memory, its *arena*. The arena is
used from both ends, like two stacks that grow toward each other: the
*bottom* grows upward and the *top* grows downward. Memory is given
back only in the reverse of the order it was taken, so each thing the
compiler keeps must live at the end that matches how long it lives.

| Lifetime | What lives there | Where |
|---|---|---|
| the compilation | the tokens, the resolve pass's tables and facts | the bottom, taken before any function compiles, each table at its final size after a counting pass |
| a source | its syntax tree | outside the arena, in tinyparse's own memory; one source's tree is kept at a time |
| a function | the walk's stacks and the function's IR | the top, released when the function is done |
| a pass | a pass's scratch, such as the representation pass's | the top, above the function's memory, released before it |

**The bottom.** The resolve pass runs while a source is scanned, while its
tree is still alive, and only for a source that has a function the new
lowering covers. After the scan nothing else takes the bottom except
the code the old compiler writes, which grows there while one of its
functions compiles. Taking the bottom in the middle of a function breaks
that function.

**The tree.** The scan frees each tree when it is done. When lowering
reaches the first function of a source that the new lowering covers, it
parses that source again and keeps the tree until a function of another
source needs one, or until the compilation ends. The tree is never
copied into the arena.

**The top.** A function takes its memory from the top and gives it back
when it ends; a pass inside it does the same, above it. This only works
if nothing else grows at the top while a function holds it. A
program-wide table that may grow during a function (the functions, the
literals, the shapes) is therefore reserved before the function starts,
or grows only after its IR is released. Where that cannot be arranged,
the function's memory stays taken until the compilation ends: at most
one IR per function, never a wrong result. Code that lowers from the tree
keeps everything it needs for one function in the lowering's own state
and does not allocate at the bottom.

### What a tree costs

Measured on 2026-12-05, on an Intel Xeon at 2.30 GHz with 4 CPUs and 15
GiB of memory, Linux 6.18, clang 22 at `-O2`, with other work running on
the machine. The numbers come from a copy of the command-line tool's
compile path with counters added (not committed): the parser's memory
and the workspace are filled with a known byte before compiling, and the
highest byte that changed is the peak. A tree's size is what its parser
reserved, less the grammar and a first parser's set-up, which a warm-up
parse pays before the measured one. Times are from `clock_gettime`,
the median of 7 runs.

| Source | Bytes | Nodes | Tree | Per node | Per source byte | Parse |
|---|---|---|---|---|---|---|
| xstate's `createActor-5e70ff4b.development.esm.js` | 279,191 | 91,055 | 26,237,664 B | 288 B | 94 B | 26 ms |
| pi-durable's `harness/scheduler.js` | 150,132 | 43,555 | 13,656,128 B | 314 B | 91 B | 8.8 ms |
| zod's `v3/types.js` | 131,408 | 47,436 | 12,540,896 B | 264 B | 95 B | 9.3 ms |
| a run-time `compile("a, b", "return a * 10 + b;")` | 80 | 57 | 26,688 B | 468 B | 334 B | 0.08 ms |

A tree costs about 290 bytes per node and about 94 bytes per byte of
source, though a node's record is 40 bytes. The rest is what the parser
reserves while it parses and keeps until it is freed; how it divides
between abandoned alternatives and arrays copied as they grow is not
measured.

The whole compile of xstate's file (72 sources, 326,662 bytes, 119,912
nodes, an image of 1,065,170 bytes):

| | Tree freed after scanning (today) | Every tree kept to the end |
|---|---|---|
| Parser's peak | 27,193,776 B | 41,491,904 B |
| Smallest workspace that compiles it | 56 MiB (48 fails) | 80 MiB (72 fails) |
| Compile time, 128 MiB workspace | 228 ms (parsing 36 ms) | 232 ms (parsing 39 ms) |

The compiler outside the parser touched 9.9 MB of the workspace. zod's
and pi-durable's files parse, but their compiles stop at an import the
command-line tool cannot supply, so only their trees are measured.

Compiling at run time opens a new parser each time. The generated parsers
carry their grammars as static const tables in tinyparse's own layout,
every cache the engine would build at the first parse already filled, so
javascript_load and typescript_load only hand out an address: the grammar
takes nothing from the workspace and no time. Until 2026-12-05 the
generated parser held a packed image that tinyparse decoded into the
workspace at every compile. Measured that day on the machine above, a
build of each side, other work running:

| | Packed image, decoded per compile | Static tables |
|---|---|---|
| Workspace a run-time compile touches (the wrapper ta_linked_build makes for compile("a, b", "return a * 10 + b;"), 16 MiB workspace) | 968,899 B | 39,425 B |
| That compile, median of 41 | 0.87 ms | 0.19 ms |
| tinyscript run of a module making 1 run-time compile: CPU, median of 101 | 11.35 ms | 2.77 ms |
| the same, Callgrind | 95,894,855 instructions | 6,496,408 |
| 200 run-time compiles: wall, median of 11 | 191 to 196 ms | 40.4 to 40.5 ms |
| the same, Callgrind | 2,043,096,924 instructions | 421,469,850 |
| The command-line tool's start (run of an empty module): CPU, median of 101 | 2.90 ms | 2.29 ms |
| the same, Callgrind | 9,516,869 instructions | 2,466,555 |
| Minor page faults at that start | 702 | 966 |
| The tool's .data.rel.ro / .rodata / .text | 1,361,136 / 788,564 / 1,480,849 B | 3,352,032 / 470,468 / 1,469,649 B |

The first compile in a process cost about 9 ms before: decoding the image
was the smaller part; the engine then built its caches (each node's first
bytes, each token's matcher program, the start rule's program) in the
workspace, again for every compile. Now they are built when the parser is
generated. The tables hold pointers, so they live in .data.rel.ro: about
2 MB more of it, relocated once when the program loads (49,000 more
relocations, 264 more pages touched at start), shared by every compile
and every instance in the process. Images are unchanged.

What this means for keeping a source's tree while it compiles:

- **Memory.** Keeping one source's tree until its functions are compiled
  does not raise the parser's peak: today's peak is already the largest
  tree. It only keeps that memory from the functions' own work while
  they compile. Keeping every tree is what costs more (+53 % for
  xstate).
- **Time.** Keeping trees costs nothing measurable: 2 % here, within the
  spread of the runs.
- **Size.** A source needs about 100 times its size in parser memory. The
  command-line tool's 16 MiB (8 MiB for the parser, all of it for the parse now that the grammar takes none) fits a source of
  about 75 KB; xstate's file needs 56 MiB. A smaller tree pays off
  wherever large sources compile, kept or not.
- **Run-time compiles.** The grammar costs a run-time compile nothing: it is
  constant data the parser reads in place (above). What a small compile
  touches, about 39 KB, is the parse and the compiler's own work.

## Status

The design above is where the compiler is going, and it is half there.
Since 5 December 2026 two compilers are in the build:

- **The new lowering** covers a growing set of grammar symbols. A
  function whose whole body it covers is lowered from its tree through the
  IR (`src/lower-tree.c` and one file per family of constructs,
  `src/lower-tree-*.c`), using the resolve pass's facts (`src/resolve.c`).
  At first that is only the simplest functions: parameters, `let` and
  `const`, literals, arithmetic, comparison, `return` and direct calls.
  `mise run oracle` compiles every test source both ways and compares what
  it prints and throws. Building with `-DTA_TOKEN_LOWERING_ONLY` turns the
  new lowering off.
- **The old token compiler** lowers every other function, and works as
  follows.

- **It does not lower from the tree.** `ta_scan_one` (src/source.c) walks
  each tree into an array of tokens, keeping some of its structure as
  flags on the tokens. The lowering code (src/lower-*.c) then re-reads the
  tokens with `ta_reader`, matching their text. It has an operator
  precedence table of its own (`ta_binary_operators`, generated from the
  specification's `<operators>` and keyed by the operator's text), though
  the grammar already decided precedence. It has done this since the first version.
- **It hardly uses the IR yet.** The IR exists (`src/ir.c`,
  `build/ir.inc`, checked by `tests/ir.c` against the bytes the lowering
  writes). One lowering file builds IR: `src/lower-assignment.c`
  (`??=`, `||=`, `&&=`) builds a tree while it reads tokens, and the
  emitter writes it. A value the token compiler left on the operand
  stack is a `stack` node, and the right-hand side, which the token
  compiler still writes, is a `pause` node: the emitter returns there and
  goes on after it when called again, once the pass has boxed the value
  the token compiler wrote. Both kinds are a bridge and go with the token
  compiler. The rest of lowering writes WebAssembly bytes directly:
  - Branch depths are written by hand.
  - Boxing is inserted by moving bytes already written
    (`ta_insert_conversion`, `ta_box_prior_arm`).
  - When a guess about a representation fails, the function is compiled
    again from its tokens, and an undo log (`ta_emission_undo`) discards
    what the failed attempt wrote.
- **It finds callees by scanning tokens** for a name followed by `(`.
- **It keeps no tree.** Each source's tree is freed as soon as it has
  been walked into tokens; the new lowering parses a source again when it
  reaches one of its functions ("Lifetimes in the new compiler").

Because each construct is read from text one form at a time, some
constructs worked in some forms and not in others.

The rebuild replaces this in steps, each in a packet of the plan (phase
`p1c` in `spec/tinyscript.xml`, shown in the README's Plan table):

| Packet | What it does |
|---|---|
| `p1-ir` | declares the IR's node kinds in the specification and generates its builders, printer and emitter, with the representation pass and fragments |
| `p1-emitter-proof` | moves one lowering file onto the IR and checks that every image stays the same, byte for byte |
| `p1-tree` | generates the grammar's symbol and field enums, and measures what a kept tree costs in memory and time |
| `p1-grammar-tables` | makes tinyparse generate the grammar as constant tables, so a run-time compile loads nothing |
| `p1-grammar-upstream` | moves the grammar fixes into tinyparse's standard grammars |
| `p1-drivers`, `p1-tables` | generate the drivers and the operator tables |
| `p1-resolve` | adds the resolve pass, checked against the token scanner's facts for every test source; it first settles what an object shape is in the new compiler |
| `p1-lower-expressions` to `p1-lower-modules` | lower from the tree through the IR, one family of constructs after another |
| `p1-summaries` | compiles callees first against summaries, replacing recompilation |
| `p1-retire` | deletes the token compiler |
| `p1-estree` | generates the ESTree projection |
| `p1-baseline` | measures instructions and memory against QuickJS-ng, which every workload must beat; this is where object shapes become more than runtime-checked hints |

During the migration both compilers are in the build. A function whose
constructs the new lowering covers is compiled the new way, and any other
the old way. An *oracle mode* compiles every test source both ways and
compares what the programs print and throw, so each step is checked
against the compiler it replaces as well as against QuickJS-ng.

The new compiler keeps the old one's behavior, not its internals. The
images it writes may differ: locals can be numbered differently, throw
sites marked in another order, conversions placed elsewhere. What must
hold is what a program does: the tests, the transcripts, the W3C suite,
test262 with no new failure, and the corpus printing what QuickJS-ng
prints, error positions included. The new lowering compiles whole
functions from the tree and does not mix with the old compiler's code
inside a function.

### Seeing which images a change touched

A step that should not change output, such as moving code into
generated tables (`p1-drivers`, `p1-tables`), can check that it did not
with `mise run images [REF]`; `p1-emitter-proof` used it to prove the IR
and its emitter. It is a diagnostic, not a gate: a lowering step changes
images and is judged by what programs do. It
compiles the same inputs with the compiler of REF (by default the commit
the workspace started from) and with the workspace's, and compares every
image byte for byte:

- `tests/*.js`, `tests/*.ts`, `bench/*.js` and each directory under
  `tests/` with an `index.js` or `index.ts`, through the command-line tool
  (`compile -g`);
- every transcript, the corpus's included, through the replay driver,
  which compiles a transcript's sources as the transcript runs them;
- the SCXML fixtures and every chart of the W3C suite, through the SCXML
  datamodel, which adds session variables and scripts.

Each side builds its own library and drivers. The drivers' calls of
`ta_tinyscript_compile` and `ta_tinyscript_compile_with` go through
`tests/image-dump.c`, which writes each image, or each refusal with its
diagnostic, under `build/images/out/` (`ref/` and `workspace/`), so that
a difference can be read with `tinyscript disassemble`. The task lists
each difference and exits with 1 when there is one. Code compiled at run time,
by `new Function`, is not compared.

## Why this design

**A tree, because the parser already builds one.** Reading tokens again
re-derives what the grammar settled. Every construct needs its own
reading code, and each reading code covers only the forms its author
thought of.

**An IR, because some decisions come after the code that depends on
them.** Whether a value must be boxed depends on who uses it, and the
depth of a branch depends on the blocks around it. Making those decisions
on a tree is simple. Making them on bytes already written means moving
those bytes.

**One cheap IR, not a pipeline of passes.** The compiler runs at run time
too, so compile time and memory are paid by running programs. Compilers
such as Go's lower a typed tree and then go into SSA form for
optimization. SSA does not fit here: the target is WebAssembly's
structured stack machine, turning SSA back into it needs a stackifier,
and preparation already builds register blocks.

**Summaries, because representation inference crosses functions.** A
function's best representation depends on its callees. Compiling callees
first against summaries reaches the same answers without compiling any
body twice.

**Not a one-pass compiler.** Tinyscript's sibling project staticjs chose
a streaming one-pass compiler with no tree. It infers nothing across
functions, so it needs no tree. Tinyscript infers across calls, already
compiled bodies twice to do it, has the parser's tree for free, and must
run fewer instructions than QuickJS-ng. The IR is also where constant
folding, removing dead branches and inlining will go.

The decisions behind each choice are recorded in `spec/tinyscript.xml`:

- `d-generate-first`;
- `d-compiler-first`;
- `d-tree-input`;
- `d-typed-ir`;
- `d-summaries`;
- `d-ir-generated`;
- `d-old-compiler-oracle`;
- `d-shapes-timing` and `d-shape-facts`;
- `d-staticjs-precedent`.

## Words used here

- **image**: a compiled program, a WebAssembly module with Tinyscript's
  custom sections.
- **representation**: how a value is stored: number, boolean, handle,
  dynamic or void.
- **boxing**: converting a typed value to a tagged dynamic word.
  **Unboxing** is the reverse.
- **intrinsic**: a function of the Tinyscript library that compiled code
  imports and calls, such as reading a property.
- **driver**: a function the compiler adds to every image that needs it,
  implementing a protocol that calls back into the program.
- **fragment**: a short, fixed instruction sequence declared once and
  generated.
- **summary**: what a function's callers need from it: its parameters'
  and result's representations.
- **cell**: a heap object holding a variable that a closure captures.
- **shape**: the order of an object's fields as the compiler predicts it; the
  run time checks each prediction.
- **realm**: a session's globals and heap.
- **register block**: a stretch of numeric code that preparation turns
  into a faster form.
