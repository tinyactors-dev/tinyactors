# ADR 0022: "ecmascript" is QuickJS; each runtime has a datamodel of its own, work packets

*Generated from `docs/adr/0022-packets.xml` by `mise run packets:overview`; edit that file, not this page.*

**Status:** accepted, updated 2026-12-03. **Progress:** 40 done, 0 doing, 0 todo of 40 packets.

Every piece of work ADR 0022 needs, as packets a session can take one at a time. Each packet says which surfaces it changes, how they work today (`now`), how they work once it lands, written as if it were built (`then`), the steps, and the checks that say it is done. The decisions are the ADR's, numbered as in the proposal it adopts.

Seven phases: core's QuickJS sessions (A), modules in the image (B), the Node and browser packages (C), the Python package (D), the suite (E), the charts (F), the documentation and the published numbers (G). A and B are core's and come first; C and D can run side by side once B has landed; E follows C and D; F and G last. Questions the packets raised, and the work the ADR makes possible but does not decide (the proposal's "Opportunities"), close the file.

## Rules for every packet

- **r-refute:** Before a packet is built, its design claims are checked with the `reasoned-analysis` skill and refuted by a fresh agent (root `AGENTS.md`, "Design claims are checked"); what the refutation changes is written back into the packet's `then` before code.
- **r-commits:** A packet lands as one or more commits on `main`, each passing `mise run test` in the projects its `reruns` names and `mise run check-acronyms` at the root. The commit's type and scope are the packet's `commit`; a breaking packet's body says what a caller does, which the release's Upgrading text is written from.
- **r-in-place:** APIs change in place and every caller moves in the same change (root `AGENTS.md`, "Before 1.0"). What a packet leaves unused it deletes.
- **r-full:** A packet that changes a per-actor cost, the memory layout, hibernation, migration or snapshots states in its commit message that `mise run test:full` passed.
- **r-parity:** The Node and Python packets keep parity: a name or shape one binding gets, the other gets the same way, or the packet names the difference and why (root `AGENTS.md`, "When rules pull apart").
- **r-docs:** Evergreen documentation a packet changes describes the new behaviour directly, with no ADR number in it (root `AGENTS.md`, "Current-state documentation").

## Order

```mermaid
flowchart LR
  subgraph pa["A. QuickJS sessions in one context (core)"]
    a1_vendor["a1-vendor"]:::done
    a2_globals["a2-globals"]:::done
    a3_state["a3-state"]:::done
    a4_shared["a4-shared"]:::done
    a5_lazy["a5-lazy"]:::done
    a6_prose["a6-prose"]:::done
  end
  subgraph pb["B. Portable modules in the image (core and the command line)"]
    b1_image["b1-image"]:::done
    b2_compiler["b2-compiler"]:::done
    b3_load["b3-load"]:::done
    b4_module_state["b4-module-state"]:::done
    b5_attach_message["b5-attach-message"]:::done
    b6_cli["b6-cli"]:::done
  end
  subgraph pc["C. @tinyactors/node and @tinyactors/wasm"]
    c1_datamodels["c1-datamodels"]:::done
    c2_rename["c2-rename"]:::done
    c3_scripts["c3-scripts"]:::done
    c4_modules["c4-modules"]:::done
    c5_modules_quickjs["c5-modules-quickjs"]:::done
    c6_wasm["c6-wasm"]:::done
    c7_gates["c7-gates"]:::done
    c8_docs["c8-docs"]:::done
    c9_no_syntax_check["c9-no-syntax-check"]:::done
  end
  subgraph pd["D. tinyactors (Python)"]
    d1_datamodels["d1-datamodels"]:::done
    d2_scripts["d2-scripts"]:::done
    d3_modules["d3-modules"]:::done
    d4_mjs_refusal["d4-mjs-refusal"]:::done
    d5_quickjs["d5-quickjs"]:::done
    d6_examples_docs["d6-examples-docs"]:::done
  end
  subgraph pe["E. The suite"]
    e1_driver["e1-driver"]:::done
    e2_w3c["e2-w3c"]:::done
    e3_scenarios["e3-scenarios"]:::done
  end
  subgraph pf["F. The charts"]
    f1_elevator["f1-elevator"]:::done
    f2_napi_examples["f2-napi-examples"]:::done
    f3_website["f3-website"]:::done
    f4_corpo["f4-corpo"]:::done
    f5_support["f5-support"]:::done
  end
  subgraph pg["G. Words, numbers, records and the release"]
    g1_glossary["g1-glossary"]:::done
    g2_website_guides["g2-website-guides"]:::done
    g3_numbers["g3-numbers"]:::done
    g4_records["g4-records"]:::done
    g5_release["g5-release"]:::done
  end
  a1_vendor --> a2_globals
  a2_globals --> a3_state
  a2_globals --> a4_shared
  a2_globals --> a5_lazy
  a3_state --> a6_prose
  a4_shared --> a6_prose
  a5_lazy --> a6_prose
  a6_prose --> b1_image
  b1_image --> b2_compiler
  b2_compiler --> b3_load
  b3_load --> b4_module_state
  b1_image --> b5_attach_message
  b3_load --> b6_cli
  b5_attach_message --> b6_cli
  a5_lazy --> c1_datamodels
  b5_attach_message --> c1_datamodels
  c1_datamodels --> c2_rename
  c2_rename --> c3_scripts
  c3_scripts --> c4_modules
  c4_modules --> c5_modules_quickjs
  b3_load --> c5_modules_quickjs
  c5_modules_quickjs --> c6_wasm
  c6_wasm --> c7_gates
  c7_gates --> c8_docs
  c2_rename --> c9_no_syntax_check
  a5_lazy --> d1_datamodels
  b5_attach_message --> d1_datamodels
  d1_datamodels --> d2_scripts
  d2_scripts --> d3_modules
  d3_modules --> d4_mjs_refusal
  b3_load --> d4_mjs_refusal
  d4_mjs_refusal --> d5_quickjs
  c5_modules_quickjs --> d5_quickjs
  d5_quickjs --> d6_examples_docs
  a4_shared --> e1_driver
  e1_driver --> e2_w3c
  e2_w3c --> e3_scenarios
  b3_load --> e3_scenarios
  c8_docs --> f1_elevator
  f1_elevator --> f2_napi_examples
  f2_napi_examples --> f3_website
  g5_release --> f3_website
  c7_gates --> f4_corpo
  g5_release --> f5_support
  b1_image --> g1_glossary
  c2_rename --> g1_glossary
  g5_release --> g2_website_guides
  c8_docs --> g3_numbers
  d6_examples_docs --> g3_numbers
  a1_vendor --> g4_records
  c8_docs --> g5_release
  d6_examples_docs --> g5_release
  e3_scenarios --> g5_release
  classDef done fill:#d4edda
  classDef doing fill:#fff3cd
```

## A. QuickJS sessions in one context (core)

A portable chart's session costs about 240 B of QuickJS instead of a context, so moving every `"ecmascript"` chart onto QuickJS keeps the promise of millions of actors.

| Packet | Status | Title | Commit | After |
| --- | --- | --- | --- | --- |
| a1-vendor | ☑ done (9c13c47a) | The vendoring task applies quickjs.patch | `build(core)` |  |
| a2-globals | ☑ done (59630239) | A session is a global object of the shared context | `perf(core)` | a1-vendor |
| a3-state | ☑ done (59630239) | Blobs, migrations and snapshots write a session global | `refactor(core)!` | a2-globals |
| a4-shared | ☑ done (94d29f0f) | REALM_AUTO becomes REALM_SHARED, and --realm shared | `refactor(core)!` | a2-globals |
| a5-lazy | ☑ done (1763f956) | QuickJS's runtime is made at the first chart attached | `perf(core)` | a2-globals |
| a6-prose | ☑ done (42544734) | The datamodel's documentation describes session globals | `docs(core)` | a3-state a4-shared a5-lazy |

**Gate:** The W3C suite on QuickJS in both realms; `mise run test:full`; the tests of core, napi and cpython; about 240 B a session for `policy.js`.

## B. Portable modules in the image (core and the command line)

A portable chart declares `.mjs` modules that travel in its image, so a Python host, a page and the command line run the same chart with the same code.

| Packet | Status | Title | Commit | After |
| --- | --- | --- | --- | --- |
| b1-image | ☑ done (7145f7a8) | Image version 2: the module table and TA_EXPRESSION_MODULE | `feat(core)` | a6-prose |
| b2-compiler | ☑ done (7145f7a8) | The compiler stores a chart-level .mjs src in the module table | `feat(core)` | b1-image |
| b3-load | ☑ done (7eff6cf0) | QuickJS compiles a chart's modules from the image at chart_attach | `feat(core)` | b2-compiler |
| b4-module-state | ☑ done (6c9ebad4) | Module state is never stored; a restore evaluates modules again | `test(core)` | b3-load |
| b5-attach-message | ☑ done (317a5b99) | A chart whose datamodel the host lacks is refused by name | `refactor(core)!` | b1-image |
| b6-cli | ☑ done (203b7cb9) | The command line: check attaches, inspect shows modules, run refuses runtime charts by name | `feat(core)` | b3-load b5-attach-message |

**Gate:** An image with modules compiled by `tinyactors compile` runs the same on the command line and in core's tests; the version-1 fixture still runs; core's, napi's and cpython's tests pass.

## C. @tinyactors/node and @tinyactors/wasm

A Node, Bun or browser host registers `"ecmascript"` (QuickJS) and the runtime's `"node"`/`"browser"` datamodel side by side; scripts in a runtime chart are function bodies; logic comes from host modules.

| Packet | Status | Title | Commit | After |
| --- | --- | --- | --- | --- |
| c1-datamodels | ☑ done (da5b0007) | HostOptions.datamodels replaces datamodel and quickjs | `refactor(napi)!` | a5-lazy b5-attach-message |
| c2-rename | ☑ done (da5b0007) | The native datamodel is "node" | `refactor(napi)!` | c1-datamodels |
| c3-scripts | ☑ done (6b947f36) | A script in a "node" chart is a function body; the analysis goes | `refactor(napi)!` | c2-rename |
| c4-modules | ☑ done (92afc3b6) | Host modules in the "node" datamodel | `feat(napi)` | c3-scripts |
| c5-modules-quickjs | ☑ done (d5977b17) | Portable modules in Node, and their refusal by "node" | `feat(napi)` | c4-modules b3-load |
| c6-wasm | ☑ done (207ef82c) | @tinyactors/wasm: "browser" and "node", datamodels and modules | `refactor(napi)!` | c5-modules-quickjs |
| c7-gates | ☑ done (ed5990c4) | The conform adapter and the gates on "ecmascript" and "node" | `test(napi)` | c6-wasm |
| c8-docs | ☑ done (276ef717) | The README, the guides and AGENTS.md describe two kinds of chart | `docs(napi)` | c7-gates |
| c9-no-syntax-check | ☑ done (4054b154) | The compile call's syntax check goes | `refactor(napi)!` | c2-rename |

**Gate:** `mise run test` in tinyactors-napi under node and bun, `mise run conform`, `mise run pack` with its smoke tests, and `mise run test --full` once.

## D. tinyactors (Python)

Python's charts follow the same principle: `"python"` scripts are statements, logic is host modules with the session as first parameter, QuickJS's limits are settable.

| Packet | Status | Title | Commit | After |
| --- | --- | --- | --- | --- |
| d1-datamodels | ☑ done (6bc67737) | Host(..., datamodels=) with QuickJS's limits | `refactor(cpython)!` | a5-lazy b5-attach-message |
| d2-scripts | ☑ done (96b6f456) | A "python" script is a function body; def is refused; .py is rewritten at attach | `refactor(cpython)!` | d1-datamodels |
| d3-modules | ☑ done (0ea15741) | Host modules in the "python" datamodel | `feat(cpython)` | d2-scripts |
| d4-mjs-refusal | ☑ done (b11c8cc0) | The "python" datamodel refuses a .mjs declaration | `feat(cpython)` | d3-modules b3-load |
| d5-quickjs | ☑ done (e07a2f1b) | Portable charts with modules run the same in Python | `test(cpython)` | d4-mjs-refusal c5-modules-quickjs |
| d6-examples-docs | ☑ done (8a4754e9) | Python's examples, README, AGENTS.md and API map | `docs(cpython)` | d5-quickjs |

**Gate:** `mise run test` in tinyactors-cpython and tinyactors-napi (remote-python); `mise run conform`; `mise run wheel` and its smoke tests.

## E. The suite

The driver names the datamodels as the charts do, the W3C suite runs once on QuickJS, and scenarios cover portable modules.

| Packet | Status | Title | Commit | After |
| --- | --- | --- | --- | --- |
| e1-driver | ☑ done (8a8495d5) | The driver's datamodel and realm names | `refactor(test)!` | a4-shared |
| e2-w3c | ☑ done (cc1abea1) | The W3C suite runs on QuickJS only | `test(test)` | e1-driver |
| e3-scenarios | ☑ done (ed5990c4) | Scenarios for portable modules | `test(test)` | e2-w3c b3-load |

**Gate:** Every implementation passes the suite with the new names.

## F. The charts

Every chart in the repository states which kind it is: portable, running on QuickJS, or the runtime's, with its logic in host modules.

| Packet | Status | Title | Commit | After |
| --- | --- | --- | --- | --- |
| f1-elevator | ☑ done (bfa06c52) | elevator-control moves to "node" with modules (first) | `refactor(napi)` | c8-docs |
| f2-napi-examples | ☑ done (bfc56c54) | The other Node examples, one commit each | `refactor(napi)` | f1-elevator |
| f3-website | ☑ done (084ca944e) | The website's example charts and demos | `refactor(website)` | f2-napi-examples g5-release |
| f4-corpo | ☑ done (909b2253) | corpo-oauth stays portable | `refactor(experiments)` | c7-gates |
| f5-support | ☑ done (726734086) | tinyactors-support's charts and skill | `refactor(support)` | g5-release |

**Gate:** Every example, the website and the support server pass their tests on released packages.

## G. Words, numbers, records and the release

The repository says what it does, its published numbers are this design's, and the changelogs carry the Upgrading text.

| Packet | Status | Title | Commit | After |
| --- | --- | --- | --- | --- |
| g1-glossary | ☑ done (0e57f3cc) | The glossary's terms | `docs` | b1-image c2-rename |
| g2-website-guides | ☑ done (f1811ad5f) | The website's guides and pages | `docs(website)` | g5-release |
| g3-numbers | ☑ done (6c5f2a3e) | The published numbers, rerun | `docs` | c8-docs d6-examples-docs |
| g4-records | ☑ done (2e631c12) | The roadmap, the proposal's status and core's MCP catalog | `docs` | a1-vendor |
| g5-release | ☑ done (e4a09d8f) | The releases, with Upgrading text | `chore(release)` | c8-docs d6-examples-docs e3-scenarios |

**Gate:** `mise run test --force --full`, then `mise run test:full`; the releases published and approved.

## Surfaces

### tinyactors-core

| Surface | Breaking | Packets | Item | Change |
| --- | --- | --- | --- | --- |
| s-vendor | no | a1-vendor | `third_party/quickjs-ng`, `mise run vendor-quickjs`, `tinyactors-core/AGENTS.md`'s rule for `third_party/` | The release plus `docs/research/quickjs-session-globals/quickjs.patch`, applied by the task; "never edit" becomes "never edit by hand". |
| s-realm | yes | a4-shared | `ta_datamodel_ecmascript_config.realm`, `TA_DATAMODEL_ECMASCRIPT_REALM_AUTO`, `_ISOLATED` (`include/tinyactors/datamodel_ecmascript.h:129-130`, `include/tinyactors_datamodel_ecmascript.api.json`) | `AUTO` becomes `SHARED` (decision 17): every session is a global object of its own in the host's one context. `ISOLATED` stays. |
| s-session-globals | no | a2-globals | QuickJS's session realm (`instance_realm`, `analyze_script`, `src/datamodel_ecmascript/datamodel_ecmascript.c:1129-1555`) | One context per host; a session is a global object swapped in around every entry; a chart's script runs once on the chart's object, the sessions' prototype; the declaration analysis goes. |
| s-ecma-state | format | a3-state, b4-module-state | QuickJS's blob, migration export and `ta_datamodel_ecmascript_snapshot`, `_restore` | A session is written as its global's own properties and its `let`/`const` record; module state is never written. |
| s-lazy-runtime | no | a5-lazy | `ta_datamodel_ecmascript_new` (`datamodel_ecmascript.c:3642-3659`) | The runtime and its auxiliary context are made at the first `chart_attach` (decision 19). |
| s-ecma-prose | no | a6-prose | The header's prose (`datamodel_ecmascript.h:1-60`), `docs/durability.md`, `docs/architecture.md`, `docs/layout.md` | Rewritten for session globals and modules. |
| s-image | format | b1-image | The image: `TA_IMAGE_VERSION` (`src/image/records.h:21`), a module table and its reader (`ta_image_module`, named with the code), `TA_EXPRESSION_MODULE` (`include/tinyactors/image.h`) | Version 2 holds the module table; a chart declares modules; version 1 is read as version 2 with an empty table (decision 16). |
| s-compiler | no | b2-compiler | `ta_compile_charts`, `ta_compile_system` (`src/compile/scxml.c:804-816`) | A chart-level `<script src>` ending in `.mjs` is stored once in the module table and declared by the chart; the refusals of decision 14's table. |
| s-ecma-modules | no | b3-load | QuickJS's `chart_attach` and its module loader (`JS_SetModuleLoaderFunc2`) | Each declared text compiled as a module under a name unique to the image; imports found in the image's table; the namespace read-only on the chart's object. |
| s-attach-refusal | yes | b5-attach-message | `ta_host_add_image`, `ta_host_create` and `ta_host_restore` refusing a chart whose datamodel the host lacks (`src/system/system.c:244-247`, `TA_ERROR_UNSUPPORTED` with no message) | `ta_host_add_image` takes a struct with an optional error buffer; the refusal names the chart and the datamodel (decision 15; q-attach-message). |

### the command line (tinyactors)

| Surface | Breaking | Packets | Item | Change |
| --- | --- | --- | --- | --- |
| s-cli-realm | yes | a4-shared | `--realm auto\|isolated` (`tools/tinyactors/program.c:131-155`, `docs/cli.md:718-733`) | `--realm shared\|isolated`. |
| s-cli-check | no | b6-cli | `compile`, `check` | A portable chart's `.mjs` files go into the image; `check` attaches the image to report a missing import or a module's syntax error. |
| s-cli-inspect | no | b6-cli | `inspect`, `disassemble` | Show the module table and each chart's declarations. |
| s-cli-run | behaviour | b6-cli | `run`, `serve`, `snapshot`, the inspector, the website's simulations | Register QuickJS only, as today; they run portable charts with modules and refuse a `"node"` chart at attach, naming it. |
| s-mcp-core | no | g4-records | `tinyactors-core/mcp/tools.json` and its README | Descriptions that name the native datamodel or the `datamodel` option follow the new names. |

### @tinyactors/node

| Surface | Breaking | Packets | Item | Change |
| --- | --- | --- | --- | --- |
| s-node-datamodels | yes | c1-datamodels | `HostOptions.datamodel`, `HostOptions.quickjs` (`index.d.ts:486-491`), `QuickJSOptions` | Replaced by `HostOptions.datamodels`, `{ecmascript: {...}}` when absent; `QuickJSOptions` gains `realm`. |
| s-node-name | yes | c2-rename | The native datamodel's name, `"ecmascript"` | `"node"`; `"ecmascript"` is always QuickJS. |
| s-node-scripts | behaviour | c3-scripts | A script's meaning in the native datamodel: helpers, `var`s as session variables, `let`/`const`/`class` refused (`src/datamodel/realm.js:222-330`, `src/datamodel/datamodel.c:182-230`, `src/datamodel/expressions.c:88-118`) | Every script is a strict function body inside `with (scope)`; nothing is analysed. |
| s-node-modules | no | c4-modules, c5-modules-quickjs | `HostOptions.modules` | New: host modules, the session as `this` through a revocable view. |
| s-node-restore | yes | c1-datamodels, c2-rename | `Host.restore(snapshot, charts, options)`, `Snapshot.datamodel` and the packed state (`index.d.ts:1553-1559`) | `datamodels` must hold every datamodel the snapshot's charts use; the state is `{"quickjs": ..., "node": ...}`. |
| s-node-blobs | yes | c3-scripts | A blob or snapshot of the native datamodel holding a script's `var` | Refused with `TA_ERROR_INVALID` naming the variable (decision 13). |
| s-node-heap | behaviour | c1-datamodels | `host.quickjsHeapBytes`, `quickjsHeapBlocks` | Defined on every open host (0 until a portable chart attaches). |
| s-node-compile | yes | c3-scripts, c5-modules-quickjs, c9-no-syntax-check | `compileCharts`, `compileDir`, `{warningsAsErrors}` (`src/compile.c:186-284`, `wasm/lib/compile.mjs:275`) | The declaration warnings and the syntax check go (q-syntax-check): a compile call reports what core's compiler reports, as in Python and on the command line; a `.mjs` `src` is stored in the image. |
| s-node-maps | no | c1-datamodels | `docs/api-map.md`, `tools/parity.mjs`, `index.d.ts`, `test/types` | `modules` and `datamodels` in; `datamodel` and `quickjs` out. |
| s-node-rules | no | c3-scripts, c4-modules, c8-docs | `tinyactors-napi/AGENTS.md`: "The native "ecmascript" datamodel", its rule tests, "What not to build"'s native default | Rewritten for `"node"` and modules. |
| s-node-docs | no | c8-docs | `README.md`, `docs/guide/` (`quickjs.md`, `charts.md`, `capacity.md`, `hibernation.md`, `migration.md`, `snapshots.md`, `services.md`) | Portable and runtime charts, modules, the sandbox boundary, rerun numbers. |
| s-node-gates | no | c7-gates | `tools/stress.mjs`, `migration.mjs`, `snapshot.mjs`, `services.mjs`, `scale.mjs`, the conform task and `conform.mjs` | Run on `"ecmascript"` and `"node"`. |
| s-mcp-node | no | c1-datamodels | `tinyactors-napi/mcp/index.mjs:227` | Copies get `datamodels` and `modules` instead of `datamodel` and `quickjs`. |

### @tinyactors/wasm

| Surface | Breaking | Packets | Item | Change |
| --- | --- | --- | --- | --- |
| s-wasm | yes | c6-wasm, c9-no-syntax-check | `wasm/lib/` (`datamodel.mjs`, `compile.mjs`, `realms.mjs`, `host.mjs`), `wasm/README.md`, `docs/browser.md` | The runtime datamodel registered as `"browser"` and `"node"` (decision 10); `datamodels`, `modules`; under a policy without `'unsafe-eval'` only portable charts run. |

### tinyactors (Python)

| Surface | Breaking | Packets | Item | Change |
| --- | --- | --- | --- | --- |
| s-py-datamodels | yes | d1-datamodels | `Host(..., datamodels=)`; today every host registers `"python"` and QuickJS with defaults (`src/host.c:756-759`) | New option, `{"ecmascript": {}}` when absent, with QuickJS's limits (decisions 15, 18). |
| s-py-modules | no | d3-modules, d4-mjs-refusal | `Host(..., modules=)` | New: host modules, the session as the first parameter (decision 9). |
| s-py-scripts | yes | d2-scripts | `def` in a `"python"` script; a `.py` `src` rewritten in the resolver (`src/compile.c:105-120`); script-bound names as session variables (`src/datamodel/support.py`) | `def` refused; a `.py` file is statements rewritten at `chart_attach`; a script's own names are local to its run. |
| s-py-blobs | yes | d2-scripts | A blob or snapshot of the `"python"` datamodel holding a script-bound name | Refused with `TA_ERROR_INVALID` naming the variable (decision 13). |
| s-py-docs | no | d6-examples-docs | `README.md` ("Charts in Python", "Limits", "Memory", "Performance"), `docs/api-map.md`, `docs/guide/missing-actors.md`, `src/docs.h`, `tinyactors-cpython/AGENTS.md` | Modules, the sandbox boundary, the rerun numbers, a docstring per new item. |
| s-py-examples | no | d6-examples-docs | `examples/chat`, `examples/chat-tutorial`, `examples/memory` | Their `.py` chart files become modules. |
| s-py-conform | no | d5-quickjs | `conform/` and the conform task | Datamodel names follow the charts'; the W3C suite on QuickJS only. |

### tinyactors-test and ta-conform

| Surface | Breaking | Packets | Item | Change |
| --- | --- | --- | --- | --- |
| s-driver | yes | e1-driver | `tinyactors-test/docs/driver.md:55-82`: `datamodel` (`"quickjs"`, `"native"`) and `realm` (`"auto"`) of `scenario.run`, `w3c.run`, `host.create` | The runtime's name in place of `"native"`; `"shared"` in place of `"auto"`. |
| s-w3c | no | e2-w3c | The W3C suite's runs and `suites/w3c/skip-python.txt` | Runs on QuickJS only, in every binding. |
| s-ta-conform | no | a4-shared | `tinyactors-core/tools/conform/datamodel.c` | `realm` as above. |
| s-scenarios | no | e3-scenarios | Scenarios for modules | New: a module in the image, its imports, its state across sessions, a `.mjs` refused by a runtime's datamodel. |

### charts and their projects

| Surface | Breaking | Packets | Item | Change |
| --- | --- | --- | --- | --- |
| s-charts-napi | no | f1-elevator, f2-napi-examples | The `"ecmascript"` charts of `tinyactors-napi/examples` (61 files in 13 examples) | Each stays portable or moves to `"node"` with its logic in a module. |
| s-charts-website | no | f3-website | `website/examples`, `website/demos` and the charts its guides show | As above. |
| s-charts-corpo | no | f4-corpo | `experiments/corpo-oauth` (88 charts, `policy.js`) | Stays portable; host options follow. |
| s-charts-support | no | f5-support | `tinyactors-support`: `charts/`, `lib/charts.mjs`, the skill `using-tinyactors` | Charts and guidance follow; `references/choices.md`' "native or quickjs" goes. |

### the repository's words and numbers

| Surface | Breaking | Packets | Item | Change |
| --- | --- | --- | --- | --- |
| s-glossary | no | g1-glossary | `GLOSSARY.md` | "Datamodel" rewritten; new terms: portable chart, runtime datamodel, host module, module table. |
| s-website-guides | no | g2-website-guides | `website/content/guides/` (`quickjs`, `browser`, `capacity`, `hibernation`, `migration`, `snapshots`, `testing-recipes`, `workers`, `charts`), `pages/performance.xml`, `docs-node.xml`, `docs-python.xml`, the CLI pages | The new datamodels, modules, `--realm shared`, the rerun numbers. |
| s-numbers | no | g3-numbers | The published memory and time tables (root `AGENTS.md`, "Published numbers") | Rerun: both datamodels' cost per session changes. |
| s-records | no | g4-records, g5-release | The proposal's status, `docs/proposals/README.md`, the root `ROADMAP.md` | The proposal Adopted with links; the phases in the roadmap when the work starts. |

## Questions

- **q-attach-message** (decided; blocks b5-attach-message b3-load): Decision 15 wants the attach refusal to name the chart and the datamodel, and decision 14's module refusals name files, but `ta_host_add_image(h, image, &segment)` has no error output and `chart_attach` returns a status only. Where does the text go?
  1. *(recommended)* Decided (the maintainer, 2026-12-03). Change `ta_host_add_image` in place to take a struct with an optional `ta_buffer *error`, as `ta_host_create`'s environment has (`environment->error`), and give `chart_attach` a way to write a message (the datamodel environment's error buffer). Costs: a breaking change of one host call and its callers, and the vtable entry's contract.
  2. Keep the status; each binding and the command line build the message by reading the image's chart datamodels (`ta_image_chart_datamodel`) after a refusal. Costs: the same text written in three places; module refusals (a missing import) cannot be named this way.
