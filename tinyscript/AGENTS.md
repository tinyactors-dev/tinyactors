# AGENTS.md: tinyscript

Tinyscript compiles strict JavaScript and erasable TypeScript to
WebAssembly and runs it on its own freestanding C interpreter. The
repository root's `AGENTS.md` applies too; this file adds the project's
rules and how its plan is executed.

## Where the work is

- **Branch.** Tinyscript lives on the `tinyscript` branch. Commit and push
  there (`git push origin HEAD:tinyscript`), small and often: the
  maintainer follows progress in this README's Plan table. Merging onto
  `main` is the maintainer's decision, later.
- **The plan is the specification's `<plan>`** in `spec/tinyscript.xml`:
  goals, decisions, gates, corpus, and packets. `mise run plan` prints
  where it stands, `mise run plan next` the packets that can start,
  `mise run plan show <packet>` one packet's brief. A packet is done when
  its checks pass; mark it `status="done" landed="<commit>"` in a commit
  after the one that landed it, and update the README's table in the same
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

## Executing the plan in one checkout

The design section "Executing the plan" of the specification is the summary;
these are the rules an agent follows.

- **One checkout, no worktrees.** Agents share it, so each owns the files
  its brief names and touches nothing else.
- **Build into your own directory:** `mise run test --build build/<name>`
  (or `make BUILD=build/<name> ...`). Never build into another agent's.
- **Commit only your hunks, from a private index.** Files are shared, so
  neither `git commit -- <paths>` (it takes the working copy, with other
  agents' edits) nor the shared index (it holds their staged hunks) is
  safe. Make a private index from HEAD (`GIT_INDEX_FILE=<tmp> git
  read-tree HEAD`), stage your hunks into it (`git apply --cached`, or
  `git add` for a file only you edited), check that `git diff --cached
  --name-only` lists only your paths, build that tree on a clean export
  (`git archive HEAD` with the staged files over it), and commit with
  `git commit-tree` and `git update-ref HEAD <new> <old>`: HEAD moves
  while you verify, and an index read from an older HEAD reverts what
  landed since, so the guarded update refuses when HEAD is no longer the
  one you built on; then read the index again from the new HEAD. Never
  `git add -A`, and never reset the shared index.
- **Commit and push every working increment yourself** (d-push-often):
  as soon as `make test` and the transcripts pass on a clean export of
  the commit's tree, commit it and push it at once with `git push origin
  <commit>:refs/heads/tinyscript` (retry a network error with backoff).
  A container can be reclaimed at any time, and work that is only in the
  shared tree or a local commit is lost with it, so prefer several small
  commits to one large one. The coordinator's heavier checks (sanitizers,
  W3C, the full test262 run, Callgrind) run after the push; what they find
  is fixed forward by a commit on top. Never force-push.
- **The coordinator owns** `spec/tinyscript.xml`, `spec/tinyscript.xsd`,
  `spec/validate.xq`, `README.md`, `Makefile` and `mise/`. An agent
  whose code needs a change of the specification to validate (a
  module's `needs`, an API or intrinsic entry, a feature's text, the
  README's commands) makes it in the same commit, `spec/tinyscript.xml`
  through an sxml XQuery Update applied to HEAD's copy, and lists it in its
  report. A new decision, id block, gate or packet, and any change to
  `validate.xq`, the schema, the `Makefile` or `mise/`, is asked of the
  coordinator first, exactly (old → new).
- **XML is handled only with sxml** (the maintainer, 2026-12-04): read it
  with XPath or XQuery, change it with XQuery Update or XSLT, validate it
  with `sxml validate`. Never Python, sed, awk or text tools on an XML
  file, and never a parser of another language. The specification is
  kept as sxml serializes it, so an sxml update changes only the lines it
  touches.
- **Numbered tables** (native-abi ids, opcodes, intrinsic ids) are
  assigned in the block the brief reserves; an unused id stays a gap.
- **CPU:** at most three building agents at once on a four-CPU machine;
  readers run beside them; the memory gate runs alone.
- **Verification**, cheapest first: `validate.xq` and the test task on
  every commit; the packet's own checks, rerun by the coordinator; the
  feature's slice of test262 against `test262/expected-failures.txt`,
  which only shrinks; outputs against QuickJS-ng on the corpus;
  Callgrind on every change to the interpreter, the heap or built-ins
  (an increase above 0.1 % is recorded with its cause, d-executor-cost,
  and g-instructions against QuickJS-ng always holds);
  a fresh reviewer given the diff and the spec entries it covers.

## Building

- `mise run build | test | spec | scxml-test | bench | callgrind`, each
  with `--build DIR`. The tasks run the Makefile with the root's pinned
  clang 22 and llvm-ar (`Toolchain::Target.host`), never `cc` from PATH.
  `SXML` names the sxml binary.
- The library is freestanding C11 under `-Wall -Wextra -Werror
  -Wconversion -Wshadow -Wpedantic`.
- Generated files (`build/*.inc`, the parsers) come from the
  specification and the grammars; edit their sources, not them.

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
