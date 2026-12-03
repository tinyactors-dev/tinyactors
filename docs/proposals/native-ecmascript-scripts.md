# The native "ecmascript" datamodel: scripts as JavaScript runs them

**Status:** Proposed (the page design refuted; decision 1 recommended)

**Touches:** tinyactors-napi (`src/datamodel/realm.js`, `src/datamodel/datamodel.c`,
`src/datamodel/realms.c`, `src/compile.c`, `wasm/lib/datamodel.mjs`, `wasm/lib/compile.mjs`,
`wasm/lib/realms.mjs`, the tests that `AGENTS.md` names for scripts, the README and `docs/guide/`)

## The goal

The goal is to make the native datamodel radically simpler and to give
it the meaning a JavaScript developer already expects. Today the binding
works out what each script declares by parsing it again, and then makes
each kind of declaration mean something of its own:

- functions become helpers on a prototype for each chart;
- a `var` becomes a variable of the session, copied in and out of the
  scope around each run;
- `let`, `const` and `class` are refused;
- the compile call warns about all three.

None of this is how JavaScript behaves anywhere else, and the analysis
that supports it costs seconds for each chart (below). This proposal
removes the analysis and the meanings built on it. JavaScript decides
what a script declares, as it does on a page.

## A design that was refuted: an image is a page

*Kept as a record. A fresh agent's refutation (below, "Refutation of the
page design") showed that it breaks charts that exist; the
recommendation is now decision 1, a page's reading with today's
meaning.*

1. **An image is a page.** The chart-level `<script>`s of the charts in
   one image run once, in order, as global code, in a context the image
   owns on that host. This is what several `<script>` tags on one page
   do. Their functions, `var`s, `let`s and `class`es are globals that
   every expression of those charts sees. The engine knows them; nobody
   parses for them.
2. **Then the page's globals are frozen.** Each name the scripts added is
   made `writable: false, configurable: false`. A session that assigns to
   one gets a `TypeError` (its `error.execution`). The state of a session
   lives in `<data>` only, which is what hibernation, migration and
   snapshots carry. A chart-level `var count = 0` that a chart expected
   to count with fails loudly at its first write, not silently later.
3. **Every other script and every expression** is a strict function
   inside `with (scope)`, as expressions are now. A script's top-level
   declarations are its own for that run, as in any function. `<data>`
   is read and written through the scope, and an undeclared assignment
   throws.
4. **The compile call checks syntax only.** `advice`, its warnings and
   `{warningsAsErrors}`'s use for them go.
5. **quickjs stays the conformant, sandboxed ECMAScript datamodel,** for
   untrusted charts and for charts that need SCXML's script semantics to
   the letter (W3C 303, statements that run for each session).

What this deletes:

- `declarations`, `refusal`, `advice` and `script`'s head and tail
  (`realm.js:222-330`);
- the copying of a script's `var`s into the scope and back out;
- the chart's helper prototype in `shape`;
- `ta_napi_chart_scripts` (`datamodel.c:182-230`);
- the vars a blob, a snapshot and a migration carry beside `<data>`;
- the compile call's declaration warnings.

A host keeps one context for itself and the values it copies, plus one
context for each image whose charts have chart-level scripts.

Spike (`spike5.mjs`, node 22 and bun 1.4, 2026-12-03):

| Check | node | bun |
|---|---|---|
| W3C 302, 304: a chart-level `var Var1 = 1`, read in a condition | passes | passes |
| W3C 452: a chart-level function used as `new testobject()` | passes | passes |
| A session assigns to a chart's global | `TypeError` | `TypeError` |
| An undeclared assignment in a script | `ReferenceError` | `ReferenceError` |
| A script's top-level `var` | local to the run | local to the run |
| W3C 303: `<data Var1>`, `<assign Var1=2>`, a script's `var Var1 = 1`, then `Var1 == 1` | **fails** (stays 2) | **fails** |
| A second version of a chart in the same context | refused (`SyntaxError`) | refused (`TypeError`) |
| Heap for each page with a small script | 135 KB | 21 KB |

