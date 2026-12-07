(: Compile a transcript (spec/transcript.xsd) to CBOR replay data.

   sxml xquery --allow-file-access --param=transcript=T.xml --param=output=T.cbor \
     tests/transcripts/compile.xq

   The erasure covers the TypeScript the corpus's programs are written in:
   annotations, overload and method signatures, declare fields and
   declarations, definite assignments, non-null assertions, this
   parameters, type-only imports and specifiers (and imports used only as
   types), enums, parameter properties, runtime namespaces, and an arrow
   function's return type that spans lines (moved after =>). Type-only
   import and export statements are not followed, and a trailing slash
   before an added /index is dropped. Tinyscript's text is the file as
   written.

   Run from the tinyscript directory: the schema and the default import map
   are found relative to it. The transcript is validated first; then its
   program's module graph is read. QuickJS-ng gets every module named flat
   (m0-main.ts, m1-vitest.js, ...), its import specifiers rewritten to those
   names and TypeScript's types erased (blanked, so lines and columns stay).
   Tinyscript gets each module's path below the tinyscript directory and its
   text as written, only a test program's import-map redirects rewritten to
   relative paths; it compiles the entry and resolves the rest itself
   (corpus/README.md, "Transcripts").

   The replay data is one CBOR map:
     name     text
     sources  [[name, path, text, javascript], ...], the entry first
     export   text, or null to evaluate the entry alone
     packages [[specifier, path], ...]: the transcript's bare specifiers it maps to a
              vendored file (corpus/vendor/...), which a published package's own
              exports may not reach (xstate's development ESM build)
     clock    number, the replay clock's start in milliseconds
     seed     unsigned, the seed of Math.random's generator
     steps    [[0, method, [arguments], 0 | 1, value] (a request and its
              reply, 1 when it throws), [1, milliseconds] (an advance), ...]
     stdout   text
     result   value, only when the transcript names one
     exit     0 | 1 :)

import schema default element namespace "urn:tinyscript:transcript" at "spec/transcript.xsd";

declare namespace bin = "http://expath.org/ns/binary";
declare namespace file = "http://expath.org/ns/file";
declare namespace tree-sitter = "urn:sxml:tree-sitter";

declare variable $transcript external;
declare variable $output external;

declare variable $document := validate strict { doc($transcript) };
declare variable $base := base-uri($document);
declare variable $program := $document/transcript/program;
declare variable $library := resolve-uri('tests/lib/', static-base-uri());
declare variable $host-library := resolve-uri('host.js', $library);

(: The import map: the transcript's entries first, then the defaults. As in
   a browser's import map, a specifier that is a relative path is resolved
   against the transcript and stands for that file: a module any importer
   reaches there is the entry's file instead (a library's source replaced
   by its published JavaScript). :)
declare function local:key($specifier as xs:string) as xs:string {
  if (starts-with($specifier, './') or starts-with($specifier, '../')) then resolve-uri($specifier, $base)
  else $specifier
};

declare variable $imports as map(*) := map:merge((
  $program/import ! map:entry(local:key(@specifier), resolve-uri(@to, $base)),
  map:entry('vitest', resolve-uri('vitest.js', $library)),
  map:entry('tinyscript:test', resolve-uri('vitest.js', $library)),
  map:entry('node:path', resolve-uri('node-path.js', $library)),
  map:entry('node:fs', resolve-uri('node-fs.js', $library)),
  map:entry('tinyscript:host', $host-library)
), map {'duplicates': 'use-first'});

declare variable $root := resolve-uri(replace($program/@root, '([^/])$', '$1/'), $base);
declare variable $entry := resolve-uri($program/@entry, $root);
declare variable $runner := 'urn:tinyscript:runner';

(: --- Modules --- :)

declare function local:language($path as xs:string) as xs:string {
  if (matches($path, '\.[mc]?ts$')) then 'typescript' else 'javascript'
};

declare function local:text($path as xs:string) as xs:string {
  if ($path = $runner) then
    'import "' || $entry || '";&#10;import {finish} from "vitest";&#10;' ||
    'export function main() { return finish(); }&#10;'
  else unparsed-text($path)
};

