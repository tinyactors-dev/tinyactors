# Tinyscript

Compile strict JavaScript and erasable TypeScript through one typed,
optimized intermediate representation into **two backends**:

- **Register bytecode (primary embedded engine):** compact 8-byte register
  bytecode (`ta_bc_op`) executed by Tinyscript's freestanding C11 interpreter
  (`ta_run_bc`) and resumable C native drivers. Zero JIT—runs everywhere
  including iOS, servers, CLI, Node/Python bindings, SCXML hosts, and browsers
  via WebAssembly—while preserving exact fuel `YIELD`, resumable host
  `EFFECT`s, generators, and ~1 KB session parking.
- **Standard WebAssembly (`--target wasm`):** WebAssembly modules for
  external JIT-compiling WebAssembly hosts (browsers, Node.js, Workers,
  Wasmtime), linked with `tinyscript-runtime.wasm` into one standalone module
  or, with `--no-link`, written alone to share a runtime.

Run compiled images with the standalone C library or with the hosted CLI.

## Build and run

SXML must be on PATH or supplied as `SXML=/path/to/sxml`. The Makefile builds
tinyparse from the sibling source tree and generates C parsers from the
JavaScript and TypeScript grammars in `grammar/`. No external WebAssembly compiler or
runtime is needed.

```sh
make -C tinyscript
export PATH="$PWD/tinyscript/build:$PATH"
tinyscript tinyscript/examples/cli hello world   # run a file or a directory; what follows FILE is the program's
tinyscript -e 'console.log(6 * 7)'                # run code as a TypeScript module
tinyscript -p '[1, 2, 3].map((n) => n * n)'       # print a value
echo 'console.log("piped")' | tinyscript          # run standard input
tinyscript build -g -o /tmp/echo/ tinyscript/examples/cli   # write /tmp/echo/cli.tsb
tinyscript /tmp/echo/cli.tsb hello world           # run an image
tinyscript check tinyscript/examples/cli/index.ts  # compile, report errors, write nothing
tinyscript inspect /tmp/echo/cli.tsb               # disassemble an image, or a source
tinyscript build --target wasm app.ts              # one standalone module for any WebAssembly host (app.wasm)
tinyscript --help                                  # tinyscript help COMMAND for a command's flags
source <(tinyscript completions bash)              # tab completion; zsh and fish too
```

Each intention is one step: flags only say what differs from the defaults
(`spec/cli.xml` declares every command, flag and help text;
[docs/cli.md](docs/cli.md) is the reference written from it). `run`,
`compile` and `disassemble` still work as before for the callers that use
them, hidden from the help.

A directory defaults to `index.ts` then `index.js`. Both file and directory
entry points load explicit relative imports on demand. A side-effect import
such as `import "./queue.js"` evaluates the dependency once. A specifier
must start with `./`, include its `.js` or `.ts` extension, and use ordinary
path segments. Named imports can refer to a live module binding. Initializers
run once per realm, in dependency order. A circular import can
observe a hoisted `var` as `undefined`; reading a lexical binding before its
declaration executes raises `ReferenceError`. An initializer can create managed
objects or closures, call functions, or suspend for a host reply. The first
admitted export call drives initialization with its own fuel budget. If
initialization fails, later calls report the failure. A graph containing only
primitive initializers needs no startup code. The CLI runs top-level statements
and calls `main` when the entry module exports it. Use a `main(args: string[])` function
for command-line arguments. The equivalent JavaScript convention is
`main(args)`. In this profile the arguments can be joined using a literal
separator and passed to `console.log`.

Ordinary objects keep their JavaScript prototype even when the compiler knows a
TypeScript interface. For a parameter typed as `{ id: number, attempt: number }`,
reading `session.attempt` can try the second own slot first. If the key there
differs, execution looks up the property normally, including inherited values.
Two records can share their field layout while inheriting from different objects.
A C embedder can supply the same hint for plain JavaScript by setting
`ta_tinyscript_compile_request.layouts`. Each entry names a supplied source,
a top-level function and its parameter, followed by the field names in their
expected order. An empty function name targets a realm binding. The compiler
borrows this information only during compilation. A host can describe the
usual layout of an incoming event and still pass objects with a different
layout, prototype, or descriptor to the same compiled function.
See [the TypeScript field examples](tests/shape-hints.ts) and
[the session record fixture](tests/record-layouts.js).

The global object belongs to a single realm. Setting `globalThis.queue`
makes `queue` available to other functions called in that realm. An existing
property can hold `undefined`. Reading an absent name throws a ReferenceError
and `typeof` on that name returns `"undefined"`. Standard constructors and
namespaces are still being added to the global object.

The host can install and update a read-only global between calls with
`ta_tinyscript_bind_global`. The two input slots supply the string name and
the guest value. Objects and functions retain their identity.

An embedder can also map separate script sources to named WASM exports using
the compile request’s `scripts` array. Calling an export runs that script in
the current realm. A script can declare `var queue` and another script can
use it on a later call. Functions are available from the beginning of their
script, and top-level `this` refers to the realm’s global object. Global `let` and `const` declarations live in a separate traced environment.
Later calls see their values by name. Evaluating a script that redeclares a
lexical name throws SyntaxError before it installs any declarations.

