# The guest library lowered ahead of time (p2-library-ahead): design note

Status: step 0 (measurement) done; the linker is not written. From the orders.js audit
(docs/audits/orders-a5e9ad93.xml, S3 and f-library-source).

## Whom it serves, who pays

- **Serves first:** the once profile (compile, prepare, run once) and every run-time compile: eval,
  new Function, dynamic import, and the library image of d-linked-images.
- **Pays:** the build (a generator step), the compiler's size (the prebuilt bodies as data) and a
  link per compile that grows with the bodies a program reaches. Nothing per instance or session
  (d-ahead-of-time).
- **Out of scope:** the IR-generated drivers (descriptor, own value, iterable, coercion, dispatch,
  construct), which are built from C IR builders and never parsed.

## Step 0: where a compile's instructions go (measured 2026-12-05)

Callgrind of `tinyscript compile bench/profiles/orders.js` (9 KB) on this commit's parent, with a
temporary split of `ta_tree_function` by library and program source (not landed):

| part | instructions |
|---|---|
| whole compile | 318.3 M |
| parsing in `ta_tree_hold` (11 parses of a source for lowering) | 143.6 M |
| parsing in `ta_scan` (each source once, for the inventory) | 102.6 M |
| lowering library code (`ta_tree_function` of library sources) | 114.7 M |
| of which the promise drivers' definitions | about 17 M |
| of which the drivers' closures' generic entries (`ta_build_dispatch`) | about 98 M |
| lowering program code | 42.7 M |
| the promise drivers' inventory (`ta_link_promise`) | 70.6 M |
| the visitors (`ta_build_visitors`) | 17.3 M |
| `ta_collect_positions` | 33.5 M |

The lowering rows include the parses they cause. What the numbers say:

1. **Parsing is most of the compile.** About 246 M of 318 M is the parser, at roughly 1,300
   instructions per source byte.
   - `ta_tree_hold` keeps one tree at a time, and lowering alternates sources (program functions,
     driver functions, generic entries in table order), so a source is parsed again each time
     lowering comes back to it: 11 parses for a handful of sources.
   - Lowering functions grouped by source, or keeping the scan's trees, removes most of the 143.6 M
     with no change to the output. This is independent of prebuilding, and cheaper.
2. **The promise drivers are most of the library cost:** 70.6 M of inventory, about 17 M of
   definitions and about 98 M of generic entries for their 45 arrows. The perf session's S1
   (p2-async-memory) moves promises and async generators into C, which removes all of it.
3. **After S1, the library left to prebuild is the visitors:** 17.3 M of orders.js's compile.
   That remainder, mostly the visitors and the generic entries of what stays in guest code, is what
   this packet designs for.
4. **A new Function no longer costs 20 M.** `new Function("a", "b", "return a * b + 1;")` compiles
   in 1.19 M (`ta_compile_linked`), because a small body reaches no library. The audit's 20 M was
   measured on bodies that reach library code: the compile of the library image itself, which links
   the visitors. Prebuilding the visitors serves that case.

## Form: emitted functions with relocations

Each body is lowered at build time to what a `ta_function` holds after lowering:
- its code;
- its signature, local types and result type;
- its callable metadata;
- the program flags its lowering sets (`exception_tag`, `export_memory`, `input_memory`);
- a list of relocations.

The link copies the bytes into `program->code`, resolves each relocation, sets the flags and adds
the body's call sites to `program->calls`, which today's patching resolves. IR was rejected: every
compile would still pay representation and emission, and library bodies are lowered unspecialized
already (no inference, dynamic parameters).

Relocations, fixed width unless noted (padded LEBs decode: `ta_unsigned` takes up to 5 bytes):

