# "ecmascript" is QuickJS; each runtime has a datamodel of its own

**Status:** Adopted → [ADR 0022](../adr/0022-ecmascript-is-quickjs-runtimes-have-their-own-datamodel.md)
(2026-12-03; accepted the same day). The maintainer decided the principle and
decisions 1 to 7 below. Decisions 8 to 14 answer the open questions
that followed. Decision 4's mechanism was revised after a fresh agent's
refutation ("Refutation of decision 4"). Decision 14 was revised after a
spike of QuickJS's module loader and the maintainer's framing of the
two kinds of chart: `"ecmascript"` is the portable one, so its modules
travel in the image; a runtime's chart is bespoke, so its modules are
the host's. "What changes on the surface" lists every public item the
decisions change; its four questions are decided (decisions 16 to 19),
and "Opportunities" lists what owning the portable datamodel in core
makes possible (16 items). Decision 15's default is decided too. The work has not
started. The options
considered before the principle are kept in "Discarded alternatives".

**Touches:**

- tinyactors-core: the vendoring task, `third_party/quickjs-ng`,
  `src/datamodel_ecmascript/`, `src/compile/` and `src/image/` (the
  image's module table);
- tinyactors-napi: `src/datamodel/`, `src/compile.c`, `src/host.c`,
  `wasm/lib/`, `lib/convenience.mjs`, `index.d.ts`, the tests, the
  examples, the README, `docs/guide/` and `AGENTS.md`;
- tinyactors-cpython: `src/datamodel/`, `src/compile.c`, the tests, the
  examples, the README and `AGENTS.md`;
- tinyactors-test: `docs/driver.md` and the datamodels the suites run on;
- the charts of the website, `experiments/corpo-oauth` and
  `tinyactors-support`.

## The goal

The goal is to make the runtimes' datamodels radically simpler, and to
give each chart one clear meaning. Today the Node binding's native
datamodel and QuickJS both answer to `datamodel="ecmascript"`. The
native one then has to emulate SCXML's script semantics. To do that, it
parses every script again to find what it declares, and gives each kind
of declaration a meaning of its own ("Background"). That analysis is not
how JavaScript behaves anywhere else, and it costs seconds for each
chart.

## The principle (the maintainer, 2026-12-03)

> If a chart declares the ECMAScript data model, then we have to have a
> compliant ECMAScript implementation. If the chart declares a runtime
> specific data model, like Python or Node, then most of the logic should
> live in host code and not actually in the chart.

## Whom it serves, and who pays

- **The application developer** first. A chart that declares
  `"ecmascript"` means what SCXML says it means, on every binding, because
  QuickJS runs it. A chart that declares its runtime keeps its state in
  `<data>`. It calls the application's own functions, written in the
  application's own language and tested with the application's own tools.
- **The capacity planner:** QuickJS sessions must cost little, or
  `"ecmascript"` breaks the promise of millions of actors in a process
  (decision 3).
- **The binding author and the maintainers:** the script analysis, its
  warnings and its ten rule tests go. Every binding has the same two
  kinds of datamodel.
- **Who pays:**
  - Every chart that runs on Node's native datamodel today moves, either
    to QuickJS or to `"node"` with a module. That is 58 `"ecmascript"`
    charts in the napi examples, 62 in the website's examples and 88 in
    corpo-oauth.
  - Python's charts move their `def`s out of `<script>` into modules.
  - QuickJS's vendored tree becomes the release plus a patch of about 30
    lines.
- **Out of scope:**
  - a `"cloudflare"` datamodel, which is named here so that the mechanism
    is shown to extend, and built later (decision 7);
  - run-time fetching (`TA_EFFECT_REQUEST`);
  - a chart builder.

## Decisions

1. **`datamodel="ecmascript"` always runs on QuickJS**, in every binding.
   Node's host option `{datamodel: "native" | "quickjs"}` goes, together
   with the maintainer's exception that made native the default. A host
   registers the datamodels decision 15 names, and each chart's
   `datamodel` attribute picks one of them.
2. **A runtime's datamodel is named for the runtime:**
   - `"node"`, for Node.js and Bun, which share the API (`@tinyactors/node`);
   - `"browser"`, for `@tinyactors/wasm`, which registers the same
     datamodel as `"node"` too (decision 10);
   - `"python"`, for `tinyactors`;
   - `"cloudflare"`, later.

   In every one of them, state lives in `<data>` as values, and logic
   lives in host modules (decision 4).
3. **QuickJS sessions share one context**, each with a global object of
   its own. A chart's function declarations are made once for each chart
   ([research note](../research/quickjs-session-globals.md)). This is
   240 B a session for `policy.js` in the spike, against 264,641 B with a
   context for each session today. **`mise run vendor-quickjs` applies
   [`quickjs.patch`](../../tinyactors-core/third_party/quickjs.patch)**
   after it unpacks the pinned release. The vendored tree is then "the
   release plus this patch", and the task reproduces it. The rule in
   `tinyactors-core/AGENTS.md` changes from "never edit" to "never edit by
   hand". The patch is not sent upstream.
4. **Host modules.** The application gives the host its modules by name:
   `new Host(charts, {modules: {pricing}})`, and in Python
   `Host(charts, modules={"pricing": pricing})`. A chart calls a module's
   function by its name, `cond="pricing.total(order) > 100"`, and the
   function runs with the evaluating session as `this`. In Python the
   session is its first parameter (decision 9).
   - **A module is a namespace of free functions:** its own enumerable
     properties whose values are functions. A class instance whose
     methods use `this` for their own state is not a module, because
     `this` is the session. Such an object goes in a closure the module's
     functions share.
   - **`this` is a view of the session, open only while the call runs.**
     For each call, the wrapper makes a revocable view over the session's
     scope and revokes it when the call returns or throws. Through the
     view a function:
     - reads the scope's names: `<data>`, a `<foreach>`'s item and
       index, `_event`, `_sessionid`, `_name`, `_ioprocessors` and `In`;
     - writes the chart's declared names only. Any other write, including
       one to a system variable or to `_event`, throws a `TypeError`, in
       strict and sloppy code alike. The evaluation turns it into
       `error.execution`.

     A continuation that runs after the call (a promise's `then`, a
     timer) finds the view revoked and throws, so no session is written
     between macrosteps or after it hibernates. The scope itself is not
     sealed, because `bind_event`, `deserialize` and a restore define
     `_event` again on it (`tinyactors-napi/src/datamodel/datamodel.c:515-518`).
   - **Values cross by copy, as everywhere else in the datamodel.** A
     module runs in the application's realm, and charts run in the host's
     context. Arguments and results are copied into the receiving realm
     with its constructors, and so are values written or read through
     the view. Otherwise `items instanceof Array` would be false on one
     side. Decision 12 keeps the copy and measures it.
   - **How it is placed:** for each host, each module is a frozen object
     of wrappers, made in the host's context. It sits on a frozen
     prototype between the chart's scope constructor and the system
     variables (`realm.js:214`), so that `pricing.constructor` does not
     reach the application's `Function`. There is nothing per session,
     and hibernation never writes a module, because it writes the scope's
     own names only (`realm.js:368-377`).
   - **A module runs inside a run.** A call it makes to its own host is
     refused (`TA_ERROR_STATE`, `tinyactors-core/src/host/host.c:661`).
     The README says so, and the binding's rule "Refusals no input
     reaches" gets a test, since a module now reaches `ta_napi_typed`.
   - **Refused names:** at `chart_attach`, a module whose name is one of
     the chart's declared names (`<data>` ids, `<foreach>` items and
     indexes), a system variable, `In`, or a global of the host's context
     (`Math`, `JSON`) is refused, with both names in the message, rather
     than letting one shadow the other.
   - **A restored or woken host given fewer modules** finds out when
     the call is evaluated, as `error.execution` naming the module.
   - A module is the application's code. It is trusted, as the native
     datamodel's charts are today.
5. **In a runtime's datamodel, a `<script>` is a function body.** Its
   declarations are its own for the run, and a session's state is its
   `<data>`. Nothing analyses a script.
   - In `"node"` and `"browser"`, every script, chart-level or not, is a
     strict function inside `with (scope)`, as expressions are now.
   - Deleted: `declarations`, `refusal`, `advice` and the head and tail of
     `script` (`realm.js`); `ta_napi_chart_scripts` and
     `ta_napi_script_function`; the chart's helper prototype in `shape`;
     the copying of a script's `var`s; the variables that blobs,
     snapshots and migrations carry beside `<data>`; and the compile
     call's declaration warnings. The compile call keeps its syntax check.
