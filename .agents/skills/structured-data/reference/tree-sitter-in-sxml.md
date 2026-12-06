# Parsing Source Code as XML with Tree-sitter in sxml

`sxml` embeds Tree-sitter grammars directly inside XPath 4.0 and XQuery 4.0 via `tree-sitter:parse` and `tree-sitter:languages` (namespace `urn:sxml:tree-sitter`, pre-bound to prefix `tree-sitter`). Use this whenever you need to extract structured facts, tables, declarations, or metrics from source code across files instead of writing regex parsers in Python.

## Built-in languages

Verify available languages in the pinned `sxml`:
```sh
mise exec -- sxml xpath 'string-join(tree-sitter:languages(), ", ")'
```

`sxml 0.5.0` ships with 11 built-in grammars:
`c`, `css`, `go`, `html`, `javascript`, `json`, `markdown`, `markdown_inline`, `python`, `tsx`, `typescript`.

Load an additional grammar shared library when needed with `--code-language=LIBRARY` (repeatable).

## Discovering the syntax tree of a snippet

Parse a short snippet first to see exact Tree-sitter element and `@field` names:
```sh
mise exec -- sxml xquery --expression='tree-sitter:parse("int add(int a, int b) { return a + b; }", "c")'
```

Every Tree-sitter node becomes an XML element named after its grammar node kind (`function_definition`, `function_declarator`, `parameter_list`, `call_expression`, `declaration`, etc.), carrying `@field` attributes (`declarator`, `parameters`, `type`, `arguments`) and `@highlight` attributes where defined.

## Reading files and extracting structured data

Pass `--allow-file-access` to enable EXPath File functions (`file:read-text`, `file:list`, `file:is-file`, `file:write-text`).

### Example 1 — List every C function with more than 3 parameters
```sh
mise exec -- sxml xquery --allow-file-access --method=text --expression='
for $path in sort(file:list("tinyscript/src"))[ends-with(., ".c")]
let $tree := tree-sitter:parse(file:read-text("tinyscript/src/" || $path), "c")
for $fn in $tree//function_definition
let $decl := $fn/function_declarator
let $params := $decl/parameter_list/parameter_declaration
where count($params) gt 3
return $path || ": " || string($decl/identifier) || " (" || count($params) || " params)&#10;"
'
```

### Example 2 — Extract static C byte arrays or tables into XML or JSON
Instead of writing a Python regex script to parse generated `.inc` or `.c` tables:
```sh
mise exec -- sxml xquery --allow-file-access --expression='
let $tree := tree-sitter:parse(file:read-text("path/to/table.inc"), "c")
return <arrays>{
  for $decl in $tree//declaration
  let $init := $decl/init_declarator
  let $name := string($init/array_declarator/identifier)
  where $name != ""
  return <array name="{$name}" count="{count($init/initializer_list/number_literal)}"/>
}</arrays>
'
```

### Example 3 — Audit TypeScript/JavaScript exports or syntax errors across a directory
```sh
mise exec -- sxml xquery --allow-file-access --method=text --expression='
for $f in sort(file:list("tests"))[ends-with(., ".ts")]
let $tree := tree-sitter:parse(file:read-text("tests/" || $f), "typescript")
return $f || ": " || count($tree//function_declaration) || " functions, " ||
       count($tree//(ERROR | *[@missing])) || " syntax errors&#10;"
'
```

## Choosing between `sxml` Tree-sitter and `ast-grep`

- Use **`sxml` (`tree-sitter:parse`)** to **extract, join, aggregate, validate, or transform code into structured data** (XML, JSON, CSV, Markdown reports, cross-file checks against a spec XML).
- Use **`ast-grep`** to **search with code-shaped patterns and apply in-place rewrites** directly back to source files.
