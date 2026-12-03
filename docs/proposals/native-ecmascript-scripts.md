# The native "ecmascript" datamodel: scripts without a quadratic analysis

**Status:** Proposed

**Touches:** tinyactors-napi (`src/datamodel/realm.js`, `src/datamodel/datamodel.c`,
`src/compile.c`, `wasm/lib/datamodel.mjs`, `wasm/lib/compile.mjs`, `wasm/lib/realms.mjs`,
the tests that `AGENTS.md` names for scripts, the README and `docs/guide/`)

## Whom it serves, who pays, what is out of scope

- **Served first:** the application developer on Node.js, Bun or a page
  whose charts carry real JavaScript, such as a chart-level
  `<script src="policy.js">` of a few thousand lines. Today such a chart
  takes seconds to compile, and seconds again for each host that attaches
  it. The second group is the maintainers, because `mise run test` pays
  the same cost.
- **What answers them today:** the `{datamodel: "quickjs"}` option. It
  attaches the same image in 0.45 s, against 31 to 33 s on the native
  datamodel (measured below). That is a workaround, not an answer:
  `"native"` is the default.
- **Who pays:**
  - Option A changes about 40 lines in `realm.js` and nothing in the API.
  - Option B changes what a script means, the warnings the compile call
    gives, and up to ten named tests. It may also add memory for each chart.
- **Out of scope:**
  - quickjs, which stays the sandbox for untrusted charts.
  - The Python binding, whose rewrite already decides declarations at
    compile time.
  - Core: no request to core.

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

## Option A (recommended): ask the engine first, keep the meaning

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

## Option B: chart scripts as global code, executable scripts local

This is the direction that "make what is free in the engine free" points
to:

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

Option B is a change of meaning, and of the compile call's output, so it
is the maintainer's to decide. It also does not need to happen for the
measured problem: option A removes that problem and changes no behaviour.

## Option C: make quickjs the default

`"native"` is the maintainer's exception ("it's what most people will
expect"). Changing it moves every application's charts into the sandbox
and makes their values cross by CBOR. That is a larger change than either
option above, and it does not address the cost at compile time, which
applies to both datamodels.

## Decisions

1. **Replace `declarations` with the engine's own declaration
   instantiation, memoized by source text** (option A).
   *Recommended.* It costs about 60 lines in `realm.js` (the fast path
   and its two fallbacks), a test that the new and old analyses agree on
   the suite's scripts, policy.js and the refutation's 33 inputs, and one
   open question for the wasm package on a page.
2. Option A, plus option B's meaning for executable scripts only
   (top-level declarations local to the run). This makes W3C 303 fail on
   the native datamodel, which then needs an entry in the binding's
   deviations; quickjs still passes.
3. Option B whole: chart-level scripts as frozen global code in a
   context for each chart. It costs 82 to 173 KB a chart on each host, or
   about 600 KB on a page, has the trade-offs in the table above, and
   changes up to ten tests.
4. Leave it, and document `{datamodel: "quickjs"}` for charts with large
   scripts.

## Refutation

A fresh agent checked this proposal against the code on 2026-12-03 and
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

## Evidence

- Spikes, run on 2026-12-03 in a cloud container (x86_64 Linux, node
  22.23, bun 1.4.1). They are in the session's scratch directory and are
  not committed; each is under 40 lines and can be reproduced from this
  text:
  - `spike3.mjs` is option A.
  - `spike4.mjs` is `realm.js`'s `declarations`, copied and timed.
  - `refute/cmp.mjs` is the refutation's comparison.
  - `spike.mjs` and `spike2.mjs` are option B: the contexts' memory, a
    sloppy against a strict `with`, and the freeze.
- Code: the paths above, read at `e361833c`.
- W3C tests: `tinyactors-test/suites/w3c/irp/{301,302,303,304,452,456}`.