A named function can be passed to another function, selected at runtime, or
stored as an object method. Property calls supply the receiver as `this`.
A detached function receives `undefined`. Generic calls keep their arguments
in WASM frame slots and select the target through a standard function table.
`Reflect.apply(fn, receiver, args)` accepts sparse arrays and ordinary
array-like objects, including inherited length and indexed data properties.
It uses the same call frame, so the callee can suspend for a host reply.
The frame records how many arguments the caller supplied, including explicit
`undefined`. This implementation supports up to 16 positional arguments;
a longer dynamic list returns a resource limit.
Each evaluation of an arrow or function expression creates a fresh identity.
Sibling callbacks share captured bindings after their parent returns. A
`for (let …)` or `for … of` loop gives each iteration its own binding.
An arrow keeps its enclosing receiver and `new.target`. An ordinary guest
constructor gets a fresh receiver with its current prototype.
`Reflect.construct(target, arguments, newTarget)` can select an independent
constructor as the source of the receiver’s prototype.

A pure numeric module instantiates with `new WebAssembly.Instance(module)`
in a standard engine. The compiler emits imports for the operations used by
the compiled functions and exports linear memory when a host needs literal
or input bytes. The C runtime translates effectful imports into host messages.
A caller using another WebAssembly engine supplies the imports listed by
the disassembler. The two byte-oriented logging imports receive an offset
and length in the artifact's initial data. For the argument-join intrinsic,
those bytes are the separator.

`examples/batches` exports a numeric generator. The C runtime parks the
invocation on `yield` and lets the host choose when and with what value to
resume it. On a conventional WASM host, the `yield_number` import is an
ordinary call whose return value becomes the value of the `yield` expression.

Inside a protected generator region the image calls `yield_guarded(value)`.
The host returns the numeric resume payload and `resume_kind()` supplies 0
for next, 1 for return or 2 for throw. Repeated reads return the same kind
until the next resumption. The WASM instructions route that
completion through catch and finally. Each protected region keeps its own
pending kind and value in locals, including across nested yields and host
requests. The terminal import `generator_complete(value, kind)` exits the
invocation with a numeric return (1), throw (2), or empty return (3).
A conventional WASM host must transfer control out of the invocation when
this import runs. The C runtime implements the protocol through the public
resume/run API.

Ordinary functions use WebAssembly `throw` and `try_table`. Images that
use either export the tag `tinyscript.exception` with one i64 carrying a
guest value. A catch receives the same value across calls. An uncaught
exception returns `TA_TINYSCRIPT_THROWN` to an embedder, which can read
the result or retain it in a realm slot. A pending return, throw or loop exit
survives a host request inside a finalizer.

A `switch` evaluates its input once and tests case expressions in order. A
matching clause falls through until a break, return or other transfer.
Dense integer keys compile to a WebAssembly `br_table`. The table selects
the first matching clause even if a key occurs twice. String, fractional and
out-of-range inputs take the default path without coercion.

Regular-expression literal `.test(value)` compiles to a WASM loop and a
DFA table. Characters that have identical transitions share a table column.
String expressions are read as UTF-16 code units. Other arguments follow
JavaScript string coercion. Supported patterns include leading and trailing
anchors, search anywhere in the input, positive ASCII classes, selected
escapes, simple quantifiers, flat alternation, and ASCII case folding with
`i`. General RegExp objects, captures, and Unicode matching remain open.

`examples/order-id` matches the first CLI argument directly in the WASM
image's input region. A WASM embedder writes the little-endian length at
byte 65536 and UTF-8 bytes from 65540 before calling `main`. The C runtime
reads the invocation's input without copying. A missing first argument is
matched against the string `undefined`.

`examples/bigint` multiplies integers beyond 64 bits, compares signed
values, and logs decimal results. BigInt literals and local values stay
exact through WASM execution and use CBOR tags 2 and 3 in `console.write`.
The preview supports up to 8,192 bits of magnitude and keeps objects in
the invocation workspace through completion. The typed C API accepts and returns those values
using the same magnitude encoding. BigInt-enabled
images add private imports and export their literal memory so another
WASM host can supply equivalent operations.

`BigInt(value)` accepts finite integral Numbers, booleans, BigInts and integer
strings. Strings may use decimal, binary, octal or hexadecimal notation.
`Number(bigint)` rounds directly to the nearest binary64 value with ties to
even. BigInt conversion throws a catchable RangeError on a nonintegral or
nonfinite Number, and a SyntaxError on a malformed integer string.

A decimal literal and the same decimal supplied to `Number(text)` use one
binary64 rounding routine. It handles subnormals, signed zero, midpoint ties
and overflow with fixed working storage. Source literals accept numeric
separators. A numeric string accepts surrounding ECMAScript whitespace and
requires the entire string to match. A call such as `Number("1.25e2")`
compiles to a single numeric constant.

Callable `String` formats Numbers with ECMAScript shortest-decimal rounding and
preserves all decimal digits of a BigInt. Arrays use comma-separated conversion,
including holes, nested arrays, and cyclic references. Dynamic `+` selects
string concatenation or numeric addition after evaluating both operands.

Object literals support named, computed and shorthand data properties, concise
methods and object spread. A method such as `[key]() { return this.value; }`
retains its calling receiver. Spreading copies own enumerable data, including
Symbol keys and present indices in a sparse array. Object literals’
default prototype supplies `toString`, `valueOf`, `hasOwnProperty` and
`isPrototypeOf`. Calling an inherited method retains the original receiver.
A literal such as `{ __proto__: defaults, [id]: value }` sets its prototype
and defines an own property under the computed key.

