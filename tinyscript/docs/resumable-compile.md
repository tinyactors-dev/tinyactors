# Design note: a compile that asks for its sources through the host protocol

Packet p4-resumable-compile, decision d-imports-through-protocol. Status: revised after a fresh
agent's refutation of the first draft (347beb6a); what that review found, and what changed, is at
the end. Landed so far: the lookup table and request files (step 1), and discovery with
`compile_begin`, `_run`, `_reply` and `_close` and the WAITING status (step 2, `src/discovery.c`,
tested by `resumable_compile` in `tests/embedding/compiler.c`). Next: the callers move off `resolve` (step 3).

## Whom it serves, and who pays

It serves the embedder that cannot answer a source lookup synchronously: a binding fetching
modules over the network or from an asynchronous file system, and a program whose `import()`
names its module only at run time (Pi's computed imports). Compile time and run time fetch
modules the same way, through host protocol version 2. The CLI, the bench, the tests, the
replayer and `images.rb` pay a migration (the callback goes, with `!`). Nothing is paid per event
or per session: the compile is not on the run loop, and images do not change.

## What exists

- `ta_tinyscript_compile_request.resolve(context, name, &text)`: a synchronous callback over
  canonical relative paths; INVALID means "no such file". A missing candidate is normal: the
  TypeScript extension probes, the `package.json` walk up the folders, `node_modules/` in each
  folder above.
- Two call sites (`src/imports.c`: `ta_resolve_source`, `ta_package_json`), reached from module
  scans, from the CommonJS check of every supplied source before the inventory
  (`ta_commonjs_supplied`, with no tree), from scripts' `import()`, and from namespace texts.
- Lookups chain: an answer decides the next question (the first `package.json` found ends the
  walk; `#imports` lead to a bare specifier and its own walk; a found `.js` gets the CommonJS
  check, another walk).
- The compile workspace is scratch: `ta_compilation` is a stack local of `ta_compile_program`, its
  arena discarded on return.

## The request on the wire

`[1, id, "source.read", [name]]`, an async request (frame kind 1), answered by `[2, id, bytes]` (a
byte string, the file's UTF-8) or `[3, id, {"name": "NotFoundError", ...}]` for a name with no file.
Any other thrown reply fails the compile with INVALID and the reply's message in the diagnostic.

The question is the callback's, a file by name; module resolution stays in the compiler, in one
place. Rejected: `"module.resolve", [specifier, referrer]` (the packet's first step), which moves
Node's resolution into every binding.

## Two phases: discovery, then today's compile

**Phase 1, discovery** finds every file the compile will read, and nothing else:

1. Its work list starts with the supplied sources (modules and scripts). Each file on it is parsed
   once, and only for what it imports: its specifiers with their context (the importer's name;
   TypeScript, ES module or CommonJS; static, `import()` or `require`; `type: "json"`). Nothing is
   written to a `ta_program`.
2. Each specifier is resolved by the compiler's own resolution functions, run over the lookup
   table (name → bytes | missing | asked), with a third answer: *blocked*. Blocked travels through
   every resolution function the refutation listed (`ta_resolve_source`, `ta_read_source`, the
   TypeScript and CommonJS probes, `ta_package_json`, `ta_nearest_package`, `ta_module_typed` and its
   callback type, `ta_bare_import`, `ta_subpath_import`, `ta_package_source`, `ta_import_source`).
   A blocked resolution keeps its specifier pending, and the walk goes on with the next one.
3. A resolution that finds a file adds it to the work list (with its CommonJS check, itself a
   resolution that can block).
4. When the work list is empty and specifiers are pending, the compile stops and hands out every
   name asked in the round. When the answers are in, it resolves the pending specifiers again; no
   file is parsed twice.

Rounds: the longest chain of dependent lookups over the import graph, about four steps for a
package import (see the refutation's `#db` example), times the graph's depth where a found file's
imports are themselves blocked. Work: linear in files plus lookups.

Batching (optional, later): a resolution may ask the independent candidates of one step at once
(the TypeScript probes; the `package.json` of every folder up to the root). It trades fewer rounds
for more host reads; the first change does not batch.

**Phase 2, compile** runs today's `ta_compile_program`, unchanged, with the lookup table as a
closed-world resolver: a name it holds answers, any other name is missing. Since discovery ran the
same resolution functions, phase 2 asks only names discovery answered. A name it did not is an
internal INVALID ("discovery and compile disagree"), which the tests catch.

Consequences: the image is byte for byte the image the same sources compile to today; evaluation
order, indices, diagnostics and scripts, namespace texts, early errors and linking are untouched,
and there is no roll-back.

## What the compilation keeps between a stop and the answers

The compilation becomes an object from `compile_begin` to `compile_close`:

- the lookup table, the work list and the pending specifiers, in a workspace the caller gives
  `compile_begin` for the purpose (the discovery workspace), separate from the compile's scratch;
- the answers' bytes are borrowed: an answer's frame (and so its bytes) stays the caller's until
  `compile_close`, as the callback's text is borrowed today; nothing is copied, so the workspace
  needs no room for every source;
- the request with its sources, scripts and layouts, borrowed until `compile_close`;
- the compiler, which the compilation holds until `compile_close`: no other compile runs on it
  meanwhile (its engine and parser pool are the discovery's).

## The API (each call takes at most three parameters)

```c
/* Starts a compile; discovery's workspace and the request are borrowed until compile_close. */
ta_tinyscript_status ta_tinyscript_compile_begin(ta_tinyscript_compiler *compiler,
    const ta_tinyscript_compile_start *start, ta_tinyscript_compilation **compilation);
/* Goes on: NOTIFY with each request frame (outcome.request its id, outcome.message the frame,
 * borrowed until the next call); WAITING when every request of the round is out and some is not
 * answered; DONE with the image in result; INVALID, LIMIT or UNSUPPORTED with a diagnostic. */
ta_tinyscript_status ta_tinyscript_compile_run(ta_tinyscript_compilation *compilation,
    ta_tinyscript_compile_result *result, ta_tinyscript_outcome *outcome);
/* A [2, id, bytes] or [3, id, error] for a request in flight, borrowed until compile_close.
 * INVALID while the compile is paused on NOTIFY (run it first), for an unknown or answered id, or
 * for a malformed frame, as a realm's reply is. */
ta_tinyscript_status ta_tinyscript_compile_reply(ta_tinyscript_compilation *compilation, ta_tinyscript_bytes frame);
void ta_tinyscript_compile_close(ta_tinyscript_compilation *compilation);
```

WAITING is a status of its own, added to the protocol's state table, not EFFECT with request 0:
EFFECT means parked on one sync request. Its transitions: WAITING compile_reply → WAITING (OK, an
answer taken), compile_run → WAITING while answers are missing, and the round's next step once all
are in.

`ta_tinyscript_compile` and `ta_tinyscript_compile_with` stay for a closed world: every file is
in the request, supplied sources and other files alike (a `package.json` is given as a request
entry that is not a program source), and a name the request does not hold is missing. They drive
the same two phases without stopping.

## import() with a computed specifier (the packet's fifth step)

At run time the realm emits `[1, id, "module.load", [specifier, referrer]]` through
`requestAsync`'s path, answered with the module's source; the engine compiles it with the run-time
compiler, whose own imports go through `source.read` in the same way. Out of scope for the first
change: linked images cannot import today (d-linked-images).

## The refutation of the first draft, and what changed

The first draft stopped between modules and rolled a blocked module's scan back. A fresh agent
refuted it with evidence:

- A roll-back must restore most of `ta_program`: the arena's two ends (tables grow down from the
  top), list heads (`shifts`, `dynamic_imports`, `dependency`, `bindings`, `exports`), entries
  written in place (`wanted[]`, `namespace_*`, `plans[]`, facts set once), flags and counters, and
  `status` and `diagnostic`. Fragile against every future field. → Replaced: phase 2 is the
  unchanged compile; nothing is rolled back.
- Lookups happen outside module scans (the CommonJS check of supplied sources before the
  inventory, scripts' `import()`, namespace texts), and the code has no third answer for a blocked
  lookup: a blocked `package.json` would read as missing, and an ES module could be wrapped as
  CommonJS. → Discovery covers every entry point, and *blocked* is carried through every
  resolution function.
- Aborting a scan at its first blocked lookup costs a round per specifier (a barrel with 100
  re-exports: hundreds of rounds, quadratic parse work). → Discovery goes on past a blocked
  specifier and never parses a file twice.
- Scanning other modules while one waited changed source indices and function numbers, so images
  differed from today's. → Phase 2 sees every file at once, in today's order.
- The synchronous form, failing on any unknown name, would fail every extensionless TypeScript
  import whose target is `.js`. → It is closed-world: a name not given is missing.
- EFFECT with request 0 overloaded a status; replies during NOTIFY were allowed; the workspace and
  request lifetimes were unstated. → WAITING, the reply rule, and the lifetimes above.
- Kept: `source.read` over `module.resolve`, and nothing paid per event or per session.

## Unverified

- That a parse for imports alone is enough for discovery: an `import()` whose specifier is a
  template or a constant may need more than the specifier's node (today it is refused unless a
  string literal, so not yet).
- That every resolution function can return *blocked* without changing what it returns
  otherwise; to be shown by running every test with a resolver that blocks each name once.
