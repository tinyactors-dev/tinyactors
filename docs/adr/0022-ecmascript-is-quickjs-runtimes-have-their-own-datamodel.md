# ADR 0022: "ecmascript" is QuickJS; each runtime has a datamodel of its own

**Status:** Accepted (2026-12-03). The maintainer decided the principle and
decisions 1 to 19 in the proposal
[`ecmascript-and-runtime-datamodels.md`](../proposals/ecmascript-and-runtime-datamodels.md),
which this ADR adopts. The work has not started.
**Date:** 2026-12-03
**Work packets:** [`0022-packets.xml`](0022-packets.xml) (checked by
[`packets.xsd`](packets.xsd) and [`packets.sch`](packets.sch) with
`sxml validate`): 40 packets in seven phases, each with the
surfaces it changes, how they work today, how they work once it lands, its
steps, and the checks that say it is done.

The proposal keeps the evidence: spikes, measurements, refutations and the
alternatives discarded before the principle (options A, B, D, G and H, the
"page" design). This ADR states the decision and its consequences. The
packets file states the work.

## The principle

> If a chart declares the ECMAScript data model, then we have to have a
> compliant ECMAScript implementation. If the chart declares a runtime
> specific data model, like Python or Node, then most of the logic should
> live in host code and not actually in the chart.
>
> (the maintainer, 2026-12-03)

## Whom it serves first, and who pays

Following [docs/roles.md](../roles.md):

- **First: the application developer.** A chart that declares
  `"ecmascript"` means what SCXML says, on every binding and on the command
  line, because QuickJS runs it everywhere. A chart that declares its
  runtime (`"node"`, `"browser"`, `"python"`) keeps its state in `<data>`
  and calls the application's own functions, written and tested with the
  application's own tools.
- **Then: the capacity planner.** A QuickJS session costs about 240 B in
  place of a context (264,641 B for `policy.js`), so moving every portable
  chart to QuickJS keeps the promise of millions of actors.
- **Then: the binding author and the maintainers.** The native datamodel's
  script analysis, its warnings and its ten rule tests go. Every binding has
  the same two kinds of datamodel. The W3C suite runs on one engine.
- **Out of scope:** a `"cloudflare"` datamodel (named, built later), run-time
  fetching (`TA_EFFECT_REQUEST`), a chart builder, `ta:type="module"`.

| Who pays | What |
|---|---|
| per event | nothing new on QuickJS; a module call in a runtime datamodel pays a view and a copy of its arguments (measured in packets c4 and d3) |
| per actor | less on QuickJS (a global, not a context); the same on the runtime datamodels |
| API surface | `datamodels` and `modules` on each binding's `Host`; `datamodel` and `quickjs` removed from Node's; `REALM_AUTO` renamed `REALM_SHARED`; a reader of the image's module table |
| every binding | the same two options; a revocable view of the session per module call |
| stored data | image version 2 (version 1 still read); QuickJS's snapshot state, and runtime blobs that hold a script's variables, refused |
| charts | 61 Node example charts, 62 website charts, 88 in corpo-oauth, Python's `def`s moved to modules |

## Context

- Node's native datamodel and QuickJS both answer to
  `datamodel="ecmascript"`. To emulate SCXML's script semantics in V8, the
  native one parses every script by trial to find its top-level
  declarations: 2.88 s for `policy.js` on node, 31 to 33 s to create a host
  of corpo-oauth's image, against 0.45 s on QuickJS. 93 % of that profile is
  parsing.
- Each fix of that meaning (helpers, `var`s copied in and out, `let`
  refused) was refuted by a fresh agent or broke a W3C test or an example.
- Qt SCXML's and XState's users put state in `<data>`, and logic either in
  the chart (Qt) or in the application (XState's actors). Today's helpers
  cannot see the session, which makes Qt's sudoku pattern fail.
- A QuickJS patch of about 30 lines lets sessions be global objects of one
  context ([research note](../research/quickjs-session-globals.md)).
- QuickJS loads modules through a hook, so an image can carry a chart's
  modules and a host needs no file at run time (`modules.c` spike).

## Decisions

The numbers are the proposal's. Each is carried out by the packets named.

1. **`datamodel="ecmascript"` always runs on QuickJS**, in every binding.
   Node's `datamodel` option and its native default go. (c1, c2, e1, e2)
2. **A runtime's datamodel is named for the runtime:** `"node"` (Node.js and
   Bun), `"browser"` (`@tinyactors/wasm`), `"python"`, and later
   `"cloudflare"`. State lives in `<data>`; logic in host modules. (c2, c6)
3. **QuickJS sessions share one context**, each a global object of its own,
   a chart's declarations made once per chart. `vendor-quickjs` applies
   `quickjs.patch`; the vendored tree is "the release plus the patch",
   never edited by hand. (a1, a2, a3)
4. **Host modules.** The application gives the host its modules by name
   (`modules: {pricing}`). A chart calls `pricing.total(order)`; in Node the
   function runs with `this` a revocable view of the evaluating session,
   which reads every scope name, writes declared names only, and is revoked
   when the call returns. Values cross by copy. Modules sit on a frozen
   prototype per host, nothing per session, never hibernated. A module's
   call into its host is refused. Names that would shadow a declared name, a
   system variable, `In` or a global are refused at attach. (c4, d3)
