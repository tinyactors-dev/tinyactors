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
  history up to 2026-12-05 and takes no more commits). Work in the
  checkout, on `main`, as the repository's root `AGENTS.md` says: commit
  each small working increment after `mise run test` passes, and push it
  at once (d-land-retired; a container can be reclaimed at any time).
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

- **There is no landing tool** (d-land-retired): `mise run land`,
  `mise run workspace` and `mise run spec:update` are removed. A change
  is a commit on `main` that passes `mise run test` here and the tests
  the root's table names, with the root's `mise run check-acronyms`.
  Rebase, never merge; never force. The heavier checks (the full test262
  run, Callgrind, the sanitizers) run after the push; what they find is
  fixed forward. The counted suites of `tests/counts.txt` are
  `mise run counts`: a clean export of HEAD, every gate and count, each
  count beside the file's; it fails on one that got worse, and `--write`
  records one that got better. Run it between the moves of the rework
  (`work/README.md`, "The rework, and its checkpoints"), not per commit.
- **The specification changes only through an XQuery Update**, a file
  holding a pure updating expression, applied with
  `sxml xquery --context-item=spec/tinyscript.xml --force
  --output=spec/tinyscript.xml <file.xq>`, then validated
  (`sxml validate --schema=spec/tinyscript.xsd spec/tinyscript.xml` and
  `sxml xquery --context-item=spec/tinyscript.xml spec/validate.xq`,
  which `mise run test` runs too). In element content a literal brace is
  written doubled (`{{`). A change of a packet's status regenerates
  `PLAN.md`'s table with `spec/readme-table.xq`.
- **The coordinator owns** `spec/tinyscript.xml`'s plan,
  `spec/tinyscript.xsd`, `spec/validate.xq`, `PLAN.md`, `README.md` and `mise/` (the
  build is `mise/lib/tinyscript/build.rb`). An agent whose code needs a
  change of the specification to validate (a module's `needs`, an API or intrinsic entry, a feature's
  text, the README's commands) makes it with an XQuery Update in the same
  commit and lists it in its report. A new decision, id block, gate or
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
- **Verification**, cheapest first: `mise run test`, on every commit;
  the work item's measure (`mise run work --show ID`); the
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
  `spec/tinyscript.xml` is changed by XQuery Update).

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