6. **Python follows the same principle.** `"python"` keeps its rewrite,
   which enforces SCXML's scope rules. A script's top-level `def`s are no
   longer the chart's methods: `def` is refused in a script, and a `.py`
   file read through `src` is a script like any other, its text rewritten
   with the chart's other code, not in the resolver (decision 14). The logic moves into modules given with `modules=`. A
   script's statements run as a function body: a name the chart declares
   is the session's, and any other name is local to the run.
   - The rewrite learns the module names when the chart is attached.
     Today it refuses an undeclared name
     (`tinyactors-cpython/src/datamodel/support.py:552`).
   - A call `pricing.total(order)` is rewritten to pass a view of the
     session as the first argument. A module function used as a value
     (`map(pricing.price, items)`) gets no session, so the rewrite
     refuses it.
   - The view is Python's counterpart of Node's: it is invalidated when
     the call returns, it refuses writes to undeclared names, to system
     variables and to `_event`, and it offers `In`. The session instance
     itself has no `In` and keeps writable slots for `_event`
     (`support.py:550`, `:808-812`).

   Python's ECMAScript charts already run on QuickJS, and they gain from
   decision 3 with no change of their own.
7. **`"cloudflare"` is named so that the mechanism must extend to it, and
   it is built later.** Its constraint is recorded now, so that nothing
   built here depends on what Workers refuse. Workers allow `eval` and
   `new Function` only while a Worker starts, and never while it handles
   a request; `WebAssembly.compile` is refused as well
   ([Cloudflare's docs](https://developers.cloudflare.com/workers/runtime-apis/web-standards/),
   [compatibility flags](https://developers.cloudflare.com/workers/configuration/compatibility-flags/)).
   So a `"cloudflare"` datamodel can compile a chart's expressions only
   at startup. The images then have to be added at startup, or the
   expressions have to take a form that runs without generated code.
   Which one is decided when it is built. Decision 4's API (modules by
   name, the session as `this`) depends on neither.

8. **Async module functions are refused, with no parsing** (the
   maintainer, 2026-12-03, from open question a).
   - At registration, a function whose tag says it is async or a
     generator is refused: `Object.prototype.toString` gives
     `[object AsyncFunction]`, `[object GeneratorFunction]` or
     `[object AsyncGeneratorFunction]`, in any realm. Python uses
     `inspect.iscoroutinefunction`, `isgeneratorfunction` and
     `isasyncgenfunction`.
   - A result that is a thenable (Python: `inspect.isawaitable`) is the
     evaluation's `error.execution`. This catches a transpiled function
     that returns a promise, which the tag misses.
   - The revoked view keeps any continuation from writing the session.
     The README says that asynchronous work belongs to services and I/O
     processors.
9. **In Python, the session is a module function's first parameter**
   (the maintainer, 2026-12-03, from open question b):
   `def total(session, order)`, passed by the rewrite (decision 6).
10. **`@tinyactors/wasm` registers its runtime datamodel under two
    names,** `"browser"` and `"node"` (the maintainer, 2026-12-03, from
    open question c). A chart that declares `"node"` then runs on either
    package, under Node.js, Bun or in a page. The application's modules
    are what differ between runtimes, not the chart.
11. **Every chart of a host sees the host's modules** (the maintainer,
    2026-12-03, from open question d), with the names in decision 4
    refused. The host's charts are one application's. A runtime's chart
    declares no modules: the host's map is all it has (decision 14).
12. **Values cross by copy, to start with** (the maintainer, 2026-12-03,
    from open question e): arguments, results and the values that cross
    the view, measured in step 3.
13. **A wake or restore refuses a blob from before the change** (the
    maintainer, 2026-12-03, from open question f): a blob that holds a
    name the chart does not declare is `TA_ERROR_INVALID`, naming the
    variable, and the release's Upgrading text says so.
14. **A chart-level `<script src>` whose file is a module declares a
    module; the file's suffix decides** (the maintainer, 2026-12-03, from
    open question g). SCXML predates JavaScript's modules, so its
    `<script src>` always means "fetch this text and run it". The suffix
    tells the two apart, and the compiler changes to read it.
    - **Today, every datamodel gets text.** The compiler fetches a `src`
      through the compile call's resolver and puts the text into the
      image as the script (`tinyactors-core/src/compile/scxml.c:804-816`;
      `<data src>` likewise, `:1174-1178`). The image keeps no file name,
      so no datamodel ever sees a `src`. Each datamodel then runs the text
      as it runs an inline script:
      - **QuickJS** (`"ecmascript"`) compiles it as global code
        (`JS_EVAL_TYPE_GLOBAL`). A chart-level script runs once per
        session at its start. It first analyses the script's declarations
        (`analyze_script`, `datamodel_ecmascript.c:1130-1165`) to choose
        between the shared realm and a context per session. Decision 3
        makes that choice, and with it the analysis, unnecessary. A file
        with `import` or `export` is a `SyntaxError` today.
      - **Node's native datamodel** treats it as any script: it is
        analysed for declarations (`realm.js`), and its functions become
        helpers. Decision 5 removes this.
      - **`"python"`** has a `.py` file rewritten by the binding's
        resolver as it is read (`tinyactors-cpython/src/compile.c:119-120`),
        so errors come at compile time, and its `def`s become the chart's
        methods. Decision 6 removes this.
    - **Two kinds of chart, two places for modules** (the maintainer,
      2026-12-03). Runtime and language are so intertwined that the only
      portable chart is one whose datamodel is `"ecmascript"`: it runs on
      QuickJS under Node, Bun, a page and Python alike, sandboxed
      everywhere. A runtime's datamodel is bespoke: an application that
      will only ever run charts in its own language uses it for speed and
      for native values, which SCXML's abstraction over the datamodel
      makes possible. So:
      - **portable means self-contained:** an `"ecmascript"` chart's
        modules travel in its image, so a Python host needs no JavaScript
        file from anywhere, the module's code is versioned with the chart
        (the image's content hash covers every byte of it,
        `tinyactors-core/src/compile/link.c:317`), a snapshot restores
        the code it was taken with, and the module runs in the sandbox
        with the chart's limits;
      - **bespoke means the host's language owns the code:** a runtime's
        chart gets its modules from the host's `modules` map only
        (decisions 4 and 11), imported as the application imports any
        module. It declares none.
    - **The rule, in the compiler, which stays dumb** (the maintainer,
      2026-12-03: "keep the compiler necessarily dumb"; the datamodel
      abstraction does the work). The compiler reads one suffix, `.mjs`,
      which is JavaScript's own name for a module file, as
      `type="module"` is HTML's. It does not look at the chart's
      datamodel and parses no JavaScript. `tinyactors compile` makes the
      same image as every binding does.

      | `src` on a `<script>` | The compiler | QuickJS (`"ecmascript"`) | A runtime's datamodel |
      |---|---|---|---|
      | `.mjs`, at the chart's top level | calls the resolver, as for any `src`, and stores the text once in the image's module table, keyed by the name the resolver returned (`lib/tax.mjs`); the chart gets a declaration (`TA_EXPRESSION_MODULE`) of that entry and the file's base name | compiles each declared text as a module at `chart_attach` and puts its namespace, read-only, on the chart's object under the base name | refuses the chart at `chart_attach`: "a `.mjs` file is a portable module of an `"ecmascript"` chart; a `"node"` chart gets its modules from the host's `modules`" |
      | `.mjs`, in executable content | a compile error: a module is declared at the chart's top level only | — | — |
      | anything else (`.js`, `.py`) | today's meaning: the resolver's text is the script | global code for each session, as today | a function body for each session (decisions 5 and 6) |

      - **The name** a chart calls a module by is its file's base name
        (`lib/pricing.mjs` is `pricing`). The compiler refuses one that is
        not an identifier, and two declarations of one chart with the
        same base name.
      - **Two charts of an image that name the same file** share one
        entry of the module table.
      - **A `.py` file is a script, not a module.** A `"python"` chart's
        modules are the host's (`modules=`); a `<script src="setup.py">`
        is statements, run as a function body (decision 6 refuses `def`
        in it). No `.py` rule, and no table of suffixes to extend.
      - **No `type="module"`, for now.** SCXML's `<script>` has only
        `src` (`docs/SCXML.md`, A.1, item 3: a plain `type` makes the
        document non-conformant, and the compiler warns,
        `tinyactors-core/src/compile/scxml.c:397-401`). An attribute in
        another namespace (`ta:type="module"`) is the processor's to
        define (A.2) and the compiler already skips such attributes, so
        it remains possible later, for an inline module or a module file
        named `.js`. The suffix says the same thing today, so the chart
        does not repeat it, and another SCXML processor would stop at
        `export` either way.
    - **QuickJS loads a chart's modules from the image.** At
      `chart_attach` each declared text is compiled as a module
      (`JS_EVAL_TYPE_MODULE`) under a name unique to the image (its
      content hash and the entry's key), so two versions of an image
      keep two `tax.mjs` apart in the one context. The engine asks for
      each `import` through the loader hook (`JS_SetModuleLoaderFunc2`,
      `third_party/quickjs-ng/quickjs.h:1225`), its specifier resolved
      against the importing entry's key by the engine's normalizer, and
      the hook finds the entry in the image's module table. The engine
      parses; nothing of ours reads JavaScript. No resolver and no I/O at
      run time: the host and the datamodel's config gain nothing.
      - **The author declares every file of the graph,** or bundles it
        (an esbuild bundle is one declaration). The compiler cannot
        follow imports without parsing them. An import the image lacks
        refuses the attach, naming both files: "`./missing.mjs`, imported
        by `lib/pricing.mjs`, is not in the image: declare it with
        `<script src>`". Each declared file is a namespace the chart can
        call, an imported-only one too.
      - **A syntax error in a module refuses the attach** (the image's
        `addImage`, a host's creation, a restore), with the engine's
        message naming the file, not the compile. A binding's compile call
        may later compile the texts with QuickJS to report it earlier, as
        Node's compile call checks expressions; that stays in the binding.
    - **What a QuickJS module is,** from the spike (Evidence):
      - **one instance per image in a host:** decision 3 makes one
        context per host, and the engine keeps a module per context, so
        a module's top-level bindings are shared by every session of
        every chart of the image that declares it.
      - **its functions see the calling session's names:** a global name
        in a module (`tries`) is looked up on the context's global at each
        call, which is the session's while it runs. A module's function
        reads and writes the calling session's `<data>` by name, and
        `this` is the module's namespace, not the session as in a
        runtime's datamodel (decision 4).
      - **strict:** a write to a name no session declares throws a
        `ReferenceError`, the evaluation's `error.execution`, as a
        strict expression's does. A chart cannot replace a module's
        export.
      - **not in a blob or a snapshot:** hibernation writes a session's
        own names, and a session variable that holds a module's function
        cannot be stored (`JS_WriteObject`: "unsupported object class"),
        so the session stays resident, as with any function today. A
        restore attaches the charts again (`datamodel_ecmascript.h:160-170`),
        which evaluates the image's modules again: their top-level state
        starts over, with the same code. The README says that state which
        must survive belongs in `<data>`.

15. **A host's datamodels are an option, `datamodels`** (the maintainer,
    2026-12-03), so one host runs charts of several datamodels: an
    object keyed by the datamodel's name, each value that datamodel's
    options.

    ```js
    new Host(charts, {modules: {pricing},
                      datamodels: {ecmascript: {maxOps: 50000, memoryLimit: 64 << 20}, node: {}}});
    ```

    ```python
    Host(charts, system="shop", modules={"pricing": pricing},
         datamodels={"ecmascript": {"max_ops": 50000}, "python": {}})
    ```

    - It replaces Node's `datamodel` and `quickjs` options, and gives
      Python the QuickJS limits it lacks (decision 18). `ecmascript`'s
      options are `ta_datamodel_ecmascript_config`'s: `maxOps`,
      `memoryLimit`, `stackLimit`, `realm` (`max_ops`, ... in Python).
      The runtime's datamodel has none yet.
    - A host registers the names it is given, in that order; in
      `@tinyactors/wasm`, `browser` registers the runtime's datamodel
      under both names (decision 10). A chart whose datamodel the host
      lacks is refused when its image is added, naming the chart and the
      datamodel. `Host.restore` must be given every datamodel the
      snapshot's charts use.
    - **It is also the sandbox's boundary.** An uploaded chart that
      declares `"node"` would run in the application's engine with its
      modules. A host for charts it does not trust registers
      `ecmascript` only (`iot-rules`, the QuickJS guide), and the README
      says so.
    - **Absent, it is `ecmascript` alone** (the maintainer, 2026-12-03):
      safe for an untrusted chart by default, and an application with
      runtime charts names its datamodels (`datamodels: {node: {}}`).
      Today's Node host, which gets the native datamodel when it names
      none, changes meaning: its upgrading text says to add the option.
16. **A version-1 image is still read** (the maintainer, 2026-12-03): it
    is a version-2 image with an empty module table, so stored images,
    and the snapshots that hold them, keep working.
17. **`REALM_AUTO` is renamed `REALM_SHARED`** (the maintainer,
    2026-12-03): it no longer chooses. `--realm shared`, the driver's
    `"shared"` and the `realm` option of decision 15 follow.
18. **Python gets QuickJS's limits** (the maintainer, 2026-12-03), as
    decision 15's `datamodels={"ecmascript": {...}}`, in place of the
    `quickjs=` keyword first proposed.
19. **QuickJS's runtime is made at the first chart attached** (the
    maintainer, 2026-12-03), so a host that registers it and runs no
    portable chart pays for none; measured before and after (step 1).