declare function local:tree($path as xs:string) as element() {
  tree-sitter:parse(local:text($path), local:language($path), {'highlights': false()})/*
};

declare function local:sources($tree as element()) as element()* {
  $tree//(*:import_statement | *:export_statement)[not(matches(., '^(import|export)\s+type\s'))]/
    *:string[@field = 'source']
};

declare function local:specifier($source as element()) as xs:string {
  string-join($source/*:string_fragment)
};

(: The file a relative specifier names: as written, a .ts beside a .js,
   or with an extension or an index added. :)
declare function local:file($uri as xs:string) as xs:string? {
  (
    $uri,
    if (ends-with($uri, '.js')) then replace($uri, '\.js$', '.ts') else (),
    $uri || '.ts', $uri || '.js', replace($uri, '/$', '') || '/index.ts', replace($uri, '/$', '') || '/index.js'
  )[unparsed-text-available(.)][1]
};

declare function local:resolve($specifier as xs:string, $from as xs:string) as xs:string? {
  if ($from = $runner and $specifier = $entry) then $entry
  else if ($specifier = 'tinyscript:host' and $from = $host-library) then ()
  else if (map:contains($imports, $specifier)) then
    let $file := local:file($imports($specifier))
    return if (exists($file)) then $file
           else error(xs:QName('local:import'), 'import map: no file for ' || $specifier ||
                      ' at ' || $imports($specifier))
  else if (starts-with($specifier, './') or starts-with($specifier, '../')) then
    let $file := local:file(resolve-uri($specifier, $from))
    return if (empty($file)) then error(xs:QName('local:import'), $from || ': cannot resolve ' || $specifier)
           else if (map:contains($imports, $file)) then local:file($imports($file))
           else $file
  else error(xs:QName('local:import'), $from || ': ' || $specifier ||
             ' is not in the import map; add <import specifier="' || $specifier || '" to="..."/>')
};

declare function local:dependencies($path as xs:string) as xs:string* {
  local:sources(local:tree($path)) ! local:resolve(local:specifier(.), $path)
};

declare function local:collect($queue as xs:string*, $seen as xs:string*) as xs:string* {
  if (empty($queue)) then $seen
  else
    let $path := head($queue)
    return if ($path = $seen) then local:collect(tail($queue), $seen)
           else local:collect((tail($queue), local:dependencies($path)), ($seen, $path))
};

declare variable $modules := local:collect(
  if ($program/@runner = 'vitest') then $runner else $entry, ());

declare function local:name($path as xs:string) as xs:string {
  let $index := index-of($modules, $path)[1] - 1
  return 'm' || $index || '-' ||
    (if ($path = $runner) then 'runner.js' else replace($path, '^.*/', ''))
};

