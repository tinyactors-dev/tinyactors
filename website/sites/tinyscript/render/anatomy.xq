(: The anatomy of a tinyscript image (data/anatomy.xml, a <layout> of the
   kit's layout.xsd), read from the C that writes it: tinyscript's
   src/emit.c at the pinned commit ($source, its path; $pin, the commit),
   parsed with sxml's tree-sitter. ta_emit writes the WebAssembly header,
   then each section with ta_section(&module, ID, &body), in order; a custom
   section (ID 0) is named by the last ta_name(…, ta_text("…")) before it,
   in ta_emit or in a helper of emit.c that ta_emit calls, and a helper
   that writes its own section (ta_debug_sources) is one region. A region
   inside an if is present when its condition holds.

   What each region holds is written below, by name: a section the C writes
   that has no text here stops the task, so a new section is never drawn
   without saying what it is. :)
declare namespace ts = "urn:sxml:tree-sitter";
declare default element namespace "https://www.tinyactors.dev/ns/layout";
declare option output:indent "yes";

declare variable $source external;
declare variable $pin external;

declare variable $standard := map {
  1: 'type', 2: 'import', 3: 'function', 4: 'table', 5: 'memory', 6: 'global',
  7: 'export', 8: 'start', 9: 'element', 10: 'code', 11: 'data', 13: 'tag'
};

declare variable $holds := map {
  'header': 'The magic bytes and version 1: every image is a standard WebAssembly module.',
  'tinyscript.abi': 'The ABI version, whether the program reads its input from memory, and the source types of the exports that take and return managed values.',
  'tinyscript.array-visitor': 'The function the array methods call back through for each element.',
  'tinyscript.promise': 'The functions that drive promise jobs and, in version 2, async generators.',
  'tinyscript.dispatch': 'The drivers of a call whose target is not known until run time: definition, own value and iterable.',
  'tinyscript.coercion': 'For each built-in import that converts its arguments, the adapter that runs ToPrimitive in the guest.',
  'tinyscript.functions': 'Each guest function in the table: its slot, what kind of callable it is, its arity and its name.',
  'tinyscript.regexp': 'The regular expressions, compiled ahead of time to programs for the matcher.',
  'tinyscript.session-variables': 'The session variables and their slots, which code compiled at run time binds.',
  'tinyscript.namespace': 'The module namespace objects: each module’s exports, in code-unit order.',
  'type': 'The function signatures, shared by imports and the program’s own functions.',
  'import': 'The runtime’s built-ins the program calls, by name: the only way out of the module.',
  'function': 'The signature of each function the program defines.',
  'table': 'The function table, for calls whose target is a value.',
  'memory': 'The linear memory, when the program exports it or has data to place in it.',
  'tag': 'The exception tag JavaScript’s throw raises: tinyscript.exception.',
  'global': 'The program’s top-level bindings, each in its lane: a number, a 64-bit value or a handle.',
  'export': 'The program’s exports, which the host calls by name.',
  'start': 'The function that runs the module’s top-level code.',
  'element': 'The functions placed in the table.',
  'code': 'The bodies of the functions: WebAssembly instructions the interpreter prepares once and runs.',
  'data': 'The program’s literals, copied into memory when the image is prepared.',
  'tinyscript.positions': 'Where each instruction came from in the source, for error stacks.',
  'tinyscript.layouts': 'The shapes of the program’s records, which property reads try first.',
  'tinyscript.sources': 'The source text of the program’s functions, for Function.prototype.toString and debugging.',
  'name': 'The standard name section: each function’s name, for tools that read WebAssembly.'
};

declare function local:literal($nodes as element()*) as xs:string? {
  ($nodes/descendant-or-self::*:call_expression[*:identifier[@field = 'function'] = 'ta_name']
     //*:call_expression[*:identifier[@field = 'function'] = 'ta_text']//*:string_content)[last()] ! string()
};

declare function local:condition($node as element(), $within as element()) as xs:string? {
  let $if := ($node/ancestor::*:if_statement[. >> $within or . is $within])[last()]
  return $if/*[@field = 'condition'] ! normalize-space(replace(string(.), '^\s*\((.*)\)\s*$', '$1'))
};

let $tree := ts:parse(unparsed-text($source), 'c', map { 'highlights': false() })
let $helpers := $tree//*:function_definition
let $emit := $helpers[.//*:function_declarator/*:identifier = 'ta_emit']
let $body := $emit/*[@field = 'body']
(: The calls of ta_emit in order: sections, and helpers of emit.c :)
let $writers := ('ta_section', 'ta_name')
let $calls := $body//*:call_expression[*:identifier[@field = 'function'] = ($writers, $helpers//*:function_declarator/*:identifier)]
let $regions := (
  map { 'name': 'header', 'detail': '\0asm, version 1', 'kind': 'always' },
  for $call at $i in $calls
  let $function := string($call/*:identifier[@field = 'function'])
  let $helper := $helpers[not($function = $writers)][.//*:function_declarator/*:identifier = $function]
  let $previous := ($calls[position() lt $i][*:identifier[@field = 'function'] = 'ta_section'])[last()]
  let $since := $calls[position() lt $i][empty($previous) or . >> $previous]
  let $when := local:condition($call, $body)
  return
    if ($helper//*:call_expression[*:identifier[@field = 'function'] = 'ta_section']) then
      map { 'name': local:literal($helper), 'detail': 'custom section', 'when': $when }
    else if ($function = 'ta_section') then
      let $id := xs:integer($call/*:argument_list/*:number_literal[1])
      let $name := if ($id = 0)
                   then (for $c in $since
                         let $h := $helpers[not(string($c/*:identifier[@field = 'function']) = $writers)][.//*:function_declarator/*:identifier = string($c/*:identifier[@field = 'function'])]
                         return if (exists($h)) then $h[not(.//*:call_expression[*:identifier[@field = 'function'] = 'ta_section'])] ! local:literal(.)
                                else local:literal($c))[last()]
                   else $standard($id)
      return map { 'name': $name, 'detail': if ($id = 0) then 'custom section' else 'section ' || $id, 'when': $when }
    else ()
)
let $kind := function($r) { if (empty($r?when)) then 'always' else if (matches($r?when, 'debug')) then 'debug' else 'when-used' }
let $missing := $regions[empty(?name) or not(map:contains($holds, ?name))] ! (?name, '(no name)')[1]
return
  if (exists($missing)) then error((), 'render/anatomy.xq: no text for ' || string-join($missing, ', ') || ' in src/emit.c')
  else
    <layout>
      <about>The regions of a tinyscript image, in the order src/emit.c writes them at tinyscript commit {substring($pin, 1, 8)}, read from its C with tree-sitter</about>
      <kind id="always" tone="hot">In every image</kind>
      <kind id="when-used" tone="warm">When the program uses it</kind>
      <kind id="debug" tone="cold">In debug images only</kind>
      {
        for $r in $regions
        return <region kind="{($r?kind, $kind($r))[1]}" name="{$r?name}" detail="{$r?detail}">{
          if (exists($r?when)) then attribute when { $r?when } else (),
          $holds($r?name)
        }</region>
      }
    </layout>