## What changes on the surface

Every public item the decisions change, by product, read at `d025f6c3`.
"Breaking" means a caller or a stored file has to change; each lands with
`!` in its commit subject and an Upgrading text in its component's
changelog (root `AGENTS.md`, "Releases and changelogs").

### Who notices first

- **A Node.js or Bun application with `"ecmascript"` charts** (34 chart
  files under `tinyactors-napi/examples` declare `"ecmascript"`; all but
  `iot-rules`' run on the native datamodel today).
  Its charts move from V8 to QuickJS without a change to the chart:
  - evaluations are bounded by QuickJS's defaults (`maxOps` 10,000
    interrupt checks, about 10^8 operations; a 1 GiB heap for the host's
    engine, `datamodel_ecmascript.h:121-127`), so a long evaluation that
    ran before ends in `error.execution`;
  - a value read from a chart is converted at the boundary instead of
    copied between realms, and hibernation stores what QuickJS can
    (`Date`, `Map`, cycles), not only the value table;
  - code that used the native datamodel's reach (`typeof process`) finds
    nothing: the chart is sandboxed;
  - the cost per actor and per event changes; the published tables are
    rerun (step 6).

  An application that wants V8, its own values and its own functions
  moves the chart to `"node"` and its helpers into modules.
- **A Python application whose charts use `<script src="x.py">` with
  `def`s** (`tinyactors-cpython/examples/chat`, `chat-tutorial` steps 3
  to 9): the `def`s move into a module given with `modules=`, and the
  chart calls `workspace.join(...)` where it called `join(...)`.