The last two rows are why each image gets a page of its own, rather than
the host sharing one. A new version of a chart is a new image, and it
must be able to declare the same helper names while the old version's
sessions still run.

### What it costs and who pays

- **The application developer:**
  - The meaning of a script changes. A script's top-level `var` is no
    longer a variable of the session.
  - A chart-level script's statements run once for each image, not once
    for each session.
  - `let`, `const` and `class` work.
  - Objects held in frozen globals stay mutable, so sessions can still
    share state through one. This is documented as a mistake that
    hibernation and snapshots do not carry.
- **Memory:** one context for each image with chart-level scripts, on
  each host. That is 135 KB on node and 21 KB on bun with a small
  script, and 173 KB and 82 KB with policy.js run (`spike.mjs`). On a
  page it is a hidden iframe, about 600 KB (`wasm/lib/realms.mjs`). An
  image without chart-level scripts costs nothing extra.
- **Values:** an expression of an image runs in that image's context, so
  a value crossing between two images' sessions is copied with the
  receiving context's constructors. This is the rule that already holds
  between the host's context and the application's realm. Unverified:
  how much code that adds in `rows.c` and `datamodel.mjs`.
- **Restore:** a restore runs the page's scripts again. A script that
  reads the clock or a random number at its top level gives the restored
  host other constants.
- **Conformance:** W3C 303 fails on the native datamodel, and goes into
  the binding's documented deviations. quickjs passes it. The other
  script tests (301, 302, 304, 452, 456) pass.
- **Tests:** the ten that `tinyactors-napi/AGENTS.md` names under "A
  script's top-level declarations" are rewritten for the new meaning,
  and the rule's text with them.
- **Out of scope:** quickjs; the Python binding; core.

## The problem

The native datamodel runs each `<script>` as a strict function inside
`with (scope)`, and so it must know what the script declares at its top
level: functions become the chart's helpers, a `var` becomes a variable
of the session, and `let`, `const` and `class` are refused. The kit
answers this with `declarations(source)` (`src/datamodel/realm.js:247`).
For each distinct identifier in the text, it parses the whole script up
to three times: as itself, followed by `let <name>`, and followed by
`var <name>`. For a script of n bytes with k distinct names, that is
O(n·k).

`declarations` runs in two places, and nothing caches it:

- **The compile call**, through `advice` (`realm.js:280`, called from
  `src/compile.c:282` and `wasm/lib/compile.mjs:275`). It runs for every
  `"ecmascript"` chart, whichever datamodel will run the image.
- **Every `chart_attach` of a native host**, through `script`
  (`realm.js:295`, called from `ta_napi_chart_scripts` in
  `src/datamodel/datamodel.c:198-215` and from `wasm/lib/datamodel.mjs:324`).

Measured on corpo-oauth's `policy.js` (86,516 bytes, 1,430 distinct
names, 168 top-level functions), node 22 and bun 1.4, this container:

| | node | bun |
|---|---|---|
| `declarations(policy.js)`, as `realm.js` has it | 2.88 s | 1.32 s |
| the same names from the engine's global declaration instantiation (option A) | 22.6 ms | 25.1 ms |

On the whole lab image (experiments/corpo-oauth, measured 2026-12-02):

- compiling takes 29 s;
- creating a native host and attaching the image takes 31 to 33 s each,
  against 0.45 s on quickjs;
- 93 % of the profile is in `parses`.

The lab now ships its image precompiled (`37c8561c`). The cost of each
host stays.

## How it got here

- Before `2081069a` (2026-11-19, root ROADMAP step 8.6, items 16 and 17),
  a chart whose scripts declared names got a `vm` context for each
  session. That cost about 143 KB on node and 60 KB on bun, and a session
  that declared with `let` could not hibernate.