(: --- Tinyscript's sources: each module by its path below the tinyscript directory, its text as
   written. Only a test program's specifier the import map redirects (the harness's vitest and node:
   shims, a source redirected to its library's build) is rewritten, to a relative path; a vendored
   package's text is never touched. Tinyscript gets the entry alone and resolves the rest itself, as
   the CLI does: packages through corpus/node_modules (replay.c's resolver). :)

declare function local:path($module as xs:string) as xs:string {
  if ($module = $runner) then 'runner.js'
  else if (starts-with($module, static-base-uri())) then substring-after($module, static-base-uri())
  else $module
};

declare function local:common($from as xs:string*, $to as xs:string*, $count as xs:integer) as xs:integer {
  if ($count < count($from) and $count < count($to) - 1 and $from[$count + 1] = $to[$count + 1])
  then local:common($from, $to, $count + 1) else $count
};

(: The specifier that names path $to from the module at path $from. :)
declare function local:relative($from as xs:string, $to as xs:string) as xs:string {
  let $folders := tokenize($from, '/')[position() lt last()]
  let $parts := tokenize($to, '/')
  let $shared := local:common($folders, $parts, 0)
  let $up := (($shared + 1) to count($folders)) ! '..'
  return (if (empty($up)) then './' else string-join($up, '/') || '/') ||
    string-join($parts[position() gt $shared], '/')
};

declare function local:redirected($specifier as xs:string, $from as xs:string) as xs:boolean {
  $from = $runner or
  (not($specifier = 'tinyscript:host' and $from = $host-library) and
   (map:contains($imports, $specifier) or
    ((starts-with($specifier, './') or starts-with($specifier, '../')) and
     map:contains($imports, string(local:file(resolve-uri($specifier, $from)))))))
};

declare function local:retext($node as node(), $from as xs:string) as xs:string {
  typeswitch ($node)
    case element() return
      if (local-name($node) = 'string' and $node/@field = 'source' and
          $node/parent::*[local-name() = ('import_statement', 'export_statement')] and
          local:redirected(local:specifier($node), $from)) then
        let $target := local:resolve(local:specifier($node), $from)
        return if (empty($target)) then string($node)
               else '"' || local:relative(local:path($from), local:path($target)) || '"'
      else string-join($node/node() ! local:retext(., $from))
    default return string($node)
};

declare function local:tinyscript-text($module as xs:string, $tree as element()) as xs:string {
  if (starts-with(local:path($module), 'corpus/vendor/') or starts-with(local:path($module), 'corpus/node_modules/'))
  then local:text($module)
  else local:retext($tree, $module)
};

(: --- Emission: the text with specifiers rewritten, types erased in JS mode --- :)

declare function local:blank($text as xs:string) as xs:string {
  replace($text, '[^\n]', ' ')
};

declare variable $erased := ('type_annotation', 'type_predicate_annotation', 'type_parameters',
  'type_arguments', 'interface_declaration', 'type_alias_declaration', 'ambient_declaration',
  'implements_clause', 'accessibility_modifier', 'abstract_method_signature', 'override_modifier',
  'asserts_annotation', 'omitting_type_annotation', 'opting_type_annotation', 'index_signature',
  'function_signature', 'method_signature');

declare variable $modifiers := ('public_field_definition', 'optional_parameter', 'method_definition',
  'abstract_class_declaration', 'property_signature', 'method_signature', 'variable_declarator',
  'required_parameter');

declare function local:emit($node as node(), $from as xs:string, $erase as xs:boolean) as xs:string {
  typeswitch ($node)
    case text() return
      if ($erase and local-name($node/..) = $modifiers)
      then local:modifiers(string($node))
      else string($node)
    case element() return
      let $name := local-name($node)
      return
        if ($name = 'string' and $node/@field = 'source' and
            $node/parent::*[local-name() = ('import_statement', 'export_statement')]
              [not(matches(., '^(import|export)\s+type\s'))]) then
          let $target := local:resolve(local:specifier($node), $from)
          return if (empty($target)) then string($node)
                 else '"./' || local:name($target) || '"'
        else if (not($erase)) then local:children($node, $from, $erase)
        else if ($name = $erased) then local:blank(string($node))
        else if ($name = 'enum_declaration') then local:enum($node)
        else if ($name = 'arrow_function' and contains($node/*[@field = 'return_type'], '&#10;')) then
          (: No line break may come before =>: the return type's lines move after it. :)
          let $type := $node/*[@field = 'return_type']
          let $lines := string-length(replace($type, '[^\n]', ''))
          return string-join($node/node() ! (
            if (. is $type) then replace(local:blank(string(.)), '\n', '')
            else if (self::text() and contains(., '=>') and . >> $type) then
              replace(string(.), '=>', '=>' || string-join((1 to $lines) ! '&#10;'))
            else local:emit(., $from, $erase)))
        else if ($name = 'public_field_definition' and matches($node, '^(@\S+\s+)*declare\s')) then
          local:blank(string($node))
        else if ($name = 'internal_module' or ($name = 'export_statement' and $node/*:internal_module)) then
          local:namespace($node, $from)
        else if ($name = 'import_statement' and $node/*:import_clause and local:language($from) = 'typescript' and
                 not(matches($node, '^import\s+type\s'))) then local:import($node, $from)
        else if ($name = 'statement_block' and $node/parent::*:method_definition[*[@field = 'name'] = 'constructor'] and
                 local:parameter-properties($node) ne '') then local:constructor-body($node, $from, $erase)
        else if ($name = 'import_statement' and matches($node, '^import\s+type\s')) then
          local:blank(string($node))
        else if ($name = 'export_statement' and (matches($node, '^export\s+type\s') or
                 $node/*[local-name() = ('type_alias_declaration', 'interface_declaration', 'function_signature', 'ambient_declaration')])) then
          local:blank(string($node))
        else if ($name = ('named_imports', 'export_clause') and
                 $node/(*:import_specifier | *:export_specifier)[matches(., '^type\s')]) then
          '{' || string-join($node/(*:import_specifier | *:export_specifier)[not(matches(., '^type\s'))] !
                             local:children(., $from, $erase), ', ') || '}' ||
          string-join(tokenize(string($node), '\n')[position() > 1] ! '&#10;')
        else if ($name = 'formal_parameters' and $node/*:required_parameter[*:this]) then
          string-join($node/node() ! (
            if (self::*:required_parameter[*:this]) then local:blank(string(.))
            else if (self::text() and preceding-sibling::*[1][self::*:required_parameter[*:this]])
            then replace(string(.), ',', ' ')
            else local:emit(., $from, $erase)))
        else if ($name = ('as_expression', 'satisfies_expression', 'non_null_expression')) then
          local:emit($node/*[1], $from, $erase) ||
          local:blank(string-join($node/*[1]/following-sibling::node() ! string(.)))
        else local:children($node, $from, $erase)
    default return string($node)
};

(: A TypeScript enum as the JavaScript TypeScript emits for it, on the
   enum's first line, its other lines kept empty: numeric members map both
   ways, string members one way, a member without a value is the one before
   it plus one (0 for the first). :)
declare function local:enum($node as element()) as xs:string {
  let $name := string($node/*[@field = 'name'])
  let $members := $node/*:enum_body/*
  let $keys := $members ! (
    let $key := if (self::*:enum_assignment) then *[@field = 'name'] else .
    return if ($key/self::*:string) then string-join($key/*:string_fragment) else string($key))
  let $object := $name || '["'
  return 'var ' || $name || ' = {};' || string-join(
    for $member at $index in $members
    let $key := '"' || $keys[$index] || '"'
    let $value := $member/self::*:enum_assignment/*[@field = 'value']
    return
      if ($value/self::*:string or $value/self::*:template_string) then
        ' ' || $name || '[' || $key || '] = ' || string($value) || ';'
      else
        ' ' || $name || '[' || $name || '[' || $key || '] = ' ||
        (if (exists($value)) then string($value)
         else if ($index = 1) then '0'
         else $object || $keys[$index - 1] || '"] + 1') || '] = ' || $key || ';') ||
  string-join(tokenize(string($node), '\n')[position() > 1] ! '&#10;')
};

(: A constructor's parameter properties, as the assignments TypeScript
   emits for them: `this.name = name;` each. :)
declare function local:parameter-properties($block as element()) as xs:string {
  string-join($block/../*:formal_parameters/(*:required_parameter | *:optional_parameter)[
      *:accessibility_modifier or text()[matches(., '\b(readonly|override)\b')]] !
    (' this.' || *[@field = 'pattern'] || ' = ' || *[@field = 'pattern'] || ';'))
};

(: A constructor's body with its parameter properties assigned: after the
   super call in a derived class, else first, on the line they start. :)
declare function local:constructor-body($block as element(), $from as xs:string, $erase as xs:boolean)
    as xs:string {
  let $assignments := local:parameter-properties($block)
  let $super := $block/*:expression_statement[*:call_expression/*:super][1]
  return string-join($block/node() ! (
    if (. is $super) then local:emit(., $from, $erase) || $assignments
    else if (empty($super) and . is $block/node()[1]) then
      replace(local:emit(., $from, $erase), '^\{', '{' || $assignments)
    else local:emit(., $from, $erase)))
};

declare variable $type-contexts := ('type_annotation', 'type_alias_declaration', 'interface_declaration',
  'type_arguments', 'type_parameters', 'type_query', 'nested_type_identifier', 'ambient_declaration',
  'implements_clause', 'import_statement');

(: Which of the names a module imports it uses as values: TypeScript
   elides an import whose bindings appear in type positions only. :)
declare function local:values($node as element(), $names as xs:string*) as xs:string* {
  distinct-values(root($node)//(*:identifier | *:shorthand_property_identifier)[. = $names][
    not(ancestor::*[local-name() = $type-contexts])][
    not(ancestor::*:export_statement[matches(text()[1], '^export\s+type\s')])][
    not(ancestor::*:export_specifier[matches(text()[1], '^type\s')])] ! string(.))
};

(: An import of a TypeScript module with the bindings used only as types
   removed, as TypeScript emits it: the whole import when none is left. :)
declare function local:import($node as element(), $from as xs:string) as xs:string {
  let $clause := $node/*:import_clause
  let $named := $clause/*:named_imports/*:import_specifier[not(matches(., '^type\s'))]
  let $values := local:values($node, ($named ! (*[@field = 'alias'], *[@field = 'name'])[1],
    $clause/*:identifier, $clause/*:namespace_import/*:identifier) ! string(.))
  let $kept := $named[(*[@field = 'alias'], *[@field = 'name'])[1] = $values]
  let $default := $clause/*:identifier[. = $values]
  let $namespace := $clause/*:namespace_import[*:identifier = $values]
  let $lines := string-join(tokenize(string($node), '\n')[position() > 1] ! '&#10;')
  return
    if (empty(($kept, $default, $namespace))) then local:blank(string($node))
    else 'import ' || string-join(($default ! string(.), $namespace ! string(.),
      if (exists($kept)) then '{' || string-join($kept ! string(.), ', ') || '}' else ()), ', ') ||
      ' from ' || local:emit($node/*:string[@field = 'source'], $from, true()) || ';' || $lines
};

(: A runtime namespace (namespace N { ... }) as the JavaScript TypeScript
   emits for it: a function called with the namespace's object, each
   exported member assigned to it after its declaration. The object is the
   function or class of the same name the module declares (declaration
   merging), else a new one. Lines are kept. :)
declare function local:namespace($node as element(), $from as xs:string) as xs:string {
  let $module := $node/descendant-or-self::*:internal_module[1]
  let $name := string($module/*[@field = 'name'])
  let $exported := exists($node/self::*:export_statement)
  let $merged := root($node)//(*:function_declaration | *:class_declaration)[string(*[@field = 'name']) = $name]
  let $body := $module/*[@field = 'body']
  return (if (exists($merged)) then '' else (if ($exported) then 'export ' else '') || 'var ' || $name || ' = {}; ') ||
    '(function (' || $name || ') ' ||
    string-join($body/node() ! (
      if (self::*:export_statement[*[@field = 'declaration']]) then
        let $declaration := *[@field = 'declaration']
        let $names := if ($declaration/*[@field = 'name']) then string($declaration/*[@field = 'name'])
                      else $declaration//*:variable_declarator/*[@field = 'name'][self::*:identifier] ! string(.)
        return local:blank(substring-before(string(.), string($declaration))) ||
          local:emit($declaration, $from, true()) ||
          string-join($names ! (' ' || $name || '.' || . || ' = ' || . || ';'))
      else local:emit(., $from, true()))) ||
    ')(' || $name || ');'
};

declare function local:modifiers($text as xs:string) as xs:string {
  string-join(analyze-string($text, '\b(readonly|declare|abstract|override)\b|[?!]')/* !
    (if (local-name() = 'match') then local:blank(.) else string(.)))
};

declare function local:children($node as element(), $from as xs:string, $erase as xs:boolean)
    as xs:string {
  string-join($node/node() ! local:emit(., $from, $erase))
};

(: --- CBOR --- :)

declare function local:head($major as xs:integer, $value as xs:integer) as xs:base64Binary {
  let $type := $major * 32
  return
    if ($value lt 24) then bin:from-octets($type + $value)
    else if ($value lt 256) then bin:from-octets(($type + 24, $value))
    else if ($value lt 65536) then
      bin:join((bin:from-octets($type + 25), bin:pack-integer($value, 2, 'most-significant-first')))
    else if ($value lt 4294967296) then
      bin:join((bin:from-octets($type + 26), bin:pack-integer($value, 4, 'most-significant-first')))
    else bin:join((bin:from-octets($type + 27), local:octets($value, 8)))
};

(: An unsigned integer as big-endian octets, at least $width of them. :)
declare function local:octets($value as xs:integer, $width as xs:integer) as xs:base64Binary {
  bin:from-octets(local:digits($value, $width))
};

declare function local:digits($value as xs:integer, $width as xs:integer) as xs:integer* {
  if ($value eq 0 and $width le 0) then ()
  else (local:digits($value idiv 256, $width - 1), $value mod 256)
};

declare function local:text-item($text as xs:string) as xs:base64Binary {
  let $bytes := bin:encode-string($text, 'utf-8')
  return bin:join((local:head(3, bin:length($bytes)), $bytes))
};

declare function local:number($value as xs:double) as xs:base64Binary {
  if ($value = floor($value) and abs($value) lt 9007199254740992 and
      not($value eq 0 and string($value) = '-0')) then
    if ($value ge 0) then local:head(0, xs:integer($value))
    else local:head(1, -1 - xs:integer($value))
  else bin:join((bin:from-octets(251), bin:pack-double($value, 'most-significant-first')))
};

declare function local:array($items as xs:base64Binary*) as xs:base64Binary {
  bin:join((local:head(4, count($items)), $items))
};

declare function local:map($pairs as xs:base64Binary*) as xs:base64Binary {
  bin:join((local:head(5, count($pairs) idiv 2), $pairs))
};

declare function local:value($element as element()) as xs:base64Binary {
  let $name := local-name($element)
  return switch ($name)
    case 'map' return local:map($element/entry ! (local:text-item(@key), local:value(*)))
    case 'array' return local:array($element/* ! local:value(.))
    case 'string' return local:text-item(string($element))
    case 'number' return local:number(xs:double($element))
    case 'bigint' return
      let $value := xs:integer($element)
      let $magnitude := if ($value ge 0) then $value else -1 - $value
      let $bytes := local:octets($magnitude, 1)
      return bin:join((bin:from-octets(if ($value ge 0) then 194 else 195),
                       local:head(2, bin:length($bytes)), $bytes))
    case 'boolean' return bin:from-octets(if (xs:boolean($element)) then 245 else 244)
    case 'null' return bin:from-octets(246)
    case 'undefined' return bin:from-octets(247)
    case 'bytes' return
      let $bytes := xs:base64Binary(xs:hexBinary(normalize-space($element)))
      return bin:join((local:head(2, bin:length($bytes)), $bytes))
    default return error(xs:QName('local:value'), 'not a value: ' || $name)
};

declare function local:step($step as element()) as xs:base64Binary {
  if (local-name($step) = 'advance') then local:array((local:head(0, 1), local:number(xs:double($step/@ms))))
  else
    let $reply := $step/(return | throw)
    return local:array((local:head(0, 0), local:text-item($step/@method),
      local:array($step/*[not(self::return | self::throw)] ! local:value(.)),
      local:head(0, if ($reply/self::throw) then 1 else 0), local:value($reply/*)))
};

let $transcript-element := $document/transcript
let $sources := $modules ! (
  let $tree := local:tree(.)
  return local:array((local:text-item(local:name(.)),
    local:text-item(local:path(.)),
    local:text-item(local:tinyscript-text(., $tree)),
    local:text-item(local:emit($tree, ., local:language(.) = 'typescript')))))
let $export := if ($program/@runner = 'vitest') then 'main' else string($program/@export)
let $packages := $program/import[not(starts-with(@specifier, '.'))] !
  (let $to := local:path(resolve-uri(@to, $base))
   return if (starts-with($to, 'corpus/vendor/'))
          then local:array((local:text-item(string(@specifier)), local:text-item($to))) else ())
let $clock := $transcript-element/clock
let $data := local:map((
  local:text-item('name'),
  local:text-item(($transcript-element/@name, replace($base, '^.*/|\.xml$', ''))[1]),
  local:text-item('sources'), local:array($sources),
  local:text-item('export'), if ($export) then local:text-item($export) else bin:from-octets(246),
  local:text-item('packages'), local:array($packages),
  local:text-item('clock'), local:number(($clock/@start, 0)[1]),
  local:text-item('seed'), local:head(0, xs:integer(($clock/@seed, 1)[1])),
  local:text-item('steps'), local:array($transcript-element/(request | advance) ! local:step(.)),
  local:text-item('stdout'), local:text-item(string($transcript-element/stdout)),
  if ($transcript-element/result) then (local:text-item('result'), local:value($transcript-element/result/*))
  else (),
  local:text-item('exit'), local:head(0, xs:integer(($transcript-element/exit, 0)[1]))))
return file:write-binary($output, $data)