- **Anyone holding compiled images or snapshots** (`.tai` files, a
  snapshot's images): see "Images", below.

### Core (`tinyactors-core`)

| Item | Change | Breaking |
|---|---|---|
| `third_party/quickjs-ng`, `mise run vendor-quickjs` | the release plus `quickjs.patch`; `AGENTS.md`'s "never edit" becomes "never edit by hand" | no |
| `ta_datamodel_ecmascript_config.realm`, `TA_DATAMODEL_ECMASCRIPT_REALM_AUTO` and `_ISOLATED` | `AUTO` becomes `SHARED` (decision 17): every session is a global object in the shared context (decision 3), and the analysis that chose goes. `ISOLATED`, a context per session, stays for charts that must not share builtins | yes |
| the header's prose (`datamodel_ecmascript.h:1-60`): realms, hibernation of "isolated sessions" | rewritten: a session's own globals and its `let`/`const` record are what a blob holds; module namespaces are the chart's and never stored | no |
| `TA_EXPRESSION_MODULE` (`image.h`, beside `TA_EXPRESSION_GLOBAL_SCRIPT`) | new: a chart's declaration of a module | no |
| the image's module table and its readers (`ta_image_module`, the name decided with the code) | new: the texts, keyed by the resolver's name | no |
| `TA_IMAGE_VERSION` (`src/image/records.h:21`) | 1 becomes 2; version 1 is still read (decision 16) | no |
| `ta_compile_charts`, `ta_compile_system` | no new parameter: a `.mjs` `src` is resolved as any `src` is and stored in the module table; the refusals of decision 14's table | no |
| `ta_datamodel_ecmascript_new` | its runtime and auxiliary context are made at creation (`datamodel_ecmascript.c:3642-3659`); they are made at the first chart attached (decision 19) | no |
| `ta_datamodel_ecmascript_snapshot`, `_restore` | sessions written as decision 3 makes them; a module's state is not written | the state's format |
| `docs/durability.md`, `docs/architecture.md`, `docs/layout.md` | the ECMAScript rows rewritten; `mise run layout` unchanged | no |

### The command line (`tinyactors`)

| Item | Change | Breaking |
|---|---|---|
| `compile`, `check` | an `"ecmascript"` chart's `.mjs` files go into the image; an import the image lacks or a syntax error in a module is found when the image is attached, so `check` attaches the image to report them | no |
| `inspect`, `disassemble` | show the module table and each chart's declarations | no |
| `run`, `serve`, `snapshot`, the inspector and the simulations the website shows | run what they ran: they register QuickJS only, so they run portable charts, modules included, and refuse a `"node"` or `"python"` chart at attach, as they refused a `"python"` chart before. A Node chart that stays `"ecmascript"` keeps every tool; one moved to `"node"` keeps the static ones (`compile`, `check`, `lint`, `graph`, `diff`, `inspect`) | for a chart moved to `"node"` |
| `--realm auto\|isolated` (`program.c:131-155`, `docs/cli.md:718-733`) | `--realm shared\|isolated` (decision 17) | yes |

### Node.js and Bun (`@tinyactors/node`)

| Item | Change | Breaking |
|---|---|---|
| `HostOptions.datamodel` (`'native' \| 'quickjs'`, `index.d.ts:486-491`) and `HostOptions.quickjs` (`QuickJSOptions`) | replaced by `HostOptions.datamodels` (decision 15), `ecmascript` alone when absent, so a host of native charts adds `datamodels: {node: {}}`; `QuickJSOptions` gains `realm` | yes |
| `HostOptions.modules` | new (decision 4) | no |
| `Host.restore(snapshot, charts, options)` | `datamodels` must hold every datamodel the snapshot's charts use; the snapshot's state holds both datamodels' rows | yes, for stored snapshots |
| `host.quickjsHeapBytes`, `quickjsHeapBlocks` | defined on every open host, no longer `undefined` on a native one | behaviour |
| `compileCharts` and `compileDir` (`warningsAsErrors`) | the warnings for a script's top-level declarations go (decision 5); the syntax check parses an `"ecmascript"` chart's expressions with QuickJS and a `"node"` chart's with the engine; a `.mjs` `src` is stored | behaviour |
| `Snapshot.datamodel` and the snapshot's packed state (`index.d.ts:1553-1559`) | the state is `{"quickjs": ..., "node": ...}`, as Python's holds both | the state's format |
| the native datamodel's rules in `AGENTS.md` ("The native "ecmascript" datamodel", its rule tests) | rewritten for `"node"`: no declarations analysis, scripts as function bodies, modules | no |
| `docs/guide/quickjs.md` | from "pick a datamodel for the host" to "`"ecmascript"` charts are sandboxed; set the limits"; `charts.md` gains modules and `"node"`; `capacity.md`, `hibernation.md`, `migration.md`, `snapshots.md` rerun or reworded | no |
| `docs/api-map.md`, `tools/parity.mjs` | `modules` added, `datamodel` removed | no |
| the MCP package (`tinyactors-napi/mcp/index.mjs:227`) | stops passing `datamodel` to the host it copies | no |
| examples | each chart stays `"ecmascript"` or moves to `"node"` with its helpers in a module (step 5); `elevator-control` first | no |

### The browser (`@tinyactors/wasm`)

As Node's, with `"browser"` and `"node"` (decision 10). One difference
users meet: under a Content-Security-Policy without `'unsafe-eval'`, a
`"browser"` chart cannot compile its expressions, and only portable charts
run, which is the case the `quickjs` option served before
(`docs/guide/browser.md`). A page's QuickJS charts with modules need
nothing from the network: the texts are in the image.

### Python (`tinyactors`)

| Item | Change | Breaking |
|---|---|---|
| `Host(..., modules=)` | new (decisions 4, 6 and 9) | no |
| `Host(..., datamodels=)` | new (decision 15): the datamodels a host registers, `"ecmascript"`'s with QuickJS's limits, `"ecmascript"` alone when absent; today every host registers both, so a host of `"python"` charts adds `datamodels={"python": {}}` | yes |
| `def` in a `"python"` script; a `.py` `src` rewritten in the resolver (`src/compile.c:105-120`) | refused; a `.py` `src` is statements, rewritten with the chart's other code | yes |
| `compile_charts`' diagnostics of a `.py` file | come when the chart is attached instead of at compile time | behaviour |
| QuickJS's limits | none settable today (`src/host.c:759` passes the defaults); `datamodels={"ecmascript": {...}}` (decisions 15 and 18) | no |
| `quickjs_heap_bytes`, `quickjs_heap_blocks` | unchanged | no |
| README ("Charts in Python", "Limits", "Memory", "Performance"), `docs/api-map.md`, `docs/guide/missing-actors.md` | modules, the sandbox, the rerun numbers | no |
| examples `chat`, `chat-tutorial` | their `.py` files become modules | no |

### The suite (`tinyactors-test`) and core's conformance tool

| Item | Change | Breaking |
|---|---|---|
| `docs/driver.md`: `datamodel` (`"quickjs"`, `"native"`) and `realm` params of `scenario.run`, `w3c.run`, `host.create` | `"native"` becomes the runtime's name; `realm`'s `"auto"` becomes `"shared"` (decision 17) | for adapters |
| the W3C suite | runs on QuickJS only, in every binding | no |
| `ta-conform` (`tools/conform/datamodel.c`) | `realm` as above | no |
| scenarios | a few for modules: a module in the image, its imports, its state across sessions, a `.mjs` refused by a runtime's datamodel | no |

### The website, the support server and the glossary

- **Guides** (`website/content/guides/`): `quickjs.xml`, `browser.xml`,
  `capacity.xml`, `hibernation.xml`, `migration.xml`, `snapshots.xml`,
  `testing-recipes.xml`, `workers.xml` and `charts.xml` name the native
  datamodel or the host's `datamodel` option; `pages/performance.xml`,
  `docs-node.xml` and `docs-python.xml` too; the CLI pages follow
  `--realm`.
- **`tinyactors-support`**: the skill `using-tinyactors`
  (`references/choices.md` has a table "native or quickjs"; `concepts.md`,
  `pitfalls.md`, `designing-actors.md`, both getting-started references)
  and `lib/charts.mjs`; its own charts are checked by its tests.
- **`GLOSSARY.md`**: "Datamodel" rewritten (a portable datamodel and the
  runtimes' datamodels); new terms: "host module", "module table",
  "portable chart", "runtime datamodel".
- **Root `AGENTS.md` and both bindings' `AGENTS.md`**: the rules named in
  decisions 4 to 6, and the resolver rule, which stays as it is.

### Images, snapshots and blobs

- **Images:** version 2 holds the module table, and a version-1 image is
  still read (decision 16).
- **Snapshots** hold their images, so the same applies to them; their
  datamodels' state also changes format (Node's holds both datamodels).
- **Blobs** from before the change are refused when they hold a name the
  chart does not declare (decision 13).

## Opportunities: what owning the portable datamodel buys

Before this change a chart's `"ecmascript"` could mean V8, JavaScriptCore
or QuickJS, so core could assume nothing about it. After it, every
binding and the command line run `"ecmascript"` on core's own datamodel,
the same code and the same engine. Each item below uses that fact. None
is decided: each says whom it serves, what it costs, and what is
unverified, for the maintainer to take or leave. They are ordered by
what they unlock.

### Snapshots and blobs that any program reads

1. **One encoding for every stored value: CBOR, not `JS_WriteObject`.**
   QuickJS writes a blob's and a snapshot's values with its own
   serializer (`datamodel_ecmascript.c:2013`, `:2817`), whose format is
   the engine's and may change with the vendored release. Written as the
   value table's CBOR, with standard tags for what JSON lacks (a date,
   tag 1; a `Map` and a `Set`; shared references and cycles, tags 28 and
   29), a blob survives a QuickJS upgrade, is the same format as a
   runtime datamodel's blob, and is readable by a program with no
   engine. Serves the operator and the inspector. Costs: a writer and a
   reader of those tags in core's CBOR layer, and a measure of
   hibernation's speed against `JS_WriteObject`'s. Unverified: what
   `JS_WriteObject` keeps today that the tags would lose (typed arrays,
   object identity across variables).
