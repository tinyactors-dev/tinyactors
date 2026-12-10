# AGENTS.md

Portable, embeddable SCXML interpreter + cooperative actor-system VM in C.
Read `docs/architecture.md` before changing runtime code; `docs/layout.md`
lists where things go. How an embedder uses the core is
`docs/embedding.md`; the contract of each host call is `docs/boundary.md`.

## Commands (all via mise)

The repository root's AGENTS.md applies too: tasks are Ruby file tasks in
`mise/tasks/`, and the build goes through the root's pinned toolchain
(`mise/lib/toolchain/`). `mise/core.rb` lists the layers, the test
programs and the builds (`dev`: ASan/UBSan at -O1; `release`; `wasi`).

- `mise install` (at the root) installs the pinned toolchain.
- `mise run build` builds every layer, test program and tool
  (`build/dev/lib`, `build/dev/bin`); `--release` builds `build/release`.
- `mise run test` builds and runs every test program, then `lint`,
  `check:freestanding`, `api --check` (after `amalgamate`), `wasm:test`,
  `conform`, `check:wasm`, `run:schema` (the run protocol's JSON
  Schema and the schema generator's fixtures against json_schemer, pinned
  in `tools/tinyactors/schema/Gemfile.lock`) and `run:conform` (the
  conformance suite against `tinyactors run`, through
  `tests/conform/run_adapter.rb`, a client of its JSON-RPC run as a
  binding) and `layout`; `--full` adds `torture:test` and `check:cross`. Each also runs on its own.
- `mise run check:freestanding` must pass for any change under
  `src/{base,image,core,system}`; `mise run check:wasm` builds the tests for
  wasm32-wasi and runs them under wasmtime.
- `mise run conform` runs the conformance suite (`../tinyactors-test`:
  protocol vectors, scenarios, the W3C IRP suite) against `ta-conform`
  (`tools/conform/`), core's reference implementation of the suite's
  driver protocol: on quickjs in both realms, and W3C on the tests'
  datamodel, but for the tests `tests/support/datamodel_test_w3c_skip.txt`
  names. Every case must pass. A change to `docs/driver.md` changes
  `ta-conform` in the same commit.
