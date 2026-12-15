---
name: avoiding-blunders
description: Keep Tinyscript free of the mistakes its audits found, and run those audits again. Use before starting Tinyscript work (to pick it), before calling a Tinyscript change done, when adding a mechanism, a table, a helper, a module or a number to a document, and whenever asked to audit, review the design, take stock, or say what is outstanding. Works through `mise run work` and `mise run modules` in tinyscript/.
---

# Avoiding blunders

Tinyscript's outstanding work is data: `tinyscript/work/*.xml`, audits whose
items each carry a measure, a command that scans the tree and says whether the
item is done. Two commands read it, both run from `tinyscript/`:

| Command | Says |
|---|---|
| `mise run work` | every outstanding item, most urgent priority first, with its measure's value now and its target |
| `mise run work --show ID` | one item: problem, evidence, solution, done, measure |
| `mise run work --clear ID` | clears an item whose measure is met (`--reason TEXT` for one the maintainer decided against) |
| `mise run work --check` | the files are well formed: schema, ids, evidence paths and lines, the closed plan's pointers |
| `mise run modules` | the calls between `src/`'s modules, and the ones `work/modules.xml` does not allow |
| `mise run modules --edge 'FROM>TO'` | every function called on one edge |

`work/README.md` is the format. XML is read and changed with sxml only.

## Before starting

1. `mise run work`. Take an item of the first priority that has one, unless
   the maintainer named the work.
2. `mise run work --show ID`. Open each evidence ref. If the code no longer
   matches the problem, the item is stale: fix the item first.
3. Read the item's `after`. Those come first.

## Before calling a change done

Run `mise run work` and `mise run modules`, then answer these. Each is a
mistake an audit found in this codebase more than once.

1. **Is this a second way to do something the code already does?** Search for
   the first way before writing (`ast-grep`, `rg`). The audits found nine ways
   to continue a computation, fifteen call paths, eight payload walkers, seven
   string builders, five JSON scanners. A second mechanism is allowed only in
   the change that deletes the first.
2. **Does a fact come from the tree, or from scanning the text again?** After
   the parse, nothing reads source bytes to learn about the program.
3. **Is a status doing the work of control flow?** A function that returns
   UNSUPPORTED so its caller tries another path, or that is called again until
   it succeeds, hides a missing decision. Decide before the call.
4. **Did you add a row to a table kept by hand beside another table?** An
   opcode, a brand, a native, a session field: each is declared once and the
   rest generated. If there is no single declaration yet, say which work item
   makes one and add the row to every table in the same change.
5. **Does a magic number cross a language boundary?** A C enum value written
   as a literal in `builtins/*.ts` is a bug waiting for a renumbering.
6. **Is every input from outside checked where it enters?** An image, an
   offload, a host reply. A loader that checks less than the interpreter
   assumes is the worst kind of finding. State the trust model in the header
   when bytes are trusted on purpose.
7. **Is state changed before the step that can fail?** Clear a flag, queue a
   settle or delete an entry only after the last fallible call, or undo it.
8. **Is there a fixed bound a program can reach?** A `char[64]`, a cap of 512,
   a depth of 4096. Either it is a documented limit with the language's error
   (a RangeError, not a trap), or it grows.
9. **Does `mise run modules` show a new call outside the graph?** The heap
   calls no built-in; the interpreter calls a native through its descriptor;
   nothing below the host calls it; only `linked.c` calls the compiler.
10. **Do the documents still say what the code does?** A comment naming a
    retired mechanism, a doc describing a design that was not built, a number
    with no task that reproduces it. Fix the text in the same change.
11. **Did the measure move?** If the change was for an item, its measure meets
    its target; clear it in the same commit. If the measure moved without the
    problem being solved (the pattern was renamed, not removed), fix the
    measure, not the count.
12. **Did a kept property survive?** `mise run work --all` lists the `<keep>`
    entries. LOST is a regression, whatever else improved.

A finding you cannot fix now becomes an item (below), never a TODO comment and
never a note in a document. The tree has no TODO markers; keep it so.

## Recording a finding