5. **In a runtime's datamodel a `<script>` is a function body.** Its
   declarations are its own; nothing analyses a script. (c3)
6. **Python follows the same principle:** `def` is refused in a script; a
   `.py` `src` is statements, rewritten with the chart's other code at
   attach; logic moves to `modules=`. (d2, d3)
7. **`"cloudflare"` is built later**; nothing built here may depend on
   generating code after a Worker starts. (out of scope; reviewed in c4, c6)
8. **Async module functions are refused** by their tag at registration, and
   a thenable result is the evaluation's `error.execution`. (c4, d3)
9. **In Python the session is a module function's first parameter.** (d3)
10. **`@tinyactors/wasm` registers its runtime datamodel as `"browser"` and
    `"node"`.** (c6)
11. **Every chart of a host sees all of the host's modules.** (c4, d3)
12. **Values cross by copy**, measured. (c4, d3)
13. **A wake or restore refuses a blob that holds a name the chart does not
    declare** (`TA_ERROR_INVALID`, naming it). (c3, d2)
14. **A chart-level `<script src>` ending in `.mjs` declares a portable
    module**, stored once in the image's module table by a compiler that
    reads the suffix and nothing else; QuickJS compiles it at attach and
    finds its imports in the image; a runtime's datamodel refuses it. A
    module's state is shared by the image's sessions, never stored, and
    starts over at a restore. (b1, b2, b3, b4, c5, d4, e3)
15. **A host's datamodels are an option, `datamodels`**, keyed by name, each
    value that datamodel's options; absent, `ecmascript` alone. It is also
    the sandbox's boundary. A chart whose datamodel the host lacks is refused
    when its image is added, naming both. (b5, c1, d1)
16. **A version-1 image is still read**, as version 2 with no modules. (b1)
17. **`REALM_AUTO` is renamed `REALM_SHARED`**, and `--realm shared`. (a4)
18. **Python gets QuickJS's limits** through `datamodels=`. (d1)
19. **QuickJS's runtime is made at the first chart attached.** (a5)

## Consequences

- **Breaking, for callers:** Node's `datamodel` and `quickjs` options;
  `REALM_AUTO` and `--realm auto`; the driver's `"native"` and `"auto"`; a
  Node host with no `datamodels` now runs portable charts only; a Python host
  with no `datamodels` no longer registers `"python"`; `def` in Python
  scripts; Node's compile calls no longer warn of a syntax error;
  `ta_host_add_image` takes a struct. Each lands as a `!` commit whose body says what a caller does.
- **Breaking, for stored data:** QuickJS's snapshot state changes format; a
  runtime blob holding a script's variable is refused. Images keep working.
- **Behaviour an application notices:** an `"ecmascript"` chart under Node
  is sandboxed and bounded by QuickJS's limits, its values converted at the
  boundary; a long evaluation that ran before may now end in
  `error.execution`.
- **Deleted:** the native datamodel's declaration analysis
  (`declarations`, `refusal`, `advice`, `ta_napi_chart_scripts`,
  `ta_napi_script_function`, the helper prototype, the copied `var`s and
  their warnings), the Node and wasm compile calls' syntax check,
  QuickJS's `analyze_script`, Python's resolver rewrite of
  `.py` files and `skip-python.txt`.
- **Made possible, not decided:** sixteen opportunities (portable snapshots
  and blobs, CBOR blobs, an engine-backed `check`, deterministic charts,
  replay anywhere, bytecode caching, ...), listed as candidates in the
  packets file with what each needs.

## How the work runs

| Phase | Packets | Project | Gate |
|---|---|---|---|
| A. QuickJS sessions in one context | a1 to a6 | core | W3C in both realms; `test:full`; about 240 B a session |
| B. Portable modules in the image | b1 to b6 | core, the command line | an image with modules runs the same on the CLI; version 1 still runs |
| C. `@tinyactors/node` and `@tinyactors/wasm` | c1 to c9 | napi | node, bun, Chromium; conform; pack |
| D. `tinyactors` | d1 to d6 | cpython | both interpreters; conform; wheel |
| E. The suite | e1 to e3 | tinyactors-test | every implementation passes |
| F. The charts | f1 to f5 | examples, website, corpo-oauth, support | their tests on released packages |
| G. Words, numbers, records, release | g1 to g5 | all | `test --force --full`, `test:full`, releases |

C and D can run side by side once A and B have landed. Every packet's
design is refuted by a fresh agent before it is built.

The packets raised three questions (in the packets file). Two are
decided (the maintainer, 2026-12-03): `ta_host_add_image` changes in place
to take a struct with an optional error buffer, so an attach refusal names
the chart, the datamodel or the module file (`q-attach-message`, packet
b5, breaking); and the realm constants become an enum with their rename,
no `#define` (`q-realm-enum`, packet a4). The third is decided too: no
compile call checks an expression's syntax (`q-syntax-check`, packet c9,
breaking). A compile call reports what core's compiler reports, the same in
every binding, the wasm package and the command line; a bad expression is
its evaluation's `error.execution`, as SCXML says. Opportunity 7 (a check
in core with QuickJS, for portable charts) can add one later.