2. **Portable snapshots.** A snapshot holds one datamodel state, labelled
   by the program that packed it (`host.h:532`), and a program refuses
   another's (`tinyactors-core/tools/tinyactors/serve.c:1018`). With
   QuickJS's state written by core under core's label, beside each
   runtime datamodel's, a snapshot whose charts are all portable restores
   in Node, in Python and in `tinyactors serve` alike. A production
   snapshot from a Node service can be opened, run and replayed with the
   command line. Costs: the pack holds several labelled states (a format
   change of `ta_host_snapshot_pack`), and decision 15's `datamodels`
   decides which a host can restore.
3. **Portable blobs:** for the same reason a hibernated portable actor
   can be woken in another binding's host, given the nonce the
   application already controls. Unverified: whether anything else in a
   blob is the binding's.

### The command line and the inspector see JavaScript

4. **The snapshot inspector restores the datamodel.** `tinyactors actors`
   restores a snapshot "without its datamodels"
   (`tools/tinyactors/program.c:423`). With QuickJS's state core's own
   (item 2), it shows each portable actor's variables and `_event`
   decoded, and a hibernated actor's blob too (item 1 makes that possible
   without restoring at all).
5. **Evaluate in an actor, read-only:** `tinyactors eval SNAPSHOT
   --session N 'order.items.length'` restores a copy and evaluates an
   expression in the actor's scope, for debugging production state. The
   same as a typed method, `actor.eval`, is not proposed: it would run
   code a chart does not hold.
6. **Source and bytecode in `inspect` and `disassemble`.** They show the
   module table and each declaration with its file and line, and each
   expression's and module's compiled bytecode (`disassemble
   --bytecode`): its size, and its listing. quickjs-ng has a bytecode
   dumper behind `ENABLE_DUMPS` and `JS_SetDumpFlags`
   (`third_party/quickjs-ng/quickjs.h:478-513`), which prints to standard
   output; the command line would need a build with it and a way to
   capture it through `ta_output`. Unverified.
7. **`check` and `lint` use the engine's parser.** `check` compiles every
   expression, script and module of a portable chart (compile only, run
   nothing), so a syntax error is a diagnostic at its line instead of an
   `error.execution` at run time; `lint` resolves `pricing.totl` against
   the module's exports, which the engine knows once the modules are
   linked, and flags a name that is neither a `<data>` id nor a module.
   The bindings' compile calls report the same through core, so Node's
   syntax check of `"ecmascript"` charts with V8 goes: one checker, the
   engine that runs them. Costs: `check` links QuickJS (the command line
   does already).

### One behaviour everywhere

8. **Deterministic portable charts in every binding.** QuickJS can draw
   `Math.random` from a seed and read `Date` from the host's clock
   (`ta_datamodel_ecmascript_config.random_seed`, `.clock`), but neither
   binding sets them: they pass the defaults (`tinyactors-napi/src/host.c:784`,
   `tinyactors-cpython/src/host.c:756`), so a `SimulatedClock` does not
   move a chart's `Date.now()`. Setting `clock` to the host's and the
   seed from the binding's trace seed makes a portable chart's run the
   same in Node, Python and `tinyactors run` for the same inputs: a test
   with a simulated clock controls the chart's time, and a recorded run
   replays on the command line. Costs: none per event; a chart that
   wanted the machine's time reads the host's.
9. **One value path into a portable chart.** A value the application
   gives an `"ecmascript"` chart is its binding's CBOR (`encode`), read
   by core (`ta_datamodel_ecmascript_payload_from_cbor`), and a payload
   that crosses datamodels inside a host is already converted by core,
   once (`ta_core_payload_convert`, `tinyactors-core/src/host/host.c:1550-1562`).
   Node's native datamodel's copy between realms leaves the
   `"ecmascript"` path, and the binding's ECMAScript value tests become
   core's vectors, run once. Costs: a CBOR round trip where the native
   datamodel shared an object, measured with decision 12's copy.
10. **The W3C suite runs once, in core.** Each binding's conformance run
    of `"ecmascript"` checks its integration, not the engine's
    semantics; the bindings' suite runs shorten. Serves the maintainers.

### Memory and speed

11. **QuickJS allocates through the host's allocator.** Its runtime
    allocates with `malloc` (`datamodel_ecmascript.c:3560-3566`) and
    counts its own heap. Given the host's `ta_allocator`, a host's memory
    is one number: Node's `napi_adjust_external_memory` and Python's
    `PyMem_RawMalloc` see the engine too, and the capacity planner reads
    one figure. Costs: the allocator's size header, which QuickJS needs
    for `realloc` and `usable_size`, kept as today.
12. **Bytecode ahead of time, optional.** The image has a datamodel
    section per chart that nothing writes (`ta_image_ahead_of_time_section`,
    `image.h:152`). `tinyactors compile --bytecode` could store each
    expression's and module's QuickJS bytecode there, used when the
    engine's version matches and ignored otherwise, so a large chart
    attaches without compiling (`policy.js` takes the longest today).
    Costs: bytecode is tied to the vendored release, so the text stays
    and the section is a cache. Unverified: the attach time saved.
13. **Cost per expression.** The interrupt handler already charges fuel
    per evaluation; counted per expression, `host.stats` and
    `tinyactors run --profile` show which expressions of which chart
    cost the most. Serves the application developer and the capacity
    planner. Costs: a counter per expression in the chart's row.

### For agents and the support server

14. **The MCP tools and `tinyactors-support` check charts with the
    engine** (item 7) instead of only compiling them, so an agent hears
    of a syntax error in a chart or a module before it runs; and the
    snapshot tools (`snapshot_variables`, `rehearse`,
    `tinyactors-core/mcp/tools.json`) read a portable actor's variables
    from any binding's snapshot (items 2 and 4), where today they read
    only what the packing program's label allows.

### Checking and replay

15. **The model checker explores portable charts with the engine that
    runs them.** The sketch (`docs/proposals/model-checking.md`) compiles
    ECMAScript expressions to TLA+ and holds a random generator in the
    datamodel. With QuickJS core's own, a checker in core runs the image
    itself: the seed of item 8 makes each step deterministic, and an
    actor's state is fingerprinted as the CBOR of its variables (item 1),
    so two runs that reach the same values are one state. Serves the
    application developer, who checks the charts they ship rather than a
    translation. Costs: the checker's own work; nothing in the
    datamodel beyond items 1 and 8. Unverified: the cost of a
    fingerprint per step against the sketch's.
16. **A recorded run replays anywhere.** With items 2 and 8, a snapshot
    and the inputs after it, recorded by a Node or Python service, replay
    under `tinyactors run` to the same states, because the portable
    datamodel, its clock and its random draws are the same code in each.
    Serves the operator reproducing a production fault on a laptop.
    Costs: none beyond those items; recording inputs stays the
    application's.

## How it will be built

Each step lands as commits that pass the tests of the projects they
change. Every design claim of a step is checked by a fresh agent before
the step is built (the `reasoned-analysis` skill). The steps go to the root
`ROADMAP.md` when the work starts, and this proposal is then marked
Adopted.

1. **QuickJS sessions in one context** (core; decision 3).
   - The work:
     - `vendor-quickjs` applies the patch;
     - the session's realm (`instance_realm`) becomes a global object in
       the shared context, swapped in around every entry, instead of a
       context of its own;
     - a chart's script runs once on a chart object, which is the
       sessions' prototype;
     - `serialize`, `deserialize` and the snapshot write a session
       global's own properties and its `let`/`const` record;
     - `globalThis` is the session's global;
     - `REALM_AUTO` is renamed `REALM_SHARED` and the command line's
       `--realm auto` becomes `--realm shared` (decision 17);
     - the runtime and its auxiliary context are made at the first
       `chart_attach`, not at creation (decision 19).
   - Verified by:
     - the W3C suite on QuickJS in both realms;
     - a test for each of the three differences the research note lists;
     - hibernation, migration and snapshot round trips of a chart that
       declares `var`, `let` and functions (unverified on the patched
       copy so far);
     - about 240 B a session for `policy.js`, with `mise run layout`
       unchanged;
     - a host with no `"ecmascript"` chart allocates nothing in QuickJS;
     - `mise run test:full` (a per-actor cost);
     - the tests of core, napi and cpython.
