# The Tinyscript machine

The compiler describes a program once. The bytecode backend writes a program
for the embedded interpreter. The WebAssembly backend writes a program for a
WebAssembly engine. Each can compile and execute a program without the other.
This is the contract for compiler and runtime maintainers. The application
chooses the target; it does not choose an execution strategy per function.

## A call names a function, not a position in a file

A program defines functions, imports, globals, literals and entry points.
Each reference names an item in one of those sets. An import has a signature
and a runtime operation. Adding an import cannot change the meaning of a
reference to a definition. A function declares parameters, a result, mutable
locals and typed intermediate values. A value may carry a JavaScript tag or
have a known representation. A known number is distinct from its boxed form.

The machine evaluates operands in order. A call either produces its result
or transfers control to the enclosing handler with the thrown value. A
dynamic call carries the receiver, arguments, callee and construction context.
Calls that can invoke guest code, throw or collect retain those properties
even if the result is unused. A source site belongs to the operation that
can fail, before either backend assigns instruction addresses.

Branches name labels. Every incoming edge supplies the values the label
expects. A return, throw or unconditional branch has no fallthrough value.
The assembler checks the types of operands, arguments, results and joins,
and resolves labels. It builds the same representation for a source function,
a module initializer, a dispatcher and a generated adapter. It writes no bytes.

## Code generation works without optimization

Resolution gives code generation the bindings, captures and call targets.
Code generation uses the assembler to express the program's behavior. The
optimizer takes this program as input. It can propagate facts, fold operations,
remove dead definitions and specialize calls. A conversion pass makes the
chosen value representations explicit. Verification checks the result before
emission. No optional optimization is necessary to make a program valid.

The compiler can finish a function before it starts the next one. A later
function uses its signature and summary. Only the backend assigns physical
registers, stack positions, instruction encodings and offsets. The linker
resolves references after the program's imports and definitions are known.

## A suspension has an explicit successor

Consider `const total = subtotal + await tax(order)`. The call of `tax` may
throw immediately. Once execution reaches `await`, the continuation needs
the value of `subtotal` that the addition has already read. Reading it again
after the promise settles would give a different answer if another job
changed it. The call must not run twice, even when the promise is already
fulfilled.

Each suspension identifies its resume point and the values live across it,
including partially evaluated expressions. Resumption supplies a completion:
normal, throw or return. The successor runs under the original handlers.
For example, `return()` on a generator runs an enclosing `finally`, which
can itself yield before the pending return completes. A suspended computation
retains its defining module, realm and reachable values. The collector can
find those values between calls. Starting, resuming an executing generator
and resuming a completed generator follow the same rules on both targets.

The interpreter resumes at a bytecode instruction. WebAssembly enters a
compiled function at a resume label with the saved values. Neither target
keeps the caller's native stack alive. Ordinary calls need no continuation
record. A language suspension differs from exhausting an interpreter fuel
budget: the latter pauses execution without delivering a JavaScript value.

## Each target owns its image

The bytecode image contains the instructions, constants, operand lists,
frame descriptions, exception tables, source sites and module data the
interpreter needs. The loader checks references and bounds before execution.
The dispatcher describes which calls can bypass it and which native hooks
must run. The loader checks that description; it never recognizes a sequence
of WebAssembly instructions to discover the dispatch policy.

The WebAssembly backend assigns types, function indices, table slots and
branch depths. It makes live references visible to the collector at calls
that can collect. A runtime request to invoke guest code, including a Proxy
trap, constructor or promise job, enters compiled WebAssembly. Built-ins
written in TypeScript use the selected backend too. The runtime provides
objects, collection, intrinsics and the job queue. It does not need a second
copy of the program to service a call.

## The host links code compiled at run time

`eval` and `new Function` use the same compiler as the enclosing program.
For bytecode the executor links the new image. For WebAssembly the host
provides a callback that instantiates and links the generated module against
the running runtime. It shares the runtime's memory, exception identity and
call table. Linking establishes the module's entry points before guest code
can call them. A failed link publishes no callable. The host keeps the
instance available while its closures or suspended calls can still run.
The compiler-free runtime refuses dynamic compilation explicitly.

## What the two targets must agree on

Tests run the same source through the interpreter and an actual WebAssembly
engine. They compare values, effects, job order, throws and source locations.
They resume after collection, throw into a suspended generator, return through
a yielding `finally`, and call a dynamically compiled closure after its
creator has returned. Image tests reject cross-target dependencies: no
WebAssembly envelope for bytecode, no bytecode payload or interpreter entry
for WebAssembly. A successful round trip through another target is not an
execution test.