- **q-syntax-check** (decided; blocks c9-no-syntax-check): Why check syntax at compile time at all, when whatever is done must work in every binding, the wasm package and the command line (the maintainer, 2026-12-03)? The proposal's surface table has Node's compile call parse an `"ecmascript"` chart's expressions "with QuickJS". Today it parses them with V8 (`new vm.Script`); nothing in core offers a syntax check of a chart without running it. Opportunity 7 proposes one in core, undecided.
  0. *(recommended)* Decided (the maintainer, 2026-12-03: "Drop it"). Drop the check: a compile call reports what core's compiler reports, the same in every binding and on the command line; a bad expression is its evaluation's `error.execution`, as SCXML says; a portable module's syntax error still refuses the attach everywhere (packet b3). Opportunity 7 can add a check in core later without undoing this. Packet c9.
  1. Keep V8's check for `"ecmascript"` charts in this ADR's packets (they are ECMAScript either way), the engine's own for `"node"`; take opportunity 7 as its own packet later, which then removes V8's check.
  2. Build opportunity 7 now (a core entry that compiles every expression, script and module of a portable chart with QuickJS, running nothing) and make both bindings' compile calls use it. Costs: a new core call and its row in `boundary.md`, before phase C.
- **q-realm-enum** (decided; blocks a4-shared): The realm constants are `#define`s, which `writing-c` forbids; packet a4 renames them anyway. Does the rename also make them an enum (the field stays `uint32_t`)?
  1. *(recommended)* Decided (the maintainer, 2026-12-03: "no #defines"). Yes, in the same breaking change: the rename already breaks every caller.
  2. No: rename only; the enum is a separate cleanup.