| kind | resolved at link to |
|---|---|
| string | the text interned in the program's data, plus `literal_base` |
| intrinsic | the program's import slot for the intrinsic (assigned as `ta_intrinsic_call` does) |
| definition | a call site: a library body id, the dispatch, construct, species or a wide member |
| layout | the program's layout for the keys (unlinked form only) |
| table slot | `TA_FIRST_GUEST_SLOT + definition` for a library closure |
| closure metadata | the callable's source index and text range |
| lanes (variable length) | k undefined constants, k from the program's arity |
| arity local | a local index offset by `arity` (generic entries' callee and new.target) |

- **Arity.** `program->arity` reaches every generic call's padding, `dispatch_none`, and the callee
  and new.target locals. A new Function inherits its host's arity. Per-arity variants were rejected
  in review. The lanes relocation inserts bytes instead: library bodies have structured control flow
  and no positions, so an insertion shifts only later relocations and call sites, which the link
  applies in order.
- **Two forms.** Under `program->linked` (the library image, every run-time compile), closures lower
  through `TA_INTRINSIC_CLOSURE_NEW` and object literals take no layouts. The table therefore holds
  an unlinked and a linked form of each body.
- **Library calls stay in the library.** A definition relocation names a library body id, which the
  link resolves within the set it links, in a program or in a linked image. A linked library body's
  call to its own module-level function then reaches the library's copy, not the program's
  (linked.c's `ta_linked_call`; tests/linked-async-driver.js).
- **Choices pick whole bodies.** Stub or real, wide or dynamic visitor, species: every variant is
  prebuilt, and the link picks by today's predicates.
- **The numeric reducer** is specialized per call site against the user's reducer, so it stays
  lowered per program.
- **Globals.** Library code reads the realm's globals, never the request's session variables
  (fixed separately: a session variable named TypeError changed the library's code).

## Building

- Only one translation unit includes the generated `library-code.inc`, which is not in
  `$(GENERATED)`, the set every object order-depends on.
- Stage 1 builds that unit with an empty table and links `tools/generate-library`. Run on the host,
  it lowers every body in both forms and writes the table; stage 2 rebuilds that unit.
- Cross and freestanding builds use the host's stage 1.
- The precedent is `tools/generate-parser`.

## Name, length and toString (d-transparent-compiler)

- A built-in whose guest half is a library body is a `TA_NATIVE` value. Its name and length come
  from `ta_native_methods`, and its toString is the native form; none of this reads the body.
- Library functions reached as values through the library image keep the metadata
  `ta_describe_callable` copies today, carried in each prebuilt body (its name is a string
  relocation).
- `tinyscript:` sources keep no text (d-tostring-sources).

## Checks

- **Behaviour:** cases, transcripts, test262 and the embedding and datamodel tests, as counts. A
  byte comparison of images is not possible: string interning dedupes through an order-sensitive
  cache, so data sizes can differ.
- **Cost (callgrind against origin):**
  - orders.js's compile and the library image's compile;
  - prepare, where padded operands are decoded;
  - the interpreter workloads (d-executor-cost).

## The refutation (a fresh agent's review of the first draft)

Fatal in the draft:
- It scoped `ta_build_dispatch` out and claimed a compile of at most 102 M. The dispatch is 100 M,
  nearly all of it the drivers' generic entries.
- It said the library has no closures. The promise drivers have 45 arrows, which need table slots,
  generic entries and callable metadata.

Needed changes, all taken into this note:
- arity reaches every generic call, not only callbacks, so per-arity variants fail;
- `program->linked` changes the lowering;
- library globals went through session variables;
- the flags a lowering sets must be replayed;
- the promise drivers are lowered as program modules, with positions, inference and inline leaves;
- the build cycle through `$(GENERATED)`;
- data sizes can differ;
- padding costs at prepare.

Not refuted:
- padded LEBs decode;
- block types and the exception tag need no relocation;
- calls are already patched in place;
- the choices pick whole bodies;
- natives' name, length and toString are untouched;
- nothing is added per instance.

## Order of work

1. Lower functions grouped by source, or keep the scan's trees, so no source is parsed twice for
   lowering: most of 143.6 M, no output change. Measured, then landed.
2. Wait for S1 (the promise drivers in C).
3. Prebuild what remains: the visitors and the wide lowered bodies, in two forms, with the
   relocations above.
