# AGENTS.md: tinyscript

Tinyscript compiles strict JavaScript and erasable TypeScript through one
typed, optimized IR (`ta_ir`) into two backends: **register bytecode**
(`src/emit-bc.c` → `ta_run_bc`, the primary zero-JIT freestanding C11
interpreter) and **standard WebAssembly** (`src/emit.c`, for external WASM
hosts and inspection). See `docs/compiler.md` and `docs/ir.md`. The
repository root's `AGENTS.md` applies too; this file adds the project's
rules and how its plan is executed.

## Where the work is

- **Branch.** Tinyscript develops on `main`, as every project of this
  repository does (d-merge-main; the `tinyscript` branch keeps its
  history up to 2026-12-05 and takes no more commits). Land on `main`
  with `mise run land`, small and often: the maintainer follows
  progress in `PLAN.md`'s Plan table.
- **Outstanding work is `mise run work`** (`work/*.xml`, `work/README.md`):
  audits whose items each say the problem, the evidence, the solution and
  what done means, with a measure, a command that scans the tree and says
  whether the item is done. `mise run work` lists them by priority
  (`work/priorities.xml`) with each measure's value now; `mise run work
  --show ID` prints one; `mise run work --clear ID` clears one whose
  measure is met, in the commit that finishes it. A cleared item whose
  measure fails again is listed as REGRESSED and the task exits 1. Pick
  work from the first priority that has any. New work is a new item with
  a measure that fails today, never a note in a document.
- **`mise run modules`** prints the module graph: the calls between
  `src/`'s files against `work/modules.xml`, which says which module each
  file is in and which modules it may call. A new source file is placed
  in a module there, and a change adds no call the graph does not allow.
- **The plan is closed.** The specification's `<plan>` in
  `spec/tinyscript.xml` keeps the goals, decisions, gates, corpus, id
  blocks and the packets as the record of how Tinyscript was built: each
  packet is `done` at a commit, `moved` to the work items its `work`
  attribute names, or `dropped` with a `note`. `mise run plan` prints it,
  `mise run plan show <packet>` one packet's brief, and `PLAN.md`'s table
  is generated from it (`validate.xq` refuses a table that differs). No
  packet is added: outstanding work is an item.
- **Before a change is called done, and before an audit,** load the
  `avoiding-blunders` skill (`.agents/skills/avoiding-blunders` at the
  repository's root): the questions that catch the mistakes the audits
  found, and how to run the audits again.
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
- **Land with `mise run land -m <subject> [-m <body>] [path...]`**
  (`-F <file>` for the message, `--patch <file>` for a patch against the
  base, `--san` to add the sanitizers, `--no-push` to stop after the
  checks). It takes the workspace's change, the paths named or all of
  it, against its base; refuses editor and merge leftovers and build
  outputs, and files outside `tinyscript/` that are not named; applies
  the workspace's specification updates to origin's specification and
  regenerates `PLAN.md`'s Plan table; runs the build's `test-gates` (the
  lint, the specification, the grammars' totality, the test programs),
  `spec.valid`, the counted suites (the CLI cases, the embedding tests, the
  W3C suite, the transcripts, ...) and, with `--san`, the test programs and
  every CLI case under ASan and UBSan on a clean export of the resulting tree,
  printing one line per check; commits it on top of origin with the
  session's attribution lines appended, and pushes. When origin has
  moved, it applies the change again with three-way merges and checks
  again; a conflict stops it, for a `--refresh`. A push refused as not a
  fast-forward lands again; a network error is retried with backoff; it
  never forces. Then it moves the shared checkout and the workspace's
  base to the pushed commit. Land every working increment at once
  (d-push-often): a container can be reclaimed at any time, and work only
  in a workspace is lost with it. The coordinator's heavier checks (the
  full test262 run, Callgrind) run after the push; what they find is fixed
  forward.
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
- **Verification**, cheapest first: what `mise run land` runs, on every
  landing; the packet's own checks, rerun by the coordinator; the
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
  no names it runs every group, as land does.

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
