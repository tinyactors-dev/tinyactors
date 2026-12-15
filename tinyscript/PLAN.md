# Plan

The plan is closed. **Outstanding work is `mise run work`**: the audits of `work/*.xml`, each
item with its problem, its solution and a measure that says whether it is done, most urgent
priority first; `mise run work --clear ID` clears an item once its measure is met.

This table is the record of the plan that built Tinyscript (`spec/tinyscript.xml`'s `<plan>`,
generated from it): each packet is done at a commit, moved to the work items `mise run plan
show PACKET` names, or dropped for the reason it gives.

<details>
<summary>Every packet and its status</summary>

| Packet | Status | What |
|---|---|---|
| p0-land | done (8ccad33a) | Tinyscript follows the repository's rules on its branch |
| p0-plan | done (c1f3d9b2) | The plan is part of the checked specification |
| p0-census | done (eebaa7e9) | Each feature carries its measured tier and frequency |
| p0-corpus-upstream | done (ad15261e) | The pinned projects become corpus programs |
| p0-transcripts | done (0f35b030) | Canned answers in XML, replayed by one driver |
| p0-corpus-blind | moved | Programs generated blind against vendored libraries |
| p0-corpus-charts | moved | Chart code as a corpus of its own |
| p0-test262 | done (af41fc2b) | test262 in strict mode, per feature |
| p0-bench | moved | One instruction gate over every workload |
| p0-memory | done (8b6964b0) | Bytes per session beside QuickJS |
| p0-corpus-real | done (fc3d08e468e5) | The real-code gate's inputs in the corpus |
| p0-split-builtins | moved | Each built-in in files of its own |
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
| p1-grammar-census | moved | The grammar gaps census 2 found, closed in tinyparse's standard grammars |
| p1-drivers | done (868b2b6b) | The protocol drivers generated from the spec |
| p1-tables | done (d05191d9) | Switches that are tables, generated |
| p1-lower-frame | dropped | The frame the lowering families share |
| p1-resolve | done (b1baf935) | A resolve pass over the tree |
| p1-lower-expressions | dropped | Expressions lowered from the tree |
| p1-lower-statements | dropped | Statements and control flow lowered from the tree |
| p1-lower-patterns | dropped | Patterns lowered from the tree |
| p1-lower-functions | dropped | Functions, closures, generators, async functions and classes lowered from the tree |
| p1-lower-modules | dropped | Modules and the entry's host forms lowered from the tree |
| p1-code-quality | moved | The lowering stays generated and data-driven, without arbitrary limits, and agents are told how |
| p1-summaries | moved | Functions compiled callees first, against summaries |
| p1-retire | done (37cea3938) | The token compiler removed |
| p1-estree | done (8cb62966) | The ESTree projection generated from a mapping in the spec |
| p1-baseline | moved | The new baseline: instructions and memory against QuickJS-ng |
| p1-interpreter-cases | moved | The interpreter's numeric cases generated from instruction semantics |
| p2-scripts | done (159bb009) | Scripts: statements at top level, and for...in |
| p2-modules | moved | Modules as published packages write them |
| p2-compiler-scale | moved | The compiler takes real files |
| p2-globals | done (b25af893) | Every built-in global is a first-class value |
| p2-native-coercion | done (5ac29f97) | Library calls coerce through guest code |
| p2-type-imports | done (7363b1db) | Type-only imports and declarations erased |
| p2-typescript | moved | Erasable TypeScript as libraries write it |
| p2-enums | done (ed3ed8ec) | TypeScript enums: their values as tsc emits them, their members as constants |
| p2-parameter-properties | done (40142b58) | TypeScript parameter properties, with defaults and beside destructured parameters |
| p2-cli-results | done (6c9dca27) | The command-line tool prints any result as JSON, raw text or flat lines |
| p2-cli-cases | done (fc9fdb2f) | The command-line tests are XML cases, run by one data-driven runner |
| p2-test262-scope | done (e1c466dd) | test262 skips what is out of scope or not yet planned by feature, and reports skips apart from failures |
| p2-bindings | done (c0cb5756) | Destructuring, spread, rest and default values |
| p2-generators | done (907a65c4) | Generators complete |
| p2-async | done (e689a796) | Promises, async functions and the job queue |
| p2-async-memory | moved | Native promises: a pending promise and an async generator at QuickJS's size and speed |
| p2-record-size | done (ff97881d) | A smaller ordinary object record |
| p2-library-ahead | moved | A compile parses each source once, and fast |
| p2-native-builtins | moved | Built-ins in C: native drivers for the ones that call guest code |
| p2-bytecode-backend | done (eecad00f) | Complete Backend A register bytecode and retire the stack WASM interpreter |
| p2-strings | done (0b2a2636) | Strings and templates complete |
| p2-collections | done (255cb4c4) | Array, Object and JSON complete |
| p2-classes | done (1affed2c) | Classes and errors complete |
| p2-control | moved | Iteration and exceptions complete |
| p2-library | done (638506cb) | Map, Set, Date, Math and Number complete |
| p2-regexp | done (7a729a08) | Regular expressions complete |
| p2-host-protocol | done (f1a31a362189f298153b8bd9cdc29f90906ea5a8) | Redesigned host protocol: notifications, async pipelining and binary payloads |
| p2-web-platform | done (33fea0693f03) | The pure web-platform APIs as built-ins |
| p2-dynamic-code | moved | eval, new Function, import() and tinyscript:compiler |
| p2-linked-parity | done (39330ed4) | Code compiled at run time is indistinguishable from code compiled ahead of time |
| p2-complete | moved | The complete tier |
| p3-datamodel | done (043887c8) | The SCXML adapter becomes a datamodel |
| p3-sessions | moved | Sessions after the datamodel: what p3-datamodel measured and left |
| p3-conformance-page | moved | A conformance section on the website: every test262 test browsable, run live in four engines, compared and timed |
| p4-compiler-refactor | moved | Ruthless compiler refactor for optimization and typehint-driven speed |
| p4-wasm-host | done (a24aca84) | External WebAssembly host backend (Backend B) and runtime linking ABI |
| p4-wasm-host-perf | done (acd5ccfc) | Eliminate wasm-host dispatch shim and interpreter-inside-WASM fallback |
| p4-wasm-merge | done (a24aca84) | Freestanding C11 single-module WebAssembly AOT merger (no wasm-merge or wasm-ld) |
| p4-release | dropped | Release artifacts and a release repository |
| p4-debug | moved | Debug info as WebAssembly DWARF, and images that carry their sources |
| p4-resumable-compile | moved | The compiler resolves imports through the host protocol, resumably |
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
| p6-strict-parser-modules | moved | Close all parser, RegExp literal, comment, dynamic-import, and module strict failures |
| p7-compiler-profile | done (039832485cd0171c6410e1d96260bb8b02c663fd) | Profile real libraries under Callgrind and lock compiler optimization targets |
| p7-temp-locals-and-opt | moved | Temp-local reuse, liveness regalloc, SCCP/GVN/LICM, inlining, and fixpoint summaries |
| p7-calling-convention | moved | Exact-arity stack-slice calls and monomorphic call/method/property inline caches |
| p7-typed-shapes | moved | Typed object shapes, guarded unboxed field/array loads, and TS hint propagation |
| p7-final-verify | moved | Full verification: 100% strict test262 and full benchmark sweep vs QuickJS-ng |

</details>