- Item 16 removed those contexts and refused top-level declarations.
- Item 17 made a chart-level script's functions the chart's helpers.
- W3C 302, 303 and 304 declare a top-level `var`, so the implementation
  made such a `var` a variable of the session, copied into the scope and
  back out.

Each of these steps needs to know the declarations without running the
script. That is why `declarations` was introduced, and why it parses by
trial.

## Option A: keep the meaning, make the analysis fast

An engine lists a script's declarations itself when it instantiates the
script as global code, before the first statement runs. The new analysis
runs `"'use strict';throw 0;\n" + source` in a scratch global. Strict
mode is required: it stops Annex B from hoisting a function declared in a
block.

- The function and `var` names are the new own properties of the global,
  and `typeof` tells functions from vars.
- `let`, `const` and `class` are in the global lexical scope, in their
  temporal dead zone. So `typeof name` throws for them and not for an
  undeclared name, and one probe script asks about every candidate at
  once.
- A `SyntaxError` is the same `null` the analysis returns today.

A script that is valid only as a function body (a top-level `return`,
`new.target`), a binding named like a property the global already has
(`var Object`, `var undefined`, `function Map`), `let undefined` and
`let Infinity` get different answers this way (the refutation, below).
So option A is a fast path, not a replacement:

- When global instantiation refuses a script that parses as a strict
  function body, the analysis falls back to today's trial parsing.
- For the candidates that name a property the scratch global already has
  (its own or inherited: node's `vm` global inherits `Object.prototype`,
  so `var hasOwnProperty` reads as a function), the analysis asks
  today's trial parse, one name at a time. These are few: the builtins a
  script mentions.
- The results are sorted by the first position of each name in the text,
  since bun lists the global's new properties in another order after an
  HTML comment.

Spike results (`spike3.mjs`, node and bun), each the same as
`declarations` gives, before the fallbacks:

- policy.js: 168 functions, no vars, no lexicals.
- A mixed script: `e` as a function, `a` as a var, and `b`, `c` and `D`
  as lexicals, while a `let` inside a function or a block is not
  reported.
- `let Map` and `const JSON` are reported as lexicals.
- A syntax error gives `null`, and no statement runs.

The change rewrites `declarations` and keeps its results; `advice`, `script`, the warnings,
the refusals and every test stay as they are. On top of it,
`declarations` can be memoized by source text in the kit, so a process
analyses each distinct script once, however many hosts attach it.

Costs and gaps:

- **A scratch global for each analysis.** On node and bun this is a
  `vm.createContext` of about 20 ms, and most of the 22 ms above. It can
  be one context for each analysis, or a pool reused once the probe has
  read it.
- **On a page or in a Worker** (`wasm/lib/realms.mjs`), a fresh global is
  a hidden iframe, about 600 KB and 3.6 ms in Chromium. A Worker has only
  its own global, which is the application's. Unverified: whether one
  iframe for the analysis, removed after the compile call or the attach,
  is acceptable there, or whether the wasm package keeps the current
  analysis behind the memo.
- **The fallbacks keep the slow path reachable.** A large script with a
  top-level `return` is as slow as today. Unverified: whether any chart
  in the suite or the examples has one.
- **One probe script for every candidate** works because each candidate's
  `typeof` sits in its own `try` (`spike3.mjs`); only a
  `ReferenceError` counts, since a keyword such as `return` also throws
  as an expression.
- **A latent bug, found on the way:** `declarations` takes candidates
  from the text by a regular expression, so a name spelled with a
  Unicode escape (`var a\u0062 = 1`) is not found today; the engine
  finds it as `ab`.

## Option B: as the design, with one context for each chart

The first version of this proposal had a context for each chart instead
of each image:

- A **chart-level script** runs once for each chart, as real global code,
  in a context that the chart owns. The engine knows its declarations
  without analysis.
- The new names are then frozen with `Object.defineProperty(..., {value,
  writable: false, configurable: false})`. Node needs `value` passed
  explicitly, or the `vm` interceptor drops it (`spike2.mjs`).
