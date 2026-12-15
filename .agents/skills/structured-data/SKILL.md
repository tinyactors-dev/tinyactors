---
name: structured-data
description: Works with structured data and bulk code transformations using sxml (XQuery 4.0, XSLT 4.0, XSD 1.1, Schematron, JSON, and built-in Tree-sitter parsing) and ast-grep (structural code search, renames, and rewrites). Use when inspecting, modeling, validating, querying, or transforming XML, JSON, schemas, specs, or source ASTs, or when rewriting or renaming code across multiple call sites or files instead of writing ad-hoc Python or regex scripts.
---

# Structured Data and Structural Code Edits

Use `sxml` for structured data and Tree-sitter AST extraction, `ast-grep` for bulk code search and rewrites, and `edit_file` for targeted single-file edits. Never write throwaway Python (`python3 -c`, `re.sub`, `str.replace`), `grep`, or `sed` scripts to parse or rewrite XML, JSON, or source code.

Both tools are pinned in the repository root `mise.toml`. Invoke them through `mise exec -- sxml` and `mise exec -- ast-grep`. If a pinned tool is missing in your environment, run `mise install` instead of falling back to Python.

## Tool choice

- **XML, XSD, XSLT, XQuery, specs, site pages, JSON-to-XML, code-to-data extraction:** `mise exec -- sxml` (`xpath`, `xquery`, `transform`, `validate`, `check`).
- **Structural code search, renames, argument-list refactors, bulk rewrites, lint rules:** `mise exec -- ast-grep` (`run` for one-off queries/rewrites; `scan` and `test` for YAML rules).
- **Small targeted edits to one non-XML source file:** `edit_file`.
- **Updating `tinyscript/spec/tinyscript.xml`:** always write an `.xq` XQuery Update file and apply it with `sxml xquery --context-item=spec/tinyscript.xml --force --output=spec/tinyscript.xml <file.xq>`, then validate (never edit `spec/tinyscript.xml` directly).

## Step-by-step workflow for structured data

1. **Discover the shape first.** Query the document or source tree directly instead of guessing or running `grep`/`head`.
   - XML/XSD/XSL: `mise exec -- sxml xpath --context-item=FILE 'distinct-values(//*/name())'`
   - JSON: `mise exec -- sxml xquery --param=p=FILE --expression='declare variable $p external; map:keys(json-doc($p))'`
   - Source code (C, JS, TS, Python, Go, HTML, CSS, JSON, Markdown): parse into XML with `tree-sitter:parse(file:read-text($path), "c")` under `--allow-file-access`.
2. **Model invariants in a schema.** Before writing consumers or generators, encode allowed elements, required attributes, enums, and value bounds in XSD 1.1 (`*.xsd`) and cross-element rules in Schematron (`*.sch`) or a semantic validator (`validate.xq`). Check with `mise exec -- sxml validate --schema=SCHEMA.xsd DATA.xml`.
3. **Query, update, and emit outputs structurally.**
   - Read/aggregate/filter: `sxml xpath` or `sxml xquery` (`--method=xml|json|csv|text|html`).
   - Edit XML in place cleanly: XQuery Update (`copy $d := . modify (...) return $d`) with `--force --output=FILE` (for `tinyscript/spec/tinyscript.xml`, a pure updating expression; `tinyscript/AGENTS.md`).
   - Generate code, docs, or HTML: XSLT 4.0 via `sxml transform --force --output=OUT SHEET.xsl DATA.xml`.
4. **Refactor code structurally with `ast-grep`.**
   - Preview matches first: `mise exec -- ast-grep run --lang c -p 'old_fn($A, $B)' path/`
   - Preview rewrite diff (dry run): `mise exec -- ast-grep run --lang c -p 'old_fn($A, $B)' -r 'new_fn(&(args){$A, $B})' path/`
   - Apply in place once the diff is right: add `-U` (`--update-all`).
   - Turn recurring code invariants into YAML rules under `mise/ast-grep/rules/` or `<project>/tools/lint/rules/`.

## Gotchas observed in this repository

- **Do not write Python bracket parsers or `re.sub` loops to refactor C call sites.** A 3-parameter struct refactor or symbol rename across 40 call sites is one `ast-grep run --lang c -p ... -r ... -U` command, not 13 Python scripts.
- **Do not pipe `sxml transform` through `sed` to drop `<?xml version="1.0"?>`.** Put `<xsl:output omit-xml-declaration="yes"/>` in the stylesheet or `--method=text` for codegen.
- **Double literal braces inside XQuery element constructors.** Inside `<el attr="...">` in XQuery, `{` opens an enclosed expression; write `{{` and `}}` for literal braces (for example when updating XSLT that emits C struct initializers).
- **Do not use `sxml` to serialize bare attribute nodes.** `sxml xpath` / `sxml xquery` raises `SENR0001` on raw attributes; convert to strings with `! string(.)` or `string-join(..., ", ")`.
- **Use `json-doc($file)` in `sxml xquery` instead of Node/Python JSON-to-XML scripts.** See `tinyscript/spec/import-mdn.xq` for the repo's reference pattern.
- **Pass `--allow-file-access` when calling `file:*` functions** (`file:read-text`, `file:list`) alongside `tree-sitter:parse`.

## Reference files

Read the reference that matches your task:

- **XQuery 4.0, XQuery Update, XSLT 4.0, XSD 1.1, Schematron, JSON ingestion, and repo examples:** read `reference/sxml-workflows.md`.
- **Parsing C/JS/TS/HTML/CSS/Python/Go/JSON/Markdown code as XML with `tree-sitter:parse` in `sxml`:** read `reference/tree-sitter-in-sxml.md`.
- **Structural code search, metavariables, bulk `-r`/`-U` rewrites, and YAML lint rules with `ast-grep`:** read `reference/ast-grep-rewrites.md`.