2. **`"node"` and `"browser"`** (napi; decisions 1, 2 and 5).
   - The work:
     - the native datamodel is renamed, and each host registers QuickJS
       beside it;
     - the host options `datamodel` and `quickjs` go, replaced by
       `datamodels` (decision 15), as a breaking change
       (`refactor(napi)!`), with every caller moved in the same change;
       `Host.restore` takes the same option;
     - the analysis is deleted;
     - the wasm package follows in the same step, so that
       `tools/parity.mjs` keeps passing.
   - Verified by:
     - the rule tests rewritten for the new meaning;
     - `mise run conform` under node and bun, with the W3C suite on
       QuickJS;
     - `measure`, `stress`, `migration`, `snapshot` and `scale`;
     - compiling and attaching `policy.js` in milliseconds;
     - one host running an `"ecmascript"` chart and a `"node"` chart side
       by side, and a host whose `datamodels` leaves one out refusing its
       charts at `addImage`.
3. **Host modules** (core's compiler, then napi, then cpython; decisions
   4, 6 and 8 to 14).
   - The work:
     - the image gains a module table (texts keyed by the resolver's
       name, shared by an image's charts) and `TA_EXPRESSION_MODULE`, a
       new image version; core's compiler stores a `.mjs` `src`'s text
       there with the refusals of decision 14's table, and nothing else;
     - QuickJS's datamodel compiles a chart's declared modules at
       `chart_attach` and finds their imports in the image through the
       loader hook; a runtime's datamodel refuses a declaration;
     - `modules` on the Host in both bindings, typed in `index.d.ts` and
       listed in each `docs/api-map.md`;
     - in Python, `def` in a script and the `.py` rewrite in the
       resolver go;
     - in Python, `datamodels=` with QuickJS's limits (decisions 15 and
       18), as a breaking change (`refactor(cpython)!`);
     - core's image writer writes version 2, and its reader reads
       version 1 as an image with no modules (decision 16).
   - Verified by:
     - a test for each rule of decision 4:
       - `this` is the session;
       - an undeclared write is refused in strict and in sloppy code;
       - `_event` is still defined again at each event;
       - a continuation after the call finds the view revoked;
       - a thenable result is refused;
       - each refused name;
       - values arrive in the receiving realm;
       - a call to the host from a module is refused;
     - core's compile tests for each row of decision 14's table, and an
       image with a declaration read back by `ta_image_expression`;
     - core's tests of a QuickJS chart with modules: its imports found
       in the image, a missing import and a syntax error refusing the
       attach, two sessions reading and writing their own `<data>` from
       one module function, the module's state shared by them, two
       versions of an image with different texts of one file side by
       side, a hibernation and a snapshot round trip (its state starts
       over, its code the same), and the W3C suite unchanged;
     - the same image with a module run under node, bun, Chromium and
       Python, giving the same results;
     - a `.mjs` declaration refused by `"node"` and `"python"` at
       `chart_attach`;
     - hibernation, migration and a snapshot of a session whose chart
       calls modules;
     - the cost per call with copying, measured;
     - the same cases in both bindings;
     - a version-1 image from the last release attached and run;
     - a Python host whose `max_ops` stops a looping `"ecmascript"`
       chart with `error.execution`.
