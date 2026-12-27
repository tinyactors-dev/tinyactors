# AGENTS.md: tinyscript

Tinyscript compiles strict JavaScript and erasable TypeScript through one
typed, optimized IR (`ta_ir`) into two backends: **register bytecode**
(`src/emit-bc.c` → `ta_run_bc`, the primary zero-JIT freestanding C11
interpreter) and **standard WebAssembly** (`src/emit.c`, for external WASM
hosts and inspection). See `docs/compiler.md` and `docs/ir.md`. The
repository root's `AGENTS.md` applies too; this file adds the project's
rules and how its plan is executed.

## Changing the compiler

- Resolve bindings once per source unit. For ESM, link module facts through imports and exports, preserving live bindings and cycles.
- Give each fact one producer. Carry value origins and call edges through the pipeline so scalar and shape analyses agree on who calls whom.
- Keep contracts, proofs and predictions distinct. A broken source annotation traps; a failed prediction takes the ordinary JavaScript path. Invalidate proofs when their assumptions change.
- Specialize built-ins by proven or guarded identity. An alias can name the same function; an unrelated method can have the same spelling.
- Lower source semantics once. Optimize shared IR by its operations and uses, then let each backend select legal instructions. Never depend on the last sequence a particular lowering happened to emit.

## Where the work is

- **Branch.** Tinyscript develops on `main`, as every project of this
  repository does (d-merge-main; the `tinyscript` branch keeps its
  history up to 2026-12-05 and takes no more commits). Land on `main`
  with `mise run land`, small and often: the maintainer follows
  progress in `PLAN.md`'s Plan table.
- **The plan is the specification's `<plan>`** in `spec/tinyscript.xml`:
  goals, decisions, gates, corpus, and packets. `mise run plan` prints
  where it stands, `mise run plan next` the packets that can start,
  `mise run plan show <packet>` one packet's brief. A packet is done when
  its checks pass; mark it `status="done" landed="<commit>"` in a commit
  after the one that landed it, and update `PLAN.md`'s table in the same
  commit (`validate.xq` refuses a table that differs from the plan).
- **The coordinator decides, and documents** (the maintainer,
  2026-12-04: "You make the decisions, just document them"). A packet
  that cannot meet its checks as written, two rules that conflict, or a
  gate that looks wrong is decided by the coordinator, who records it as
  a `<decision>` in the plan, with the alternatives and why this one won,
  and cites it from the packets it changes. Agents report such a choice
  to the coordinator; they do not decide it in passing. Recorded
  decisions are not reopened without new evidence, which the new decision
  names.
- **Decisions use the `tinyscript-decisions` skill**
  (`.agents/skills/tinyscript-decisions`): the project brief, the
  maintainer's principles in their own words, the precedents, and how an
  escalation is decided and recorded. The coordinator loads it for every
  question an agent escalates; an agent reads it before proposing options.
- **Public API changes and ADRs use the `api-design` skill**
  (`tinyscript/.agents/skills/api-design`): the evidence-first, adversarial
  seven-step process for designing public capabilities, boundaries, error
  states, and concise ADRs.

## Executing the plan

The design section "Executing the plan" of the specification is the summary;
these are the rules an agent follows (d-private-workspaces).

- **Each agent works in a private workspace,** never in the shared
  checkout: `mise run workspace <name>` exports origin/main beside
  the shared checkout into `<name>/` and records the commit it came from
  (its base) in `.workspace.json`. Edit, build and test there
  (`mise run test --build build/<name>`); nobody else writes in it, so
  there are no hunks to separate. `mise run workspace --refresh` moves
  the workspace's change onto the current origin, a three-way merge per
  file, leaving conflicts marked and listed; `mise run workspace` shows
  its base and its specification updates. The shared checkout is moved
  only by `mise run land`: never edit, build or commit in it.
- **Iterate with `mise run check --build build/<name>`** in the same private workspace. Run focused checks on the change you intend to push. For Tinyscript the full pass runs after pushing, rather than before each commit.
- **Land with `mise run land -m <subject> [-m <body>] [path...]`**. Land merges onto current origin/main, refuses junk and conflicts, validates specification updates, regenerates the plan table and pushes without forcing or rebuilding. `--no-push` previews the merge. A successful push does not mean the full suite passed.
- **Verify a batch with `mise run verify <commit>`** in a separate process on its pushed tip. The coordinator owns this run, reports failures and fixes them forward while workers continue. Add `--san` for ASan and UBSan. Use `land --full` when updating the count floor or when verification must block a particular push.
- **The specification changes only through `mise run spec:update
  <file.xq>`**, an XQuery Update applied with sxml to the workspace's
  `spec/tinyscript.xml`, validated against the schema and by
  `validate.xq`, `PLAN.md`'s table regenerated, and the file kept in
  the workspace's `.spec-updates/`. Land applies those files, in order,
  to origin's specification, so two packets' updates never conflict as
  text; it refuses a specification edited any other way. In element
  content a literal brace is written doubled (`{{`); `mise run spec:update
  --help` shows an insert and a replace.