Enumerate own data with `Object.keys`, `Object.values` or `Object.entries`.
`Reflect.ownKeys` also includes symbols and non-enumerable keys. All six
enumeration methods order array indices numerically before other string keys
and then symbols. A sparse array is enumerated by its present properties.

Create dictionary objects with `Object.create(null)`, or pass another ordinary
object to inherit its properties. Dot and bracket access, `in`, `Object.hasOwn`,
`Object.getPrototypeOf`, and `Object.setPrototypeOf` operate on the same live
objects. Strings and Symbols are distinct property keys. Array indices also
accept their canonical string spellings.

Each invocation has an isolated Symbol registry. `Symbol("job")` creates a
fresh identity, while `Symbol.for("job")` retrieves the same identity throughout
the invocation. Maps and Sets accept both as keys. Standard well-known symbols
have stable identities defined in the image format. Symbol values stay inside
the invocation. `String(s)` and `s.toString()` expose their descriptions.

A Set stores mixed JS values. Equal strings and BigInts share an entry,
all NaN values share an entry, and two separately allocated sets have
distinct identities. Construction, size, add, has, delete and clear are
available. Set references can pass between guest functions and stay within
one invocation. Construction accepts another Set, an array, or the Unicode code points of a string.
A Map can consume an array of entries and stores tagged keys and values.
`keys()`, `values()`, and `entries()` return live iterators for arrays, Sets
and Maps. Deleting and reinserting a Map key moves it to the end of the
iteration. Breaking from a loop leaves the built-in iterator available for
the next call to `next()`. User-defined iterator hooks remain open.

Nested array literals preserve holes and identity. Numeric indexed reads,
writes, and membership work across dense and sparse arrays. For example,
`1 in [0,,2]` is false and `1 in [0,undefined,2]` is true. Setting
`length` drops indexed elements above the new bound. Extending it adds
holes. `Array(3)` creates three holes and `Array.of(3)` creates one element.
`push` evaluates its arguments before appending them. `pop` removes the
last position, including a hole. A `for...of` loop observes an array's
current length on each advance. On strings it consumes Unicode code points.
Named calls to `map`, `filter`, `forEach`, `some`, `every`, `find`,
`findLast`, `findIndex`, `findLastIndex`, `reduce`, and `reduceRight`
capture the initial length and read elements as they visit them. A callback
can change later elements or suspend for a host reply. SXML describes each
method's traversal. The compiler links the methods a program uses as
ordinary WASM functions. A pure numeric reducer can run in the traversal's
own frame across contiguous numbers. At a hole or mixed value, the traversal
resumes ordinary callback dispatch at that index. Borrowing methods from
Array.prototype, subclass species constructors, and inherited indexed
getters remain open.

Pure numeric calls to `Math.abs`, `ceil`, `floor`, `trunc`, `sqrt`, `fround`, `min` and `max`
compile directly to WASM. The eight standard Math constants become binary64
literals. A variadic min/max call folds its arguments as they arrive. The
specification tracks each Math member individually.

The runner also accepts standalone WASM modules using a supported
instruction family, including modules without Tinyscript imports. The
spec records coverage by instruction family and lists scenarios that
exercise the design constraints for the remaining runtime. To compare binary32 and
binary64 arithmetic, conversions, and traps with V8 on identical WASM bytes,
run `node tests/wasm-numeric.mjs` from the built tinyscript directory.

## Implementation and scope

[docs/compiler.md](docs/compiler.md) and [docs/ir.md](docs/ir.md) explain
how the compiler works, from source text through the typed `ta_ir` optimizer
to its two backends: internal register bytecode (the primary embedded engine)
and standard WebAssembly (for external WASM hosts and inspection).

[The checked specification](spec/tinyscript.xml) inventories the source tree,
dependencies, C API, language features, and standard WASM instructions. It
distinguishes partial implementation, planned work, and deliberate exclusions.
`make spec` validates the XML and writes a readable reference to
`build/reference.md`.

The executable profile includes scalar numbers and booleans, local bindings,
numeric expressions, conditional expressions, nullish coalescing,
direct function calls, named imports, if/else, while,
do/while, classic for loops, single-statement bodies, break and continue, and host output. Conditions use JavaScript
truth conversion for the supported primitives, Maps, and Sets.
String literals and the cooked text of untagged templates retain their UTF-16 code units in the image. Nested substitutions evaluate and convert to text in source order. Internal functions
can accept and return strings, concatenate them, compare them, and read their length.
String methods can slice, trim, search, read relative code units or code points, and detect or repair unpaired surrogates. Known receivers compile directly to their string operations. A dynamic receiver selects the method at runtime. Methods keep their identity when read as properties or passed to `Reflect.apply`. Indexed reads expose individual UTF-16 code units. A concatenation can
extend existing storage while earlier string values keep their original length and contents. Passing a
literal through a branch or function needs no heap allocation. Console output
converts lone surrogates to the UTF-8 replacement character. Conditional branches and logical expressions evaluate only the selected path.
A mixed result carries its JavaScript type. For example, `typeof map.get(key)`
can distinguish a missing entry from a stored string. The compiler first tries a numeric entry for
unannotated parameters. When the body needs a dynamic receiver, it can
compile those parameters as tagged values. An explicit `any` or `unknown`
parameter and a callback's generic entry also preserve the argument's type. Assignment targets and lexical shadowing are still restricted. The
effect API, WASM loader and interpreter are implemented in freestanding C.
`-g` emits a standard function name section. Source maps and DWARF are
planned. Open work includes generator objects, iteration protocols, general
objects, the full RegExp API, and complete SCXML datamodel coverage.
The standard runtime scope includes BigInt and the ECMAScript built-in
classes. The current executable profile implements only the entries marked
implemented or partially implemented in the specification.