4. **The suite** (tinyactors-test).
   - The work:
     - the driver's `datamodel` names follow the charts' (`"quickjs"`
       for `"ecmascript"`, and the runtime's name);
     - the W3C suite runs on QuickJS only;
     - a few scenarios cover modules.
   - Verified by: the tests of tinyactors-test, core, napi and cpython.
5. **The charts** (examples, website, corpo-oauth, tinyactors-support).
   - The work: a chart whose logic is the application's moves to
     `"node"` with a module; the others stay on `"ecmascript"`, now
     QuickJS. elevator-control is the first: its helpers in `<data>` keep
     its cars from hibernating today.
   - Verified by: `mise run examples` under node and bun, the website's
     tests and corpo-oauth's tests.
6. **The documentation and the published numbers.**
   - The work:
     - the bindings' `AGENTS.md`, READMEs and guides;
     - an ADR for the principle;
     - the memory tables, rerun with the repository's memory sweep, since
       both datamodels' cost per session changes.
   - Verified by: `mise run test --force --full`, then `mise run
     test:full`.

## Refutation of decision 4

A fresh agent checked decisions 4 to 6 and the open questions against the
code on 2026-12-03, with spikes on node and bun (`refute5/`, in this
session's scratch directory). The text above has its fixes.

- **Confirmed break: a sealed scope.** `_event` is defined again at every
  `bind_event` (`datamodel.c:515-518`), and so it is at `deserialize`
  (`:964`), at the snapshot restore (`:1440`) and in wasm
  (`datamodel.mjs:452`, `:829`). After `Object.seal` the property is not
  configurable, and the second definition throws on both runtimes.
- **Confirmed break: a sloppy module.** `this.nope = 1` on a
  non-extensible object does nothing in sloppy code. A module in a
  CommonJS file without `'use strict'` would write past the refusal
  silently. Both breaks are fixed by the revocable view.
- **Plausible, addressed:**
  - class instances as modules;
  - names that shadow (`Math`, `In`, the system variables, `<foreach>`
    items);
  - values that cross realms through `this`;
  - a module that calls its host during a run;
  - the module object's placement and its realm;
  - a restored host given fewer modules;
  - blobs carrying the old meaning's `var`s (decision 13);
  - in Python: the rewrite's refusal of undeclared names, the session
    passed by value, `In`, and the writable slots.
- **Refuted as a guarantee:** refusing async functions by type. A
  transpiled function that returns a promise reads as a plain function.
  The revoked view covers what the check missed.
- **Holds:**
  - "the session being evaluated", since evaluation frames nest and
    restore (`datamodel.c:29-50`, `datamodel.mjs:187-201`). The addon
    needs a session slot beside `evaluating`.
  - hibernation, which writes the scope's own names only;
  - the Worker realm;
  - decision 5 against `expressions.c` and wasm's shared script;
  - open questions b and c, with the caveats written there.
- Nothing in decisions 4 to 6 contradicts decisions 1 to 3 or 7.

## Background

### The problem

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

### How it got here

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

### What users write: Qt, XState and this repository

Before choosing a meaning, three sources were read (2026-12-03):

- **Qt SCXML's examples** (github.com/qt/qtscxml, `dev` and `5.15`):
  - Chart-level scripts hold helper functions only, never state; state is
    always `<data>`.
  - The helpers read and write `<data>` by free name: sudoku's `play()`
    pushes onto `undoStack` and assigns `currentState`.
  - Scripts in executable content are one-line calls of a helper.
  - No example uses a top-level `var` as state.
  - The C++ datamodel makes the same split: methods are the helpers and
    members are the state.
- **XState** (stately.ai docs; the xstate examples; coder/coder):
  - Logic stays with the machine, mostly inline: guards, assigns and
    small helpers.
  - The application supplies effects (actors, services) by name.
  - Context is JSON: "you cannot persist functions, classes, or other
    non-serializable values".
- **This repository:**
  - 160 of 395 charts have scripts.
  - 93 of those scripts load a `.js` file with `src`. The shared ones
    dominate: `policy.js` in 33 charts, `server-common.js` in 32.
  - Top-level `var`s are mostly constants.
  - elevator-control keeps its helpers in `<data>`. Today's helpers cannot
    see session variables, so they take everything as arguments, and that
    keeps every car actor from hibernating.

What this rules out:

- **The application supplying helpers by name** (an option E): neither Qt
  nor XState moves logic out of the chart, and effects already come from
  the application through services and I/O processors.
- **Helpers that cannot see the session**, which is today's rule: Qt's
  sudoku pattern fails on today's native datamodel (measured on the
  addon) and passes on quickjs.

The principle settles this differently from the options below. A chart
whose logic belongs in the chart declares `"ecmascript"` and gets
SCXML's meaning from QuickJS, which passes Qt's sudoku pattern. A chart
that declares its runtime gets its logic from the application, which is
the option E this section ruled out for `"ecmascript"`.

## Discarded alternatives

*Kept as the record. Each was considered for Node's native datamodel
while it still answered to `"ecmascript"`. The principle made all of them
unnecessary: none of them is built. Before the principle the
recommendation was option H. "Decision 1" in these sections means the
decisions of that time, not the ones above.*

### A design that was refuted: an image is a page

*A fresh agent's refutation (below, "Refutation of the page design")
showed that it breaks charts that exist.*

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

#### What it costs and who pays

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

### Refutation of the page design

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

### Option G, refuted: a chart-level script is the chart's module

The script runs once for each chart, its top-level names all belong to the
chart, and helpers see the session through a proxy. A fresh agent's
refutation (`refute3/`) confirmed these breaks:

1. **W3C 303 fails.** A `var` in executable content is local, so the
   `<data>` keeps 2.
2. **A chart-level `var` becomes a frozen constant**, while W3C 304 says it
   is "accessed like any other part of the data model".
3. **Module state is shared across sessions and lost on hibernation.**
4. **Helpers cannot see `_event`, `In()`, `_sessionid` or `_name`** unless
   the proxy names them.
5. **An async helper resumes after its evaluation** with no session, which
   is an unhandled rejection.
6. **A chart-level script that writes `<data>` throws at load.** Both
   elevator-control charts do this.
7. **Builtin-named helpers are missed** (`function escape`), because only
   new keys are compared.

Fixes 1 to 3 turn G back into SCXML's meaning: chart-level statements run
for each session, and a script's variables are the session's. That meaning
is the Python binding's.

### Option H (recommended before the principle): the Python binding's model, in JavaScript

The `"python"` datamodel already has the meaning that Qt's users and
XState's users expect, with path:line evidence in
`tinyactors-cpython/src/datamodel/support.py`:

- its `def`s are the chart's methods, compiled once for each chart
  (support.py:710, 753-762);
- the methods read and write the session's variables by free name, and see
  `_event` and `In()` (support.py:535, 546-550, 598-599);
- a script's other statements run for each session, and every name a
  script assigns is a session variable, `None` until set, carried by
  hibernation, migration and snapshots (support.py:721-735;
  `tests/test_datamodel.py:28-59`).

It reaches this by rewriting each name with Python's own `ast`. JavaScript
has no parser in the standard library, and the binding may not write one.
H reaches the same meaning with the engine:

1. **Names: one reading by the engine** (option A's reading, cached by
   text), comparing property values before and after, not only keys, so a
   helper named like a builtin is found.
2. **A chart-level script's functions and classes are the chart's
   helpers**, made once for each chart.
   - Each helper is made again from its own text
     (`Function.prototype.toString`), inside `with (proxy)` and
     `with (helpers)`. No sibling declaration of its script shadows the
     session's names, and helpers call each other by name.
   - The proxy, one for each chart, answers for the chart's session names:
     `<data>`, the scripts' variables, `_event`, `_sessionid`, `_name`,
     `_ioprocessors` and `In`. It forwards to the session being evaluated.
3. **Every other top-level name of a script is a session variable**: `var`,
   and at chart level `let` and `const`, which are written back after the
   run. They hibernate as `<data>` does. A script's statements run for each
   session, chart-level ones when it starts, as SCXML says and as today.
4. **Scripts run with no local copies of the session's variables**
   (revised after H's refutation, below). A script is sloppy code inside
   `with (guard)`, where the guard is a proxy over the session's scope
   that answers for every name but the context's globals:
   - a `var` initializer and every read and write of a session name reach
     the scope directly, so a helper called in the middle of a script sees
     what the script wrote, and the reverse (W3C 303 too);
   - an undeclared read or write throws a `ReferenceError` that names
     `<data>`, as strict code would;
   - a script's `let`, `const` and functions stay the run's, except that a
     chart-level `let` or `const` is written back when the run ends.

   Expressions stay strict functions inside `with (scope)`, as today.
5. **Refused:**
   - async functions and generators as helpers, at load. They would resume
     with no session, and Python refuses `await` and `yield` the same way.
   - a chart-level declaration whose value is a function or a class
     (`const f = () => ...`, `var f = function () {}`, `class X {}`), as
     `error.execution` naming `function f() {}`. Such a value is a closure
     over one run, and its session could not hibernate. Python refuses
     `lambda` and `class`, so a helper is a function declaration in both
     bindings.
6. **When no session is evaluating** (a helper's `.then` callback), the
   proxy throws a `ReferenceError` naming the variable. The README says
   that helpers run inside an evaluation. The helpers object is frozen.

What H changes against today:

- the trial parsing goes, so compiling policy.js falls from 2.6 s to 44 ms
  and attaching from 0.9 s to 2 ms;
- the refusal of `let` and `const` and its compile warnings go: chart-level
  ones are session variables, as Python's assignments are;
- helpers see the session, which reverses the rule "helpers see no session
  variable" and its tests.

Results on the same charts, prototypes (`options/mini.mjs`, option
`python`), today's prototype matching the real addon on each chart:

| Chart | Today | 1 | D | E | G | **H** | Python binding | QuickJS |
|---|---|---|---|---|---|---|---|---|
| W3C 302/304: a chart-level `var` | ✓ | ✓ | ✗ | ✗ | ✓ | **✓** | ✓ | ✓ |
| W3C 303: a script's `var` on `<data>` | ✓ | ✓ | ✗ | ✗ | ✗ | **✓** | ✓ (as `Var1 = 1`) | ✓ |
| W3C 452: a chart-level constructor | ⊘ | ⊘ | ✗ | ✗ | ⊘ | **⊘** | (no `class`) | ✗ |
| W3C 456 | ✓ | ✓ | ✓ | ✓ | ✓ | **✓** | ✓ | ✓ |
| A helper in a `cond` | ✓ | ✓ | ✗ | ✓ | ✓ | **✓** | ✓ | ✓ |
| A helper and a `const` beside it | ✗ | ✗ | ✗ | ✓ | ✓ | **✓** | ✓ | ✓ |
| Helpers calling each other, reading a sibling `const` | ✗ | ✗ | ✗ | — | ✓ | **✓** | ✓ | — |
| Qt sudoku: a helper writes `<data>` by name | ✗ | ✗ | ✗ | ✗ | ✓ | **✓** | ✓ | ✓ |
| A helper counting in a chart-level `var`, per session | ✗ | ✗ | ✗ | — | ✗ | **✓** | ✓ | — |
| A counter in a chart-level `var` | ✓ | ✓ | ✗ | ✗ | ✗ | **✓** | ✓ | ✓ |
| elevator-control: a helper in `<data>` | ⊘ | ⊘ | ⊘ | ⊘ | ✗ | **⊘** | — | ⊘ |
| policy.js (`typeof subset`; its helpers called in the refutation) | ✓ | ✓ | ✗ | ✓ | ✓ | **✓** | — | ✓ |
| A script's `var` and a helper that reads it, mid-script (`var n = 5; bump()`) | ✗ | ✗ | ✗ | — | — | **✓** ⁴ | ✓ | ✓ |
| A chart-level `const f = () => count++` | refused | refused | ✗ | — | — | **refused** ⁴ | refused (`lambda`) | ✓ |

Legend: ✓ passes, ✗ fails, ⊘ passes but the session cannot hibernate,
— not run. ⁴ From H as revised (`spike9.mjs`); the first H prototype
failed both, as its refutation found. The Python column is the Python agent's run of the same charts
written in Python, on the built extension. Under H, elevator-control can
write its helpers as functions over `<data>`, which hibernate.

Costs and open questions:

- **A free-name read through the proxy costs about 175 ns, against 1 ns as
  an argument** (refutation), only inside helpers. That is 0.1 to 0.3 µs a
  helper call in `spike8.mjs`.
- **Each helper is compiled twice when a chart attaches**: 168 for
  policy.js, 2 ms in total.
- **`typeof` of an undeclared name throws** inside a script, because the
  guard answers for it, where JavaScript gives `"undefined"`. Unverified:
  whether any chart relies on it. A script's statements are sloppy code, as
  a `<script>` on a page is.
- **In a Worker the reading has no fresh global** (`realms.mjs:8-10`).
  Either keep today's trial parse there, or carry the names from the
  compile call. Unverified.
- **A helper kept in `<data>`** (a closure) still resolves through the
  proxy to the session evaluating it. That is safe only because copying
  refuses functions, so no closure leaves its chart.
- **Differences from Python that remain:**
  - a `def` in executable content is a chart method in Python, while a
    `function` there is the run's own in H;
  - Python refuses `class`, `lambda` and `try`, a choice of its
    allow-list.
  
  Neither changes what a chart means for state.

#### H's refutation

A fresh agent checked H on 2026-12-03 (`refute4/`):

- **Confirmed break, fixed in step 4:** a script's `var` was a local copy
  written back in `finally`. A helper called in the middle of the script
  read the old value, and the write-back then overwrote what the helper
  had written: `var n = 5; bump()` ended at 5, where quickjs and Python give
  6. `spike9.mjs` gives 6 on node and bun with no copies.
- **Confirmed break, fixed in step 5:** `const f = () => count++` at chart
  level counted on a local copy (0, where quickjs gives 2), silently.
  Today refuses it with a warning, so H keeps a refusal.
- **Confirmed gap, fixed in step 5:** the engine reading cannot tell
  `class X {}` from `const X = class {}`. A class is now refused as a
  function value is, as Python's allow-list refuses `class`.
- **Plausible, addressed in step 6:**
  - a helper's `.then` callback ran with no session and dereferenced null;
  - the helpers object was shared and mutable.
- **Plausible, documented:** `let total = 0` in executable content, beside
  a `<data total>`, is the run's own, while quickjs reports a redeclaration.
- **No issue:**
  - remaking helpers from `toString`: recursion, `arguments`, default
    parameters, `extends` and `super`, a parameter shadowing a `<data>` id;
  - the proxy's read-only names;
  - copying refusing functions (`realm.js:137-166`).
- **The repository's charts are unaffected:**
  - across the 148 ECMAScript charts there are 8,825 top-level function
    declarations and 3 `var`s, all literals of 44 bytes or less;
  - there is no top-level `let`, `const` or `class`, no variable holding a
    function, and no async function or generator;
  - `policy.js` and `server-common.js` declare only functions, so a
    session costs 0 bytes more;
  - compiling takes 49 ms against 2.6 s, and attaching 2.7 ms against
    1.2 s.

### Option A: keep the meaning, make the analysis fast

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

### Refutation of option A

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

### Option B: as the design, with one context for each chart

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

### Option C: make quickjs the default

`"native"` is the maintainer's exception ("it's what most people will
expect"). Changing it moves every application's charts into the sandbox
and makes their values cross by CBOR. That is a larger change than either
option above, and it does not address the cost at compile time, which
applies to both datamodels.

### Option D: a script is a function body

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

### Earlier versions of decision 14

- **Every module suffix declares a module, in every datamodel, and the
  host imports it** (`.mjs`, `.py`, a table of suffixes core extends;
  `importModules` and `import_modules` filling the host's map from the
  declarations), with `.mjs` refused on QuickJS. Replaced when the
  maintainer framed the two kinds of chart: a runtime's chart is bespoke
  and its modules are the host's, so a declaration adds only a check at
  `chart_attach`, and the portable chart is the one that needs modules
  in the image.
- **QuickJS's datamodel takes a resolver in its config** and reads a
  module and its imports from files at `chart_attach`, through the
  loader hook. It worked in the spike, but it put a resolver beside the
  host, against both bindings' rule that a host has none, and an image
  was no longer self-contained: a restore read the files as they were
  that day.
- **The compile call compiles each module with QuickJS** and fetches its
  imports at compile time. The compiler would depend on a datamodel's
  engine, through a hook in its options; the maintainer keeps the
  compiler dumb.
- **The compiler parses imports itself:** a lexer of JavaScript in core,
  with dynamic `import()`, comments and strings to get right.
- **`ta:type="module"`,** an attribute in another namespace: possible
  (decision 14), and left out until a module needs what the suffix
  cannot say.

### The decisions offered before the principle

1. H: the Python binding's model in the native datamodel (recommended
   then).
2. Option A only: today's meaning, made fast.
3. G, D, E, or QuickJS as the default: each was refuted or cost more.

## Evidence

- Spikes, run on 2026-12-03 in a cloud container (x86_64 Linux, node
  22.23, bun 1.4.1). They are in the session's scratch directory and are
  not committed; each is under 40 lines and can be reproduced from this
  text:
  - `spike3.mjs` is option A.
  - `spike4.mjs` is `realm.js`'s `declarations`, copied and timed.
  - `refute/cmp.mjs` is the refutation's comparison.
  - `spike5.mjs` is the page design.
  - `spike6.mjs` is option D; `spike7.mjs` and `spike8.mjs` the session proxy and its cost.
  - `options/` runs every option on the same charts: `real.mjs` (the addon, native and quickjs), `mini.mjs` (prototypes), `scenarios.mjs`.
  - `refute3/` is G's refutation; `python/t.py` the Python binding's run.
  - `spike.mjs` and `spike2.mjs` are option B: the contexts' memory, a
    sloppy against a strict `with`, and the freeze.
- Code: the paths above, read at `e361833c`.
- W3C tests: `tinyactors-test/suites/w3c/irp/{301,302,303,304,452,456}`.
- Spike for decision 4, 2026-12-03, node 22.23.5 and bun 1.4.4, this
  session's scratch directory (`modules/spike.mjs`, about 30 lines, not
  committed). A module's functions were wrapped in a frozen object on
  the prototype of a per-chart scope constructor, in a `vm` context, and
  called from a strict expression inside `with (scope)`:
  - `this` was the evaluating session: one session's count moved and
    another's did not;
  - in a sealed scope, `this.nope = 1` threw a `TypeError` on both
    runtimes;
  - an async function's continuation still read the session after the
    evaluation ended (open question a);
  - a call took about 160 ns on node and 200 ns on bun, the function's
    own work included. The wrapper's share was not separated, so it is
    unverified.
- The refutation's spikes (`refute5/s.mjs`, `refute5/sloppy.cjs`, node
  and bun): the sealed scope's second `_event`, the silent sloppy write,
  `Object.preventExtensions` against `Object.seal`, a module named `Math`
  shadowing the global, an application-realm array written through
  `this`, and a class instance's methods losing their `this`.