- `mise run lint` runs every ast-grep rule in `tools/lint/rules/` over the
  C sources, after their tests in `tools/lint/tests/` (always invoke
  `ast-grep`, never `sg`, which is shadow-utils' group tool in orbs). A new
  rule file is picked up without editing a list:
  - `no-retired-abbreviations`: names are whole words;
  - `at-most-three-parameters`: a public function takes at most three;
  - `buffers-are-ta-buffer`: bytes cross the public API as `ta_bytes`, a
    `ta_bytes *` view (its owner and lifetime stated), or `ta_buffer *`,
    not a pointer and a length (ADR 0009, decision 8; ADR 0010).

  The last two are written with utility rules in `tools/lint/utils/`
  (`four-or-more-parameters`, `bytes-as-pointer-and-length`), which the
  bindings' rules of the same names use for all of their C
  (`tinyactors-napi/sgconfig.yml`, `tinyactors-cpython/sgconfig.yml`):
  a change to a utility changes their lint too, so run their
  `mise run lint` with it.
- `mise run torture` opens the torture chamber with its dashboard.
- `mise run layout` answers what one more actor, message and delayed send
  costs in a segment's region, read from the debug information of the
  `debuginfo` build (release flags, `-g -fdebug-macro`); `--all` adds the
  other capacities, `--types` and `--members` the region's types as the
  compiler laid them out. It checks each pool's cost against
  `ta_system_layout` (`tools/layout/layout.c`) and fails when they differ:
  a change to `carve()` (`src/system/system.c`) changes the task's `COSTS`
  in the same commit. `--json` prints the numbers (`build/debuginfo/layout.json`)
  for other programs. `ta-layout FILE NAME=VALUE...` prints the region of
  a segment of an image (or an `.scxml` document) at the capacities given,
  named as the host config's `system` map names them; it calls only public
  functions of core's amalgamation, so a binding builds it from
  `tools/layout/layout.c` beside its extension.
  It also checks the region's description
  (`src/system/region_layout.c`, whose id a snapshot carries and a restore
  compares) against the same debug information: a change to a region type
  changes that table in the same commit.
- `third_party/quickjs-ng` is the pinned QuickJS-ng release plus
  `third_party/quickjs.patch`, which `mise run vendor-quickjs` applies:
  never edit or format the tree by hand. A change to QuickJS is a change
  to the patch, vendored again by the task, which fails when a hunk does
  not apply. The patch is ours: it is not sent upstream.

## Hard rules

- **Load the `writing-c` skill (the root's `.agents/skills/writing-c`)
  before writing or changing any C here**, sources and tests alike.

- `src/base`, `src/image`, `src/core`, `src/system` are **freestanding**:
  only `<stddef.h>`/`<stdint.h>` and project headers. No libc, malloc, threads,
  clock, filesystem, recursion, or blocking.
- Layer direction: base ← image ← core ← system; base ← image ← compile;
  runtime depends on system/compile. Never the reverse.
- No pointers stored in mutable system memory: u32 indices, generation
  handles, or self-relative offsets (`ta_pointer_add`). Region must stay
  relocatable by `memcpy`.
- **Region memory is fixed at `ta_system_init`, and nothing allocates
  during a run.** The system never allocates region memory after init:
  new capacity is a new config field carved by the shared layout function
  (measure mode + real mode), and a bigger region is a new block its
  caller allocates and moves it into (`ta_system_relocate`). Outside a run
  the system may write an output through an allocator its caller passes,
  never one of its own: `ta_actor_write_hibernation` and
  `ta_actor_write_export` (`src/system/hibernate.c`) write in one pass into
  a `ta_output` (`src/base/output.h`) that grows through the host's
  allocator (`host_output`, `blob_scratch` in `src/host/host.c`). They
  refuse inside their system's run (`in_call`), and the host takes those
  outputs only outside a run and before it opens the guard
  (`TA_ASSERT(!host->running)`), so a datamodel calling back cannot reach
  them. The public `ta_actor_hibernate` / `ta_actor_export` pass no
  allocator: they fill the caller's `ta_buffer` or report the length it
  needs.
- **No tombstones in fixed-capacity hash tables.** A region's indexes
  (`sessions`, `names`, `invocations`) never rehash under steady-state
  churn, so a tombstone would permanently consume an empty slot until
  misses scan the whole table. Every fixed-capacity open-addressed table
  deletes by backward shifting, and its unit test asserts zero residue
  after churning past its capacity.
- Public ABI (`include/tinyactors/`): fixed-width ints, `uint32_t` instead of enums
  in structs, `uint32_t size` first in extensible structs, no callbacks except
  the datamodel vtable. Update `tests/unit/test_headers.c` ABI checks when
  touching it.
- Scheduler yields must never change SCXML-observable state (`_event`,
  queue order). Only semantic transitions touch `instance.current_event`.
- Every building block gets a unit test in `tests/unit/`.
- A default lives in one place: `ta_system_config_normalize`
  (`src/system/system.c`) for a system's config, `ta_otlp_config_normalize`
  (`src/otlp/otlp.c`) for an encoder's. The host fills its copy of the
  config with them at `ta_host_create` (the effective config, which
  `host.config` answers) and reads values from there; never write a
  default again elsewhere, and never test a field for 0 to apply one.
- A rarely called host operation is a method answered through `ta_host_post` (ADR 0011): follow
  "Adding a method" in `docs/requests.md` for what belongs there and how.
  Its reply and every notification are effects, handed out by a take.
- **What the host hands out lives until `ta_host_effects_ack`** (ADR 0012):
  effects and their fields (`TRACEPARENT` included) and every output a
  caller takes while handling a batch. An output never moves or ends
  before the ack, however many calls come between; a take never widens
  an open batch; `ta_host_run` refuses while one is open. Snapshots and
  `environment->error` fill the caller's `ta_buffer`; a datamodel's
  outputs live until its next call. A change to a call's phase, product,
  owner, end or refusal updates its row in `docs/boundary.md` ("The
  contract, per call") and `docs/embedding.md` in the same commit.
- Code free of any language's API that every binding needs (a handle
  table, a status's name) is in base and public (`ta_table`,
  `ta_status_name`; ADR 0012), never written again in a binding.
- Bytes that cross the API (requests, configs, values) are
  fixed by the protocol vectors in `../tinyactors-test/suites/protocol/`
  (its README.md): a
  change to them changes a vector, and every binding follows it.
- A change a binding must follow (a call, an effect, a method, the config)
  updates `docs/embedding.md` (how every embedder uses the core) and the
  binding guide, `docs/bindings.md`, in the same commit.
- Names are whole words (docs/layout.md, "Naming"): the product is
  `tinyactors` (`<tinyactors/system.h>`, `libtinyactors_<layer>.a`), `ta_` /
  `TA_` is the only short prefix, files carry no prefix, internal includes are
  path-qualified (`"base/pool.h"`). Retired abbreviations (`len`, `buf`, `dm`,
  `fx`, `n_<things>`, …) fail `mise run lint`.