## Invocation memory

A prepared WASM module shares its initial data across invocations. Modules
with stores receive private pages in each invocation's workspace. Unaligned
loads and stores can cross page boundaries. Growing a memory keeps existing
page contents in place and preserves guest object handles. Growth returns
the previous page count on success and -1 when the declared maximum or
available workspace is exceeded. Read-only modules can use logical zero
pages without reserving their backing bytes.

Compiled programs collect under allocation pressure before entering a runtime
import. The collector traces the guest frames and moves live payloads inside
the invocation's workspace. Closures, cyclic objects, collection keys and
iterator cursors keep their identities. Raw integer lanes that could contain
an object handle can keep additional objects alive.

An embedder can call `ta_tinyscript_collect` between execution slices with
separate scratch. It reports bytes held before and after collection, plus
the number of live handles. A parked generator or CBOR request can be
collected. A pending message remains readable at its original address until
the host replies. If the planning scratch is too small, the call returns
`TA_TINYSCRIPT_LIMIT` and the embedder can retry. Collection pauses are
synchronous.

`WeakMap` and `WeakSet` accept objects and nonregistered symbols. A live
weak map retains a value when its key is independently reachable. This
also covers chains where a value leads to another key. Entries with dead
keys disappear before the collector reuses their handles. Constructing a `WeakRef` or calling `deref()` keeps its
target alive for the current JavaScript job. A host running several
generator turns can call `ta_tinyscript_end_job` after a yield to release
those targets. A later collection clears unreachable references. Fuel
pauses and synchronous host replies stay within the current job.
Finalization callbacks remain in scope.

## Keep guest state across calls

A host can open one program and a separate session of it for each of its own sessions.
`ta_tinyscript_session_open` takes a `ta_tinyscript_session_request`: the program, the engine it runs on, caller-owned memory and a slot count. Each
slot starts as `undefined`. A slot can retain any JavaScript value,
including an object graph, a symbol, a map, or a closure. The collector
traces these values until the host overwrites or clears the slot.

In `tests/realm.ts`, the embedder calls `initialize()` and saves the returned
session in slot 0 with `ta_tinyscript_save_result`. It writes the disconnect
time into slot 1 with `ta_tinyscript_write_slot` and passes the indices
`{0, 1}` to `ta_tinyscript_call` for `disconnected(session, at)`. Calling
`retry(session, at)` with the same session then observes the updated
deadline. The embedding test also retains a closure that reads the session
after slot 0 has been cleared and the heap compacted.

Calls use the usual fuel, yield, and CBOR reply APIs. One call must finish
before the next starts, except a call its fuel stopped (`YIELD`): the next
`ta_tinyscript_run` continues it, and a new call abandons it, unwinding its
frames as an uncaught exception would but running no guest code (no
`finally` block, no iterator's `return`). What the stopped call wrote stays.
Each call drains its promise jobs at its end, but starts a job only while an
eighth of the run's fuel is left: jobs it could not start stay queued, in
order, and `ta_tinyscript_run_jobs` runs them as a call of its own at the
embedder's next stable point (`TA_TINYSCRIPT_DONE` at once when none is
queued). A realm with jobs queued parks whole.
A failed argument check preserves the preceding result. Clearing a slot sets it to `undefined`; ending a JavaScript job
releases WeakRef keep-alives independently. All slot indices refer to the
session supplied on that call.

## Unicode lexical data

The generated JavaScript and TypeScript parsers share Unicode 17.0 identifier
and whitespace facts. Tinyscript classifies non-ASCII input once, preserving
each scalar’s byte width so the parser’s locations index the original source.
The compiler reads strings, templates and regular expressions from that source.
Identifier comparison decodes Unicode escapes and preserves the exact spelling,
including any combining marks.