- A **script in executable content** runs as a strict function body:
  its top-level declarations are its own for that run, and the state of
  a session lives in `<data>` only.
- Without an analysis, `advice` goes, and the compile call runs only its
  syntax check (about 1 ms on policy.js).
- quickjs stays the datamodel for untrusted charts and for full
  conformance.

Spikes on node and bun:

- W3C 302 and 304 (a chart-level `var Var1 = 1`, then a condition on it)
  pass.
- 452 (a chart-level function used as `new testobject()`) passes.
- A session's write to a frozen name throws `TypeError`.

What it costs, and what breaks:

| | Effect |
|---|---|
| W3C 303 (`<data id="Var1">`, `<assign Var1=2>`, then an onentry `var Var1 = 1`, then `Var1 == 1`) | **Fails** with a strict, local `var`. It passes only with a sloppy `with`, where an undeclared assignment then reaches the chart's global (spike: `leak = 7`). |
| W3C 301, 456 | Unchanged (a bad `src`; `Var1 += 1` on `<data>`). |
| Memory for each chart | A context for each chart: 173 KB of heap on node, 82 KB on bun, with policy.js run. A page needs an iframe for each chart, about 600 KB. Sharing one context for each host instead lets two charts' helper names collide. Unverified: caching contexts by script text. |
| A chart-level script's statements | Run once for each chart, not once for each session, as SCXML has them run now. |
| Restore and wake | The chart's script runs again at a restore, so a script that reads the clock or a random number is not deterministic. |
| Frozen names | Objects held in them stay mutable, so two sessions of a chart can still share mutable state through a helper's object. |
| Tests to change (`tinyactors-napi/AGENTS.md`, "A script's top-level declarations") | Of the ten the rule names (`datamodel.test.mjs` five, `compile.test.mjs`, `hibernation.test.mjs` two, `snapshot.test.mjs`, `migration.test.mjs`), up to ten; two look unchanged ("a function a script of executable content declares is that run's", "helpers … are their chart's alone"). Plus the README and the rule's text. |

A page for each image costs less, and it matches what one compile of
several charts is.

## Option C: make quickjs the default

`"native"` is the maintainer's exception ("it's what most people will
expect"). Changing it moves every application's charts into the sandbox
and makes their values cross by CBOR. That is a larger change than either
option above, and it does not address the cost at compile time, which
applies to both datamodels.

## Option D: a script is a function body

This is the simplest meaning there is, and the only one that needs
neither an analysis nor a context of its own:

- Every `<script>`, chart-level or in executable content, is a strict
  function run inside `with (scope)`, as an expression is. A
  chart-level script runs when each session loads, as today.
- Its declarations are its own, for that run only, as in any JavaScript
  function. Nothing the engine has to tell us; nothing analysed.
- A session's state is its `<data>`, read and written through the scope.
  An undeclared assignment throws.
- A helper that later expressions call is a `<data>` the chart-level
  script assigns: `<data id="ahead"/>` with `ahead = (car) => ...` in the
  script. `examples/elevator-control` is written this way already
  (`charts/car.scxml:65-76`).
- quickjs stays the conformant datamodel.

Spike (`spike6.mjs`, node 22 and bun 1.4, 2026-12-03):

| Check | node | bun |
|---|---|---|
| W3C 302, 304: a chart-level `var Var1 = 1`, read in a condition | **fails** (`ReferenceError`) | **fails** |
| W3C 303: `<data Var1>` at 2, a script's `var Var1 = 1` | **fails** (stays 2) | **fails** |
| W3C 452: a chart-level `function testobject`, then `new testobject()` | **fails** (`ReferenceError`) | **fails** |
| W3C 456: `Var1 += 1` on `<data>` | passes | passes |
| A helper assigned to `<data>`, called from a later expression | passes | passes |

W3C 301 (a bad `src`) is unaffected. So four of the six W3C script tests
fail on the native datamodel and go into its documented deviations;
quickjs passes them.

