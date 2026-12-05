# Design note: a compile that asks for its sources through the host protocol

Packet p4-resumable-compile, decision d-imports-through-protocol. Status: draft, to be refuted
before code (the packet's third step).

## Whom it serves, and who pays

It serves the embedder that cannot answer a source lookup synchronously: a binding fetching
modules over the network or from an asynchronous file system, and a program whose `import()`
names its module only at run time (Pi's computed imports). They get one mechanism for both
compile time and run time, the host protocol's version 2. The CLI, the bench, the tests, the
replayer and `images.rb` pay a migration (the callback goes, with `!`). Nothing is paid per event or
per session: the compile is not on the run loop, and compiled images are unchanged.

## What exists

- `ta_tinyscript_compile_request.resolve(context, name, &text)`: a synchronous callback. `name` is a
  canonical relative path; INVALID means "no such file" (a missing candidate is normal: the
  TypeScript extension candidates, the `package.json` walk up the folders, `node_modules/` in each
  folder above).
- It is called from 11 sites in `src/imports.c`, all inside the scan of one module
  (`ta_inventory_module` → `ta_scan` → the import statement's reading), often several in a row
  whose later ones depend on earlier answers (the package walk stops at the first `package.json`).
- `ta_inventory_modules` walks `program->modules`, which grows as imports are found; each module
  is scanned once.
- The compile workspace is scratch: discarded when `ta_tinyscript_compile_with` returns.

## The request on the wire

`[1, id, "source.read", [name]]`, an async request (frame kind 1), answered by `[2, id, bytes]`
(a byte string: the source's UTF-8) or `[3, id, {"name": "NotFoundError", "message": ...}]` for a
name with no file. Any other answer fails the compile with INVALID, as a callback's malformed
answer does today.

The question is the callback's question, a file by name, not "resolve this specifier from this
referrer". Module resolution (extension candidates, `package.json` `exports` and `imports`,
`node_modules`, CommonJS detection) stays in the compiler, in one place, instead of being
re-implemented in every host. Rejected: `"module.resolve", [specifier, referrer]`, which the
packet's first step proposed; it moves Node's resolution algorithm into each binding, and two
resolvers drift.

## Where the compile stops

A compile stops only between modules, never inside one: C has no way to keep a scan's stack.

1. Every lookup goes through one function, `ta_lookup(name)`, over a table the compilation keeps:
   name → bytes | missing | asked. A known answer returns at once. An unknown name is recorded as
   asked (it becomes a request frame) and the lookup reports *blocked*.
2. A blocked lookup makes the module's scan fail with a status of its own (not an error). Before
   each module's scan the compilation marks what the scan may change (the program's counts, the
   bump pointers of the arenas it allocates from, `source_count`); a blocked scan is rolled back
   to that mark and the module goes on a *retry list*. The lookup table and the request frames
   live in a region of their own, so the roll-back keeps them.
3. The other modules go on being scanned; a module the blocked one would have added is simply not
   there yet.
4. When `program->modules` is exhausted and the retry list is not empty, the compile stops and
   hands out its requests, every unknown name the round asked for.
5. Replies arrive in any order (the v2 reply reader routes them by id into the table). When none is
   in flight, the compile goes on: it scans the retry list again, then the modules those scans add.

Batching: lookups that do not depend on each other are asked together. The TypeScript candidates of
one specifier (`.ts`, `.js`, `/index.ts`, `/index.js`) are asked at once, as are the
`package.json` files of every folder up to the root. A module then waits one round per *dependent*
step of its resolution (the `package.json` it finds decides where to look next), at most a few.

Cost: a module is parsed once more for each round in which its scan blocked, so the work is
linear in the program's size times that small number of rounds, not the quadratic restart loop
the decision rejected (which compiled the whole program again for every new source). Each round
stops once for the whole frontier of the import graph, not once per lookup.

## What the compilation keeps between a stop and the answers

The compilation becomes an object that lives from the compile's start to its end, in the
caller's workspace (no allocation of the library's own):

- the compile arena and the program (what the scanned modules recorded);
- the lookup table and the request frames (in a region of the workspace kept apart from the
  part a roll-back restores);
- the retry list and the position in `program->modules`;
- not the parse trees: a module re-scanned is parsed again.

## The API (sketch; each call has at most three parameters)

```c
/* Starts a compile; the workspace stays the compilation's until compile_close. */
ta_tinyscript_status ta_tinyscript_compile_begin(ta_tinyscript_compiler *compiler,
    const ta_tinyscript_compile_request *request, ta_tinyscript_compilation **compilation);
/* Goes on: NOTIFY with each request frame (outcome.request its id, outcome.message the frame,
 * borrowed until the next call), EFFECT with request 0 when every request is out and none answered
 * yet, DONE with the image written to result, or INVALID/LIMIT/UNSUPPORTED with a diagnostic. */
ta_tinyscript_status ta_tinyscript_compile_run(ta_tinyscript_compilation *compilation,
    ta_tinyscript_compile_result *result, ta_tinyscript_outcome *outcome);
/* A [2, id, bytes] or [3, id, error] for a request in flight; the bytes are copied. */
ta_tinyscript_status ta_tinyscript_compile_reply(ta_tinyscript_compilation *compilation, ta_tinyscript_bytes frame);
void ta_tinyscript_compile_close(ta_tinyscript_compilation *compilation);
```

`ta_tinyscript_compile` and `ta_tinyscript_compile_with` keep their shape for a request whose
sources are all given. A compile through them that would have to ask for a source fails with
INVALID ("the request needs a source not given"), so its caller knows to drive the resumable
form. `resolve` and `resolve_context` leave the request.

## import() with a computed specifier (the packet's fifth step)

At run time the realm emits `[1, id, "module.load", [specifier, referrer]]` through
`requestAsync`'s path; the host answers with the module's source (or NotFoundError), and the
engine compiles it with the run-time compiler (`tinyscript:compiler`'s linked images), whose own
imports go through the same `source.read` requests. Out of scope for the first change; it depends
on linked images being able to import, which they cannot today (d-linked-images).

## Unverified, and what would refute it

- That a scan can be rolled back by restoring counts and bump pointers: anything a scan writes
  outside those (a shared table updated in place, `compilation->shifts`, a diagnostic) breaks it.
  Every write a scan makes must be listed and checked.
- That scanning other modules while one is blocked cannot change what the blocked one later reads
  (an export it imports is resolved after the whole inventory, in `ta_link_exports`, so this looks
  right).
- That the CommonJS check (`ta_module_typed`, a `package.json` read) can block like any lookup: it
  runs when a source is added, not in a scan.