## Candidates

| Candidate | Opportunity | Title | Needs | Serves |
| --- | --- | --- | --- | --- |
| o1-cbor-blobs | 1 | One encoding for stored values: CBOR, not JS_WriteObject | a3-state | The operator and the inspector. |
| o2-portable-snapshots | 2 | Portable snapshots | c2-rename d1-datamodels | The operator, who opens a production snapshot on the command line. |
| o3-portable-blobs | 3 | Portable blobs | o2-portable-snapshots | The operator moving actors between bindings. |
| o4-inspector-restores | 4 | The snapshot inspector shows portable actors' variables | o1-cbor-blobs o2-portable-snapshots | The operator. |
| o5-eval | 5 | tinyactors eval in an actor, read-only | o4-inspector-restores | The operator debugging production state. |
| o6-bytecode-view | 6 | Source and bytecode in inspect and disassemble | b6-cli | The application developer and the capacity planner. |
| o7-engine-check | 7 | check and lint use the engine's parser | b3-load | The application developer and agents. |
| o8-deterministic | 8 | Deterministic portable charts | c1-datamodels d1-datamodels | The application developer's tests; replay. |
| o9-one-value-path | 9 | One value path into a portable chart | c2-rename | The maintainers. |
| o10-w3c-once | 10 | The W3C suite runs once, in core | e2-w3c | The maintainers. |
| o11-allocator | 11 | QuickJS allocates through the host's allocator | a5-lazy | The capacity planner: one figure per host. |
| o12-aot-bytecode | 12 | Bytecode ahead of time, as a cache | b1-image | Hosts attaching large charts. |
| o13-cost-per-expression | 13 | Cost per expression | a2-globals | The application developer and the capacity planner. |
| o14-mcp-check | 14 | The MCP tools and tinyactors-support check charts with the engine | o7-engine-check o2-portable-snapshots | Agents. |
| o15-model-checker | 15 | The model checker runs portable charts with QuickJS | o1-cbor-blobs o8-deterministic | The application developer. |
| o16-replay | 16 | A recorded run replays anywhere | o2-portable-snapshots o8-deterministic | The operator reproducing a production fault on a laptop. |

## Out of scope

- A `"cloudflare"` datamodel (decision 7). Its constraint (no `eval` or `new Function` after a Worker starts) is checked in review of packets c4 and c6: nothing they build may need code generation from inside a module call.
- Run-time fetching (`TA_EFFECT_REQUEST`).
- A chart builder.
- `ta:type="module"` for inline modules or `.js` module files.
- `scxmljs`, which is its own interpreter with its own two data models and is not changed.