- **The coordinator owns** `spec/tinyscript.xml`'s plan,
  `spec/tinyscript.xsd`, `spec/validate.xq`, `PLAN.md`, `README.md` and `mise/` (the
  build is `mise/lib/tinyscript/build.rb`). An agent whose code needs a
  change of the specification to validate (a module's `needs`, an API or intrinsic entry, a feature's
  text, the README's commands) makes it with `spec:update` in the same
  landing and lists it in its report. A new decision, id block, gate or
  packet, and any change to `validate.xq`, the schema or `mise/`, is asked of the coordinator first, exactly (old → new).
- **XML is handled only with sxml** (the maintainer, 2026-12-04): read it
  with XPath or XQuery, change it with XQuery Update or XSLT, validate it
  with `sxml validate`. Never Python, sed, awk or text tools on an XML
  file, and never a parser of another language. The specification is
  kept as sxml serializes it, so an sxml update changes only the lines it
  touches.
- **Numbered tables** (native-abi ids, intrinsic ids, opcodes) are
  assigned from the plan's `<id-blocks>` (d-id-blocks): a packet takes
  ids from its own block, and `mise run plan ids` shows each block's use
  and next free id; an unused id stays a gap. A new block is the
  coordinator's.
- **CPU:** at most three building agents at once on a four-CPU machine,
  each with at most two jobs; readers run beside them; the memory gate
  runs alone.
- **Verification**, cheapest first: the packet's own checks, rerun by the coordinator; the
  feature's slice of test262 with `mise run t262 <path...>`, which prints
  the new failures and the listed tests that pass against
  `test262/expected-failures.txt` (the list only shrinks: `--update`
  refuses to add a failure without `--allow-new`); outputs against
  QuickJS-ng on the corpus; `mise run callgrind:compare [ref]` on every
  change to the interpreter, the heap or built-ins, which flags a
  workload whose instructions moved more than 0.1 % against origin (such
  an increase is recorded with its cause, d-executor-cost, and
  g-instructions against QuickJS-ng always holds); a fresh reviewer given
  the diff and the spec entries it covers.

## Building

- `mise run build | test | spec | scxml-test | bench | callgrind`, each
  with `--build DIR`; `mise run build [goal...]` makes or runs any goal
  of the build (`Build::GOALS`). The build is Ruby,
  `mise/lib/tinyscript/build.rb`, on the root's `Toolchain`: the pinned
  clang 22 and llvm-ar (`Toolchain::Target.host`), never `cc` from PATH,
  and zig for the WebAssembly runtimes. A file is made again when an
  input is newer or its command changed; `CFLAGS` replaces `-O2 -g`, and
  `SXML` names the sxml binary.
- `mise run test` runs the lint, the specification's checks and
  `spec/grammar-totality.xq`, builds everything, and runs the CLI cases,
  the embedding, intl-host, regexp, IR and ESTree test programs, both
  sides of the host protocol's vectors and the AOT server.
- The library is freestanding C11 under `-Wall -Wextra -Werror
  -Wconversion -Wshadow -Wpedantic`.
- Generated files (`build/*.inc`, the parsers) come from the
  specification and the grammars; edit their sources, not them.

## Command-line tests

- **A test of the `tinyscript` tool is a case in `tests/cases/`**, an XML
  file per area validated by `spec/cases.xsd` (d-cli-cases): the case's
  files (a generated program is a `<repeat>`, not a shell loop), its
  commands, and what each must give (exit status, stdout, a part of
  stderr, disassembly lines and calls, two images' relation). Add a case
  to the file of its area, with an id and a description; no test is
  written in shell. A check the schema cannot express extends the schema
  with a new kind of expectation, general enough for other cases.
- `mise run cases` runs them all in parallel (`mise run test` does too),
  `--case ID` one, `--file F` one file; each failure is reported by id,
  with what was expected and what came. A case that fails on main is
  kept, marked `fails="..."` with the failure it shows; the runner
  reports it by name, and fails the run once it passes, so the mark goes.
- The case files are hand-written test data: they are written and edited
  as text, like source, keeping their CDATA sections, and the runner's
  schema validation is their check (sxml is for processing XML, and
  `spec/tinyscript.xml` keeps `spec:update`).

## Embedding tests

- **A test of the C API is a `static int name(regions memory)` in a group
  file of `tests/embedding/`** (`heap.c`, `compiler.c`, ...), listed in the
  group's XML of the same name (`heap.xml`), in the order it runs.
  `generate.xsl` makes the group's table from the XML; a test the XML does
  not list is an unused function, which the build refuses. A test that
  takes strings lists them as `<argument>`s under a name of its own
  (`embedding.xsd`). `suite.xml` orders the groups; a new group is a C
  file, its XML, and a line there.
- Helpers more than one group calls live in `support.c` and `support.h`;
  the rest stay static in their group.
- `./build/DIR/embedding-test heap compiler` runs only those groups; with
  no names it runs every group, as verify does.

## C rules

- **At most three parameters** per function, public or static; group the
  rest in a struct passed by pointer, called with designated
  initializers. Change a function in place; no `_ex` or `_v2` beside it.
- Public names start with `ta_tinyscript_`; internal ones with `ta_`.
- The library calls no allocator of its own: memory comes from caller
  buffers (`ta_tinyscript_buffer`) or from the allocator an embedder gives
  an executor, which session heaps grow and shrink through
  (d-session-allocator); a short buffer is a status, never a truncation.
- Constants are enums or `static const`, never `#define`.
- Strict mode is the default; a sloppy behaviour exists only as an
  SCXML exception that names its W3C test.

## Commits

Scope `tinyscript`: `feat(tinyscript): ...`, `fix(tinyscript): ...`,
`test(tinyscript): ...`, `docs(tinyscript): ...`; `!` for a breaking
change to the public API, with a body that says what a caller changes.
