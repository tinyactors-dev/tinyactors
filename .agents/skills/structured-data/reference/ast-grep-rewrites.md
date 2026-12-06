# Structural Code Search, Bulk Rewrites, and Lint Rules with ast-grep

Use `mise exec -- ast-grep` (pinned in root `mise.toml` as `0.45.3`) for structural searches, symbol renames, signature migrations, and bulk rewrites across C, JavaScript, TypeScript, Ruby, Python, and other languages. Never write inline `python3` `re.sub` or `str.replace` scripts to refactor code.

## Core commands

- **Search:** `mise exec -- ast-grep run --lang <lang> -p '<pattern>' <paths...>`
- **Preview rewrite (dry run, prints diff without writing):**
  `mise exec -- ast-grep run --lang <lang> -p '<pattern>' -r '<rewrite>' <paths...>`
- **Apply rewrite in place:** add `-U` (`--update-all`).
- **Debug how a pattern parses:** add `--debug-query=cst` or `--debug-query=ast`.
- **Run project lint rules:** `mise exec -- ast-grep scan` (reads `sgconfig.yml`).
- **Test lint rules:** `mise exec -- ast-grep test`.

## Metavariables

- `$NAME` — matches one single AST node (identifier, expression, statement, type) and captures it for `-r`.
- `$$$ARGS` — matches zero or more nodes (argument lists, parameter lists, statements).
- `$_` / `$$$_` — wildcard without capture (reuse freely without requiring equal matches).
- Repeating `$NAME` in a pattern enforces identical AST nodes (`$X == $X`).

## Practical C refactoring patterns (tested on this repo)

### 1. Find every call site of a function regardless of line wrapping or whitespace
```sh
mise exec -- ast-grep run --lang c -p 'ta_record_at($S, $ID)' tinyscript/src/
```

### 2. Pack extra arguments into a compound-literal struct (3-parameter C rule)
Preview first:
```sh
mise exec -- ast-grep run --lang c \
  -p 'ta_foo($STATE, $A, $B, $C)' \
  -r 'ta_foo($STATE, &(ta_foo_args){$A, $B, $C})' \
  tinyscript/src/
```
Apply when the diff looks clean:
```sh
mise exec -- ast-grep run --lang c \
  -p 'ta_foo($STATE, $A, $B, $C)' \
  -r 'ta_foo($STATE, &(ta_foo_args){$A, $B, $C})' \
  -U tinyscript/src/
```

### 3. Rename a function or struct field structurally (won't corrupt comments or substrings)
```sh
mise exec -- ast-grep run --lang c -p 'ta_old_helper($$$ARGS)' -r 'ta_new_helper($$$ARGS)' -U tinyscript/src/
mise exec -- ast-grep run --lang c -p '$OBJ->old_field' -r '$OBJ->new_field' -U tinyscript/src/
```

### 4. Rewrite a macro or helper call into a different API shape
```sh
mise exec -- ast-grep run --lang c \
  -p 'ta_search_call($B, $INTR, $ARGS, $N)' \
  -r 'ta_ir_call_intrinsic($B->ir, (ta_ir_call_intrinsic_fields){.intrinsic = $INTR, .operands = $ARGS, .count = $N})' \
  -U tinyscript/src/protocol.c
```

### 5. Match by AST node kind (`-k` / `--selector`) when a fragment is not a standalone expression
```sh
mise exec -- ast-grep run --lang c -k 'function_definition' tinyscript/src/object.c
```

## Codifying permanent checks as YAML rules

This repository enforces build portability and C API rules with `ast-grep` YAML rules rather than regex checks. Read existing rules before writing new ones:
- Root portability & C checks: `sgconfig.yml`, `mise/ast-grep/rules/*.yml`, `mise/ast-grep/tests/*.yml` (run via `mise run check-portability`).
- Core C API lint rules: `tinyactors-core/tools/lint/rules/at-most-three-parameters.yml`, `tinyactors-core/tools/lint/rules/buffers-are-ta-buffer.yml`, `tinyactors-core/tools/lint/rules/no-retired-abbreviations.yml`.

## Safety checklist for bulk rewrites

1. Always run without `-U` first and inspect the printed diff.
2. Scope `<paths...>` to the directories you own (especially when other threads work in parallel).
3. Run `git diff --stat` and the component's build/lint/test suite (`mise run test` or `mise run land --fast`) after applying `-U`.