What it deletes, beyond what decision 1 deletes:

- `declarations` and everything it feeds: `refusal`, `advice`, `script`'s
  head and tail, `ta_napi_chart_scripts` (`datamodel.c:182-230`),
  `ta_napi_script_function` (`expressions.c:88-118`);
- the chart's helper prototype in `shape`, and the frozen prototype for
  each chart that holds it;
- the copying of a script's `var`s into the scope and back out;
- the vars that blobs, snapshots and migrations carry beside `<data>`;
- the compile call's declaration warnings. Its syntax check stays as it
  is (a strict function body, `compile.c:186,193`).

What it costs:

- **Every chart with helpers is rewritten.** A chart-level `function f`
  becomes `<data id="f"/>` and `f = function (...) {...}`, or the
  function is declared inside the expression that uses it.
- **Memory for each session.** A helper is a closure for each session,
  not one for each chart: 363 B a session with three helpers against 89
  B without, about 90 B a helper on node. Bun's figure was not measured
  reliably (its `heapUsed` before a collection). Unverified.
- **Hibernation, migration and snapshots.** A function is outside the
  value table, so a session holding helpers in `<data>` stays resident
  and cannot be hibernated, migrated or snapshotted (`tinyactors-napi/AGENTS.md`,
  "Hibernation writes the session out": "a value outside the table (a
  function ...) refuses too"). Today's chart helpers do not have this
  problem, because they live on the chart's prototype. To fix it, the
  value table would have to skip functions, or the datamodel would have
  to recreate them, and either of those brings back a mechanism of its
  own.
- **Expectations.** A JavaScript developer who writes
  `<script>function total(order) {...}</script>` and then
  `cond="total(order) > 100"` gets a `ReferenceError`. A page would
  have defined `total`, and so would quickjs and every other SCXML
  ECMAScript implementation.

The meaning becomes the smallest one possible, and the code with it. The
cost falls on the charts: every chart with helpers is rewritten, and
those helpers stop sessions from hibernating, which is the feature that
lets a host hold millions of them.

## Decisions

1. **Read a script as a page reads it, and keep what it means today**
   (recommended). This is option A without its fallbacks, because the
   reading becomes the definition:
   - The engine lists a script's declarations by instantiating it as
     strict global code in a scratch context: one parse, cached by the
     script's text.
   - A top-level `return` or `new.target` is then a syntax error at
     compile time, as it is in a `<script>` on a page. No chart in the
     suite, the examples or corpo-oauth has one.
   - A `var` named like a builtin (`var Object`) stays the script's own
     rather than the session's.
   - Statements still run for each session inside `with (scope)`, so
     `<data>`, `_sessionid` and `In()` work in a chart-level script, as
     SCXML and `examples/elevator-control` need.
   - Functions stay the chart's helpers, and a `var` stays the session's.
   - It deletes `parses`, the candidates' regular expression and the
     trial parsing, and fixes the Unicode-escape bug. The compile call
     falls from about 30 s to milliseconds on the lab image, and so does
     each native host's attach.
   - Still open: the wasm package's scratch global on a page (an
     iframe) and in a Worker.
2. The page design, after fixes for each refuted point. It loses
   per-session statements, and a `let` or `class` stays shared and
   writable, so it meets fewer expectations than today.
3. Option C: make quickjs the default.
4. Leave it, and document `{datamodel: "quickjs"}` for charts with large
   scripts.
5. Option D: a script is a function body. Its meaning is the smallest,
   and it deletes the most code. Four of the six W3C script tests become
   native deviations, every chart with helpers is rewritten, and a
   session that keeps helpers in `<data>` can no longer hibernate.

## Refutation

A fresh agent checked the first version of this proposal, whose
recommendation was option A, against the code on 2026-12-03 and
compared option A with `declarations` on 33 inputs under node and bun
(`refute/cmp.mjs`, in the same scratch directory).