To regenerate the data, download `DerivedCoreProperties.txt`,
`UnicodeData.txt`, `SpecialCasing.txt`, `DerivedNormalizationProps.txt`,
`PropList.txt`, `emoji/emoji-data.txt`, `DerivedBinaryProperties.txt`,
`extracted/DerivedGeneralCategory.txt`, `Scripts.txt`, `ScriptExtensions.txt`,
`PropertyAliases.txt` and `PropertyValueAliases.txt` from the [Unicode 17.0 character database](https://www.unicode.org/Public/17.0.0/ucd/),
and `emoji-sequences.txt` and `emoji-zwj-sequences.txt` from its [emoji data](https://www.unicode.org/Public/17.0.0/emoji/).
From `tinyscript/`, verify each file against the SHA-256 digests in
[grammar/unicode.xml](grammar/unicode.xml), then run:

```sh
sxml xquery --param=derived=/path/to/DerivedCoreProperties.txt --param=characters=/path/to/UnicodeData.txt --param=special=/path/to/SpecialCasing.txt --param=normalization=/path/to/DerivedNormalizationProps.txt --param=proplist=/path/to/PropList.txt --param=emoji=/path/to/emoji-data.txt --param=mirrored=/path/to/DerivedBinaryProperties.txt --param=categories=/path/to/DerivedGeneralCategory.txt --param=scripts=/path/to/Scripts.txt --param=extensions=/path/to/ScriptExtensions.txt --param=names=/path/to/PropertyAliases.txt --param=values=/path/to/PropertyValueAliases.txt --param=sequences=/path/to/emoji-sequences.txt --param=zwj=/path/to/emoji-zwj-sequences.txt --output=grammar/unicode.xml --force spec/import-unicode.xq
```

The regular build reads the checked-in XML and generates its C tables locally.
The [Unicode data license](grammar/UNICODE-LICENSE.txt) accompanies those tables.

## Query language coverage

The reference catalog records MDN JavaScript feature paths, including constructor
cases, prototype methods, well-known symbols and individual language features.
The coverage query joins catalog entries to the Tinyscript specification
and points to evidence where available. From `tinyscript/`:

```sh
sxml xquery --context-item=spec/tinyscript.xml --param=prefix=Set spec/coverage.xq
sxml xquery --context-item=spec/tinyscript.xml --param=prefix=Number.isSafeInteger spec/coverage.xq
sxml xquery --context-item=spec/tinyscript.xml --param=area=statements --param=prefix=try_catch spec/coverage.xq
sxml xquery --context-item=spec/tinyscript.xml --param=area=operators --param=status=planned spec/coverage.xq
```

The default area is `builtins`. Other catalog areas are `classes`, `functions`,
`grammar`, `operators`, `regular_expressions` and `statements`. Each status
applies to its exact catalog path. For example, optional catch bindings
work even though the broader try/catch entry has outstanding work.
A reviewed built-in lists its outstanding direct standard members as planned.
Unassessed identifies a compatibility case or extension awaiting a specific
review. The catalog also records deprecated and nonstandard entries. The
pinned input is the CC0 `data.json` in `@mdn/browser-compat-data@8.1.12`.
Ordinary builds use the checked-in XML and work offline. To regenerate it:

```sh
sxml xquery --param=data=/path/to/data.json --force --output=spec/mdn-surface.xml spec/import-mdn.xq
```

## Embed

See [the public C header](include/tinyscript.h). Its nouns are a compiler,
a program, an engine, a session and a step. The compiler consumes named
source bytes and a scratch region and writes a caller-owned WASM image.
Hosts that compile repeatedly can retain the parsed grammar with
`ta_tinyscript_compiler_init` and name it in the compile request.
`ta_tinyscript_program_open` borrows the image and opens it as a program,
in a workspace it retains or in a block from an allocator sized from the
image. The host can supply all source bytes in the request or provide a
resolver for missing imports. A resolver returns immutable bytes that
remain valid until compilation returns. The compiler asks once per
reachable module.

An engine holds the stacks every session on one host thread runs on, and
the host packet and scratch those sessions exchange CBOR through. Each
session has its own workspace and can share a program with others. A
session request may instead give a workspace with no data when its
engine has an allocator: the heap grows from the allocator as needed;
capacity 0 sets no cap, any other capacity is the embedder's cap, a
collection's move included. Fuel counts decoded WASM operations.

For an export such as `append(s: string): string`, call
`ta_tinyscript_call` with the request's `values` pointing to a `TA_TINYSCRIPT_STRING_VALUE` containing
UTF-16LE bytes. Arguments are copied before the call returns. After
`ta_tinyscript_run` reports `TA_TINYSCRIPT_DONE`, use
`ta_tinyscript_read_result`. A zero-capacity buffer reports the required
byte count for a string or BigInt. Repeat the read with that capacity to
take ownership of a copy. BigInts use the unsigned magnitude conventions
of CBOR tags 2 and 3. Images with managed exports declare their source types
in version 2 of the `tinyscript.abi` custom section.

A session that returns `TA_TINYSCRIPT_EFFECT` exposes a CBOR message
in `step.message`. A request is `[0, requestID, method, arguments]`.
Respond using `ta_tinyscript_reply` with `[2, requestID, result]` on the same
session. The host chooses how to transport and authorize these calls.
The request bytes remain valid until a matching reply succeeds.
Invalid or stale replies leave it parked. The protocol and admitted payload
types are listed in the [specification](spec/tinyscript.xml).

An application can define its own operations through one built-in module.

```js
import {request} from "tinyscript:host";

export function nextBatch(queue, cursor) {
    return request("queue.read", [{queue, after: cursor}, 32]).rows;
}
```

The C host opens the engine with exclusive packet and scratch buffers
(`host_packet` and `host_scratch` of its request) before running this module. The request names the operation
and carries the whole argument array as CBOR. A reply can carry a record,
an array, a string, a Number, a BigInt, a Boolean, null or undefined.
The call resumes at the same expression with that value. A malformed reply
leaves the request available for retry. The CLI supplies the clock, random
and console operations. Application-specific methods belong to the embedder.

A program can compile a function from text at run time, as `new Function`
would, through a second built-in module.

```js
import {compile} from "tinyscript:compiler";

export function scorer(formula) {
    return compile("order", "return " + formula + ";");
}
```

The executor keeps what it compiles in a cache from its allocator, keyed by
the text, up to the executor request's `compile_cache_bytes`; with none, or
without an allocator, `compile` ends the run with `TA_TINYSCRIPT_UNSUPPORTED`.
Every session of the executor that compiles the same text shares the code,
and a collection lets it go once no session reaches it. Text that does not
parse throws a `SyntaxError`. A compile costs fuel, about 90,000 steps and
8 a byte of text charged before it starts, and 500 a byte of the register
code it made past its first 4 KiB charged when it ends (a cache hit half a
step a byte): a run with less fuel left than the first part ends where the
call is, and the next run compiles it, ending spent when it costs more than
that run's fuel. Its workspace grows with the text. Compiled code binds the session
variables of the program that compiles it, as the program's own code does.

The same module's `evaluateScript(source)` runs a second script in the
realm, as a page runs another `<script>`: its `var` and function names
land on the global object, its `let`, `const` and class names in the
realm's script environment, and a name that collides with one already
declared throws a `SyntaxError` before any of it runs. It is compiled and
cached as `compile`'s text is, and returns `undefined`. The command line's
`tinyscript --script --global NAME=FILE#EXPORT script.js` gives a Script a global
of the host's: what the module `FILE`'s `EXPORT` returns, bound before the
Script runs.

## Plan

The work toward a complete engine is part of the specification: the
`plan` element of `spec/tinyscript.xml` holds its goals, its decisions,
the gates every packet is held to (instructions against QuickJS-ng,
memory per session, test262 in strict mode, the W3C SCXML suite, the
corpus), the corpus with its census, and the packets of each phase.
Packets land on `main` (`mise run land`); the `tinyscript` branch keeps the
history before 2026-12-05. `make spec` checks the plan's references and renders it in
`build/reference.md`. `spec/plan.xq` reports where the work stands:

```sh
sxml xquery --context-item=spec/tinyscript.xml --param=action=status spec/plan.xq
sxml xquery --context-item=spec/tinyscript.xml --param=action=next spec/plan.xq
sxml xquery --context-item=spec/tinyscript.xml --param=action=show --param=packet=p1-sessions spec/plan.xq
```

Where the work stands (`validate.xq` refuses a table that differs from
the plan, so update both in one commit):

| Packet | Status | What |
|---|---|---|
| p0-land | done (8ccad33a) | Tinyscript follows the repository's rules on its branch |
| p0-plan | done (c1f3d9b2) | The plan is part of the checked specification |
| p0-census | done (eebaa7e9) | Each feature carries its measured tier and frequency |
| p0-corpus-upstream | done (ad15261e) | The pinned projects become corpus programs |
| p0-transcripts | done (0f35b030) | Canned answers in XML, replayed by one driver |
| p0-corpus-blind | todo | Programs generated blind against vendored libraries |
| p0-corpus-charts | todo | Chart code as a corpus of its own |
| p0-test262 | done (af41fc2b) | test262 in strict mode, per feature |
| p0-bench | todo | One instruction gate over every workload |
| p0-memory | done (8b6964b0) | Bytes per session beside QuickJS |
| p0-corpus-real | done (fc3d08e468e5) | The real-code gate's inputs in the corpus |
| p0-split-builtins | todo | Each built-in in files of its own |
| p0-process | done (795a0e5c) | Agents land from private workspaces with one tool |
| p1-sessions-spike | done (9f3bdc94) | What a session needs, measured before the heap is frozen |
| p1-split | done (6f740f40) | The compiler and interpreter in reviewable modules |
| p1-heap-api | done (21be0935) | A frozen internal heap and object interface |
| p1-writable | done (25f92f82) | Mutation of shared objects goes through the writable calls |
| p1-sessions | done (6b232c8d) | Many sessions in one instance's memory |
| p1-instructions | done (88fa0d93) | recent and reduction ahead of QuickJS-ng |
| p1-state | done (9676958a) | A session is stored as its values |
| p1-strict | done (2b8dbdfd) | Strict semantics everywhere, SCXML's exceptions named |
| p1-errors | done (fca4af4a) | An uncaught exception says what and where |
| p1-runtime-compiler | done (0eca52c4) | The compiler callable inside an invocation |
| p1-ir | done (a9900e132e0335b88401739cf8ce238c0b60e5b7) | The intermediate representation, declared in the spec and generated |
| p1-emitter-proof | done (f13d27d20bef1cdad548fa862ff9928da6b8da23) | One lowering file through the IR, the images unchanged |
| p1-tree | done (93eb9fab) | The grammar's symbols and fields as generated enums; the tree measured |
| p1-grammar-tables | done (0272007d) | Generated parsers read their grammar in place |
| p1-grammar-upstream | done (0e255a73ae033088f74b0cedc1750f83426974ee) | The grammar overrides upstreamed into tinyparse's standard grammars |
| p1-grammar-census | doing | The grammar gaps census 2 found, closed in tinyparse's standard grammars |
| p1-drivers | done (868b2b6b) | The protocol drivers generated from the spec |
| p1-tables | done (d05191d9) | Switches that are tables, generated |
| p1-lower-frame | todo | The frame the lowering families share |
| p1-resolve | done (b1baf935) | A resolve pass over the tree |
| p1-lower-expressions | doing | Expressions lowered from the tree |
| p1-lower-statements | doing | Statements and control flow lowered from the tree |
| p1-lower-patterns | doing | Patterns lowered from the tree |
| p1-lower-functions | doing | Functions, closures, generators, async functions and classes lowered from the tree |
| p1-lower-modules | doing | Modules and the entry's host forms lowered from the tree |
| p1-code-quality | doing | The lowering stays generated and data-driven, without arbitrary limits, and agents are told how |
| p1-summaries | todo | Functions compiled callees first, against summaries |
| p1-retire | done (37cea3938) | The token compiler removed |
| p1-estree | done (8cb62966) | The ESTree projection generated from a mapping in the spec |
| p1-baseline | todo | The new baseline: instructions and memory against QuickJS-ng |
| p1-interpreter-cases | later | The interpreter's numeric cases generated from instruction semantics |
| p2-scripts | done (159bb009) | Scripts: statements at top level, and for...in |
| p2-modules | doing | Modules as published packages write them |
| p2-compiler-scale | todo | The compiler takes real files |
| p2-globals | done (b25af893) | Every built-in global is a first-class value |
| p2-native-coercion | done (5ac29f97) | Library calls coerce through guest code |
| p2-type-imports | done (7363b1db) | Type-only imports and declarations erased |
| p2-typescript | todo | Erasable TypeScript as libraries write it |
| p2-enums | done (ed3ed8ec) | TypeScript enums: their values as tsc emits them, their members as constants |
| p2-parameter-properties | done (40142b58) | TypeScript parameter properties, with defaults and beside destructured parameters |
| p2-cli-results | done (6c9dca27) | The command-line tool prints any result as JSON, raw text or flat lines |
| p2-cli-cases | done (fc9fdb2f) | The command-line tests are XML cases, run by one data-driven runner |
| p2-test262-scope | done (e1c466dd) | test262 skips what is out of scope or not yet planned by feature, and reports skips apart from failures |
| p2-bindings | done (c0cb5756) | Destructuring, spread, rest and default values |
| p2-generators | done (907a65c4) | Generators complete |
| p2-async | done (e689a796) | Promises, async functions and the job queue |
| p2-async-memory | todo | Native promises: a pending promise and an async generator at QuickJS's size and speed |
| p2-record-size | done (ff97881d) | A smaller ordinary object record |
| p2-library-ahead | todo | A compile parses each source once, and fast |
| p2-native-builtins | todo | Built-ins in C: native drivers for the ones that call guest code |
| p2-bytecode-backend | done (eecad00f) | Complete Backend A register bytecode and retire the stack WASM interpreter |
| p2-strings | done (0b2a2636) | Strings and templates complete |
| p2-collections | done (255cb4c4) | Array, Object and JSON complete |
| p2-classes | done (1affed2c) | Classes and errors complete |
| p2-control | todo | Iteration and exceptions complete |
| p2-library | done (638506cb) | Map, Set, Date, Math and Number complete |
| p2-regexp | done (7a729a08) | Regular expressions complete |
| p2-host-protocol | done (f1a31a362189f298153b8bd9cdc29f90906ea5a8) | Redesigned host protocol: notifications, async pipelining and binary payloads |
| p2-web-platform | done (33fea0693f03) | The pure web-platform APIs as built-ins |
| p2-dynamic-code | todo | eval, new Function, import() and tinyscript:compiler |
| p2-linked-parity | done (39330ed4) | Code compiled at run time is indistinguishable from code compiled ahead of time |
| p2-complete | doing | The complete tier |
| p3-datamodel | done (043887c8) | The SCXML adapter becomes a datamodel |
| p3-sessions | todo | Sessions after the datamodel: what p3-datamodel measured and left |
| p3-conformance-page | todo | A conformance section on the website: every test262 test browsable, run live in four engines, compared and timed |
| p4-compiler-refactor | later | Ruthless compiler refactor for optimization and typehint-driven speed |
| p4-wasm-host | done (a24aca84) | External WebAssembly host backend (Backend B) and runtime linking ABI |
| p4-wasm-host-perf | done (acd5ccfc) | Eliminate wasm-host dispatch shim and interpreter-inside-WASM fallback |
| p4-wasm-merge | done (a24aca84) | Freestanding C11 single-module WebAssembly AOT merger (no wasm-merge or wasm-ld) |
| p4-release | later | Release artifacts and a release repository |
| p4-debug | later | Debug info as WebAssembly DWARF, and images that carry their sources |
| p4-resumable-compile | todo | The compiler resolves imports through the host protocol, resumably |
| p4-temporal | done (6e7188fe) | Temporal, on the clock effect and host-supplied time-zone data |
| p4-intl | done (2100cfc8) | Intl, built only when used, with host-supplied locale data, "en" without it |
| p4-realms | done (19f56002) | Several realms over one heap: test262's createRealm |
| p4-shared-memory | done (b9285761) | SharedArrayBuffer, Atomics and test262's $262.agent |
| p5-wide-intrinsics | done (fc252296a2f3) | Widen intrinsic ids from uint8_t (256 full) to uint16_t |
| p5-bc-builtins-core | done (6216807f2f597601be140590c66c0b9f96361580) | Precompiled privileged bytecode built-ins pipeline, program/module split, and sync pilot |
| p5-bc-proxy | done (cf28a9f4bd1921ed73e7dcf3fdd54dea2885fa25) | Generic ECMA-262 Proxy §10.5, Reflect, Object.* and namespace operations in bytecode |
| p5-bc-arrays | done (872d3fc7ef66dec93df14eb364c0264bb45b5368) | Array, TypedArray, Iterator, Collection and DisposableStack built-ins in bytecode |
| p5-bc-regexp-json | done (f813b328a82d61140c1deaa95ed4c6e99b8abdd2) | RegExp protocol and JSON reviver/replacer/toJSON built-ins in bytecode |
| p5-bc-promises-web | done (d7f568e55c5697ef701f83c24b8bb3854483c75b) | Promise combinators, ShadowRealm wrappers and Web API reentrant shells in bytecode |
| p5-bc-cleanup | done (db562da29010408b9c446ed2e6554a9971767023) | Delete visit.c and dead C drivers, audit remaining ta_unsupported sites, full verification |
| p6-strict-harness | done (4195193f916a7c3a4cb8b69672e7b17bc2fa05c9) | Enforce negative_type and include staging/ in test262 harness |
| p6-strict-runtime | done (58763c61894e0ac81ba7ff2a3429361bb9d50ec0) | Close all runtime, Proxy, class-private, realm, Intl, and Proxy-ToPrimitive strict failures |
| p6-strict-parser-modules | doing | Close all parser, RegExp literal, comment, dynamic-import, and module strict failures |
| p7-compiler-profile | done (039832485cd0171c6410e1d96260bb8b02c663fd) | Profile real libraries under Callgrind and lock compiler optimization targets |
| p7-temp-locals-and-opt | todo | Temp-local reuse, liveness regalloc, SCCP/GVN/LICM, inlining, and fixpoint summaries |
| p7-calling-convention | doing | Exact-arity stack-slice calls and monomorphic call/method/property inline caches |
| p7-typed-shapes | todo | Typed object shapes, guarded unboxed field/array loads, and TS hint propagation |
| p7-final-verify | todo | Full verification: 100% strict test262 and full benchmark sweep vs QuickJS-ng |

`mise run census` fetches the pinned corpus, runs the census over it and
writes `spec/tiers.xml`: each feature's and member's share of files, the
projects using it, and its tier (everyday when at least 2 % of files use it
in at least four projects). `build/reference.md` shows them beside each
feature, and `validate.xq` refuses a tier written by hand or a stale file.

A packet is done when its checks pass; it then names the commit that
landed it, and `validate.xq` refuses a done packet without one or one that
waits for an unfinished packet.

## Verify and measure

```sh
make -C tinyscript test
make -C tinyscript bench
make -C tinyscript callgrind
```

The default comparison uses vendored QuickJS-ng. A separate
`callgrind-upstream` target accepts the path to Bellard’s QuickJS release.
Both peers are benchmark-only dependencies. Each comparison checks equal
results on seventeen workloads including a reconnect policy, a generator, string
construction and a telemetry subscriber that catches malformed JSON frames. The Callgrind targets count instructions inside
prepared invocations. Set `VALGRIND` to select the profiler executable.

The compiler inlines eligible scalar helpers. During image preparation the
interpreter binds numeric operands to registers and groups arithmetic,
local writes and branches into blocks. A small fuel grant can still step
through individual WASM instructions. See the [benchmark results and
reproduction commands](bench/RESULTS.md).


A JavaScript function with mixed returns, or a TypeScript parameter annotated
with `unknown`, `any`, or a union of supported primitive types, can carry its
actual type through calls and suspension. For example, `return ready ? 200 :
"pending"` returns a Number on one path and a string on the other. The C
embedder uses the `values` of `ta_tinyscript_call` and `ta_tinyscript_read_result` to
pass and receive the concrete kinds. An embedder can open a session and save results in slots. Passing a slot to another export preserves guest object identity across calls and collections.

## SCXML host integration

With TinyActors Core release libraries and the repository's converted W3C
ECMAScript fixtures available, run `make -C tinyscript scxml-test`. Set
`CORE_LIB` or `W3C_ECMASCRIPT` to select alternate build directories.
This optional test links the actual SCXML processor. Core chooses transitions
and dispatches events. Tinyscript compiles the image’s expression table,
creates a realm for each session, and evaluates guards, assignments and
event reads against the same captured bindings. The runner requires the
chart to log its passing outcome and finish. A failed guard can take the
chart to its failure state. Guest exceptions produce error.execution events. A host glue failure still fails the fixture independently of the chart outcome.

The regression target reads the entire official manifest. All 191 fixtures pass
(158 mandatory and 33 optional). Five additional charts exercise script scope,
nested foreach loops, Unicode system variables, delayed payload capture, and
XML document identity across event delivery.

The adapter queries active states from Core for `In(id)`, exposes session
metadata and event fields, and advances the logical clock to the next
deadline when idle. Core invokes separate WASM script entries at chart start or action execution.
A script’s top-level var and function declarations can be read by later actions.
Action-level let and const bindings live for the duration of their block. Nested foreach loops share object identities and preserve the original
item sequence. Send, invoke and donedata capture content, namelists and
parameters as CBOR. Each receiving realm decodes its own guest values. Invoke
parameters override the matching child data initializers. Runtime invoke URLs resolve against the linked companion documents.
The BasicHTTP test transport encodes a POST, parses its wire bytes on loopback,
and delivers the resulting event. The SCXML adapter exposes parsed XML documents
and elements in the guest realm. Standalone ECMAScript does not depend on XML.


The embedding API exchanges data trees through `ta_tinyscript_write_cbor_slot`
and `ta_tinyscript_read_cbor_slot`. Imports accept definite-length CBOR
using minimal integer and length heads. Safe integers and binary16/32/64
floats become Numbers, larger integers and tags 2 and 3 become BigInts.
Records use unique UTF-8 text keys. Booleans, null and undefined are distinct.
Exports preserve signed zero. Arrays serialize indexed values, with undefined
for holes. Records serialize own enumerable fields. Cycles, lone surrogates,
symbol keys and unsupported object types return UNSUPPORTED. A repeated
reference is serialized by value. Callers supply separate scratch for nesting
and can retry a short buffer without rerunning JavaScript.