Add an `<item>` to the audit file of its subsystem:

1. Verify it in the code. `verdict="confirmed"` means you read it; `suspected`
   means the item's first step is to show it.
2. Write the problem as what the code does and what follows for a caller or a
   maintainer; the solution as what stays and what goes; done as a fact.
3. Write the measure: an `sh` command run from `tinyscript/`, last output line
   an integer, no build. Count the mechanism that should go, or a test of a
   fixed name that should exist. Run it. Its value today is `baseline`, and it
   must not meet the target.
4. Give it a priority of `work/priorities.xml`. A wrong answer or unchecked
   input an embedder can reach is `fix-now`.
5. `mise run work --check`, then `mise run work --show ID`.

## Running the audit again

Do this before a release, after a large change lands, or when asked whether
the design is sound. It takes seven read-only auditors and a coordinator.

1. **Baseline.** `mise run work --all` and `mise run modules`. Note REGRESSED
   and LOST entries: those are findings already.
2. **Slices.** One fresh agent per slice, read-only, each told to read the
   code and not the plan, and to return findings with `path:line` evidence:

   | Audit file | Reads | Asks |
   |---|---|---|
   | `front-end.xml` | `compiler.c`, `binding.c`, `resolve.c`, `hints.c`, `lower-tree*.c`, `imports.c` | Does every fact come from the tree once? How many ways does lowering do one thing? |
   | `ir-backends.xml` | `ir*.c`, `emit-bc.c`, `emit.c`, `wasm*.c`, `image.c`, `prepare.c`, `linked.c` | Is the IR the one source of truth for both back ends? What does the loader not check? |
   | `execution.xml` | `interpreter.c`, `native.c`, `driver.c`, `visit-fast.c` | How many ways to call, to continue, to fail? |
   | `memory.xml` | `heap.c`, `object.c`, `property.c`, `value.c`, `offload.c`, `realm.c`'s state | Who knows a payload's layout? What is trusted? |
   | `host-boundary.xml` | `realm.c`'s replies, `promise.c`, `timers.c`, `wire.c`, `cbor.c`, `discovery.c`, `protocol/`, `datamodel/`, `tools/`, `include/` | Can a host reply be applied twice or half? How many value dialects cross? |
   | `library.xml` | `builtin-*.c`, `builtins/*.ts`, `intl-*.c`, `regex*.c`, `math.c` | How does a built-in meet guest code? What is written twice? |
   | `project.xml` | `spec/`, `mise/`, `docs/`, `README.md`, `bench/`, `test262/`, `tests/` | Does the record say what the code does? Is every number reproducible? |

   Each also answers: what here is right and must be kept, and why?
   `architecture.xml` is the coordinator's, from `mise run modules`;
   `carried.xml` holds what the closed plan's packets still owed.
3. **Verify.** The coordinator re-reads the strongest claim of each report in
   the code before recording anything. An auditor's count is a claim until a
   command prints it.
4. **Record.** Each auditor writes its findings into its file as items with
   measures that fail today (`work/README.md`), keeping items that are still
   true and their ids, updating evidence lines that moved, and adding
   `<keep>` entries. An item that is no longer true is cleared with its
   measure met, never deleted, so a regression is seen. Update the audit's
   `date` and `commit`.
5. **Graph.** `mise run modules`. A new edge outside the graph is a finding.
   If the ideal graph itself was wrong, change `work/modules.xml` and say why
   in the commit.
6. **Priorities.** Re-read `work/priorities.xml`. Reorder only with the
   maintainer's word; add a priority only when a class of work fits none.
7. **Report.** Answer the maintainer in this order: what is wrong and
   reachable today; the few moves that remove the most mechanisms; what is
   sound and stays. Then `mise run work` is the list.

## Clearing

- Clear in the commit that finishes the item: `mise run work --clear ID`
  records the date, the commit and the measure's value.
- `--reason` is for an item the maintainer decided against. The reason is the
  maintainer's, in a sentence.
- Never edit `<cleared>` by hand, never raise a target to pass, never delete
  an item to shorten the list.