- The revocable view (`modules/view.mjs`, node 22.23.5 and bun 1.4.4,
  2026-12-03): a sloppy write of an undeclared name was refused; `_event`
  was still defined again on the scope; an async function's write after
  its call threw a `TypeError` and left the session unchanged. A call
  through a new view cost 48 ns on node and 219 ns on bun, against 11 ns
  and 5 ns for a direct call, with no copying (decision 12). Reads
  through the view were not timed separately.
- Decision 8's tag (`modules/tag.mjs`, node and bun): an async
  function, a generator and an async generator, made in the application's
  realm or in a `vm` context, and a bound async function, each read their
  own tag; a plain function that returns a promise reads
  `[object Function]`.
- QuickJS modules (`docs/research/quickjs-session-globals/modules.c`,
  2026-12-03, clang 22 against a copy of the vendored quickjs-ng 0.17.0
  with `quickjs.patch`): a chart's module `pricing.mjs` importing
  `./tax.mjs` and `./util/round.mjs`, which imports `../tax.mjs` again,
  was loaded through `JS_SetModuleLoaderFunc2`, the hook reading an
  in-memory table as it will read the image's, with two calls of the
  hook, each import once, the names resolved relative to the importing
  file by the engine's default normalizer; a second chart declaring the
  same file made no call; a missing import refused with "could not load
  module 'charts/lib/missing.mjs'". With two session globals swapped in
  turn, a module function read 0 and 10, and wrote 1, 2 and 11, each
  session's own `tries`; a module-level counter counted both sessions'
  calls; an undeclared write threw a `ReferenceError`; a chart's write to
  `pricing.total` was ignored in sloppy code and a `TypeError` in strict;
  `JS_WriteObject` of a module function failed with "unsupported object
  class". What a restore does with module state was read from
  `datamodel_ecmascript.h`, not run.
- Cloudflare Workers and code generation: the web standards page and the
  compatibility flags of Cloudflare's documentation (read 2026-12-03),
  not tried on a Worker.