- **Refuted, and revised above:** that global instantiation gives the
  same answer for every script. It differs for scripts valid only as a
  function body (`return`, `new.target`), for names the global already
  has (`var Object`, `function Map`; on node `var hasOwnProperty`), for
  `let undefined` and `let Infinity`, and on bun in order after an HTML
  comment. Option A now falls back for each.
- **Refuted, and corrected:** "nine tests" against "ten"; the rule names
  ten.
- **Confirmed:** `declarations` runs at the compile call and at every
  `chart_attach`, uncached (`src/compile.c:279-284`,
  `wasm/lib/compile.mjs:275`, `src/datamodel/datamodel.c:198-206`,
  `wasm/lib/datamodel.mjs:324`); `shape` parses a chart-level script once
  more for each chart. W3C 303 fails under option B with a strict local
  `var`, and passes under a sloppy `with`, which leaks.
- **Not re-timed by the refuter:** 2.88 s and 22.6 ms. The fallbacks add
  per-name parses only for builtin names, which the revised fast path has
  not been timed with. Unverified.

## Refutation of the page design

A second fresh agent checked the page design on 2026-12-03
(`refute2/`: `freeze.mjs`, `collide.mjs`, `mem.mjs`, `scripts.mjs`).

- **Confirmed:** only six W3C tests have a `<script>` (301, 302, 303,
  304, 452, 456), and only 303 fails. Every row of the spike's table
  reproduces.
- **Refuted, the decisive point:** chart-level scripts need the session.
  SCXML runs one when each session loads, and
  `examples/elevator-control/charts/car.scxml:65-76` and
  `dispatcher.scxml:30-36` set `<data>` from one. As global code the
  script creates a global, the scope's `undefined` hides it, and the
  example breaks. `_sessionid` and `In` are not globals
  (`realm.js:213`), so they are `ReferenceError`s.
  `test/datamodel.test.mjs:133` asserts that the statements run for each
  session.
- **Refuted:** the freeze does not hold. `let` and `class` are lexical
  bindings, not properties of the global object, so sessions reassign
  and share them. A getter freezes to `undefined`, and
  `globalThis.x = ...` still adds globals.
- **Refuted:** charts in one image collide. A later chart's
  `function fmt` replaces an earlier chart's, and two `let x` are a
  `SyntaxError`. Today each chart's helpers are its own.
- **Refuted:** in a Worker the realm is the worker's own global
  (`wasm/lib/realms.mjs:111-117`), shared by every host and version.
- **Refuted:** payloads and JSON `<content>` are made in the host's
  shared context (`datamodel.c:508`). In a scripted image,
  `_event.data instanceof Array` would be false unless every event were
  copied.
- **Refuted:** bun's 21 KB is `heapUsed` before a collection. After
  `Bun.gc(true)`, `heapSize` grows 55 KB a page and resident memory
  134 KB. Node's figure, 134 to 162 KB, holds.
- **Missing from the deletion list:** `ta_napi_script_function`
  (`expressions.c:88-118`). The compile call's syntax check
  (`compile.c:186,193`) must change from a function body to global code.
  Decision 1 needs the same change.

## Evidence

- Spikes, run on 2026-12-03 in a cloud container (x86_64 Linux, node
  22.23, bun 1.4.1). They are in the session's scratch directory and are
  not committed; each is under 40 lines and can be reproduced from this
  text:
  - `spike3.mjs` is option A.
  - `spike4.mjs` is `realm.js`'s `declarations`, copied and timed.
  - `refute/cmp.mjs` is the refutation's comparison.
  - `spike5.mjs` is the page design.
  - `spike6.mjs` is option D.
  - `spike.mjs` and `spike2.mjs` are option B: the contexts' memory, a
    sloppy against a strict `with`, and the freeze.
- Code: the paths above, read at `e361833c`.
- W3C tests: `tinyactors-test/suites/w3c/irp/{301,302,303,304,452,456}`.
