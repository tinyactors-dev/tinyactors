# For the maintainer: the tinyactors packages

As of 2027-01-02: `libtinyactors` is at 0.7.0, `@tinyactors/node` and
`@tinyactors/wasm` at 0.6.1, and `tinyactors` (Python) at 0.5.2. Both
bindings pass the suite on every datamodel, the browser package shares
Node's API, and the ADR 0022 work packets are all done. This page lists
what waits for the maintainer now. The decision history is in
[log.xml](log.xml) (edit it with `tools/planxml.py`).

## Open decisions

### 1. The next releases

**Question:** release the commits since the last tags, and with which
versions?

- **Core:** 22 commits since `v0.7.0` (2026-12-10): fixes from
  2026-12-14 to 2026-12-27 (migration, snapshot and hibernate refusals,
  chart and layout limits, notifications, `<data>` initialization), the
  2026-12-18 layout and memory work, and `scxml.send.type` on
  `scxml.sent`.
- **`@tinyactors/node` and `@tinyactors/wasm`:** 7 commits since `v0.6.1`
  (2026-12-13): the 2026-12-18 memory docs, and fixes from 2026-12-27
  (`addImage` refusal room, store retries, an `Actor` of another host or a
  duck-typed `{id}` is refused; pass session ids across a restore).
- **`tinyactors` (Python):** 6 commits since `v0.5.2` (2026-12-13): the
  2026-12-18 memory docs, and fixes from 2026-12-27 (`Actor` host-scoped,
  refusal text, and `async def` handlers and store methods refused).
- **Breaking changes** among them need their Upgrading text: the binding's
  `Actor` belongs to its host and a restore takes session ids; Python
  refuses `async def` handlers and store methods.
- **What to do:** decide the versions, write each changelog with the
  **release-changelog skill** (root `AGENTS.md`, "Releases and
  changelogs"), then publish with `mise run release` (each project's
  roadmap, "Tasks").

### 2. Core requests and defaults still open

- **The null datamodel and an unknown datamodel**
  [l-p2-docs-review-null-datamodel, l-coord-p2-docs-maintainer]: a chart
  without a `datamodel` attribute compiles and evaluates nothing, and
  `datamodel="xpath"` is refused at `addImage` without a reason.
  Recommended: core gives a compile warning for expressions on the null
  datamodel, and a diagnostic that names an unknown datamodel.
- **`ta_pool_name`** [l-p1-loop-request-pool-name]: add it beside
  `ta_status_name`, so the two packages drop their six messages each and
  Python can name the pool instead of printing its number.
- **The actor's name in `actor.get`** [l-p2-docs-review-wishes]: the
  typed methods, `Address.toJSON`, `onDone`/`onError`/`actor.done` and
  `ask` are built; the actor's name in `actor.get`'s result is not
  (`requests.md` lists session, segment, chart, parent, mailbox,
  invocations, timers, timersPending).
- **A resolver that names its document** [l-p3-shapes-resolved-name]:
  both bindings' resolvers return text only, so a `src` inside
  `orders/payment.scxml` resolves against the root. Core's
  `ta_resolve_result.source.name` exists; recommended: a resolver returns
  text or `{name, text}` in both bindings.
- **A clock that a chart can read** [l-p4-examples-jobs-chart-clock]: a
  chained delayed send drifts by its latency. Recommended: keep SCXML's
  relative delays; if a clock is wanted, put it under `_x` (for example
  `_x.now()`, the host's clock, which a `SimulatedClock` moves too).
- **DWARF in core's wasm release modules**
  [l-p5-design-release-wasm-debug]: `tinyactors_runtime.wasm` and
  `tinyactors_datamodel_ecmascript.wasm` carry `.debug_*` sections from
  the libc build. Recommended: link them with `-Wl,--strip-debug` in
  `mise/lib/c_release/build.rb` at core's next release.

### 3. Limits of the wasm package

- **memory64** [l-p5-design-memory64]: wasm32 caps linear memory at
  4 GiB, about two million actors. Recommended: do not build for memory64
  until every engine of the floor runs it (Safari has not shipped it);
  document the limit. Past two million actors, `@tinyactors/node` is the
  answer.
- **A simulated time past 2^53 ns (104 days)** [l-p5-api-clock]: it
  crosses the wasm host as a double of nanoseconds, so the host's time is
  rounded; `clock.now` and `increment` keep the exact BigInt. Recommended:
  when the clock moves, write its exact uint64 into the host's state (one
  call per `increment`, nothing per advance).

### 4. Changelog tooling

- **Removed names across moved declaration paths**
  [l-release-changelog-removed-names]: napi's 0.3.0 delta had no Removed
  part because 0.2.0's declarations lived at
  `tinyactors-core/bindings/node/index.d.ts`; Python has no API delta
  (`api_files` is empty in `mise/lib/changelog/components.rb`). Proposed:
  let a component name its earlier declaration paths (or follow git
  renames), and name Python's API. Not done.

## Open issue

- **The wasm scale test flakes** [l-wasm-scale-flake]: about one run in
  three fails an operation under a microsecond near its 1.5x bound
  (`migrate` 1.54x, `terminate` 1.64x), passing on rerun.

## Work left undone

- The next releases above.
- Release packaging of the browser package is done (it ships with
  `@tinyactors/node`); PostgreSQL and other languages remain under the
  root `ROADMAP.md`'s "Decided later".
- Run-time fetching (`TA_EFFECT_REQUEST` is answered in C with
  `TA_ERROR_INVALID`; root `ROADMAP.md`, "Decided later").
- The chart builder of the application layer, which waits for the direct
  layer to expose `ta_xml_writer`.
- The core requests, the wasm limits and the changelog gap above.
- Bun's resident memory with the wasm module, about 700 B an actor above
  the addon's at 10,000 actors, is not explained (l-p5-design-retire).
- The wasm package's value messages cite `docs/values.md`, which that
  package does not ship.
- `tinyactors-napi/test/addon.test.mjs` can find a platform package in a
  `node_modules` above `tmpdir()` (found 2027-01-02 with
  `/tmp/node_modules/@tinyactors/node-linux-x64`); its temp tree should
  not inherit an ancestor's `node_modules`.
