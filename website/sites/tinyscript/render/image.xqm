(: The regions of a tinyscript image, read from the C that writes them:
   src/emit.c, parsed with sxml's tree-sitter (with positions). Shared by
   anatomy.xq (the drawing on /docs/anatomy/) and sections.xq (what the
   image browser beside it shows of each section).

   ta_emit writes the WebAssembly header, then each section with
   ta_section(&module, ID, &body), in order; a custom section (ID 0) is
   named by the last ta_name(…, ta_text("…")) before it, in ta_emit or in a
   helper of emit.c that ta_emit calls, and a helper that writes its own
   section (ta_debug_sources) is one region. A region inside an if is
   present when its condition holds.

   What each region holds is written below, by name: a section the C writes
   that has no text here stops the task, so a new section is never drawn
   without saying what it is. :)
module namespace img = "https://tinyscript.tinyactors.dev/ns/image-regions";

declare variable $img:standard := map {
  1: 'type', 2: 'import', 3: 'function', 4: 'table', 5: 'memory', 6: 'global',
  7: 'export', 8: 'start', 9: 'element', 10: 'code', 11: 'data', 13: 'tag'
};

declare variable $img:holds := map {
  'header': 'The magic bytes and version 1: every image is a standard WebAssembly module.',
  'tinyscript.abi': 'The ABI version, whether the program reads its input from memory, and the source types of the exports that take and return managed values.',
  'tinyscript.array-visitor': 'The function the array methods call back through for each element.',
  'tinyscript.promise': 'The functions that drive promise jobs and, in version 2, async generators.',
  'tinyscript.dispatch': 'The drivers of a call whose target is not known until run time: definition, own value and iterable.',
  'tinyscript.coercion': 'For each built-in import that converts its arguments, the adapter that runs ToPrimitive in the guest.',
  'tinyscript.functions': 'Each guest function in the table: its slot, what kind of callable it is, its arity and its name.',
  'tinyscript.intrinsics': 'The bitmask of intrinsic families the program can reach, so images omit families it never uses.',
  'tinyscript.regexp': 'The regular expressions, compiled ahead of time to programs for the matcher.',
  'tinyscript.session-variables': 'The session variables and their slots, which code compiled at run time binds.',
  'tinyscript.namespace': 'The module namespace objects: each module’s exports, in code-unit order.',
  'tinyscript.modules': 'The name and source text of unread candidate modules kept for ShadowRealm.prototype.importValue to compile at run time.',
  'tinyscript.interpreted': 'For --target wasm-host modules, the table slots where the host binds run_interpreted/N so suspending generators and async functions run on the runtime loop.',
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
  'tinyscript.data': 'For --target wasm-host modules, the program’s literals and flags copied into the runtime’s shared linear memory when the module opens.',
  'tinyscript.shadow': 'For --target wasm-host modules, the shadow-stack pointer global and the functions whose frames keep roots visible to garbage collection.',
  'data': 'The program’s literals, copied into memory when the image is prepared.',
  'tinyscript.positions': 'Where each instruction came from in the source, for error stacks.',
  'tinyscript.bc': 'Direct 8-byte register bytecode for tinyscript’s built-in freestanding C11 interpreter.',
  'tinyscript.bc-positions': 'Where each register-bytecode instruction came from in the source, for error stacks.',
  'tinyscript.layouts': 'The shapes of the program’s records, which property reads try first.',
  'tinyscript.sources': 'The source text of the program’s functions, for Function.prototype.toString and debugging.',
  'name': 'The standard name section: each function’s name, for tools that read WebAssembly.'
};

declare function img:called($call as element()) as xs:string {
  string($call/*:identifier[@field = 'function'])
};

declare function img:literal($nodes as element()*) as xs:string? {
  ($nodes/descendant-or-self::*:call_expression[*:identifier[@field = 'function'] = 'ta_name']
     //*:call_expression[*:identifier[@field = 'function'] = 'ta_text']//*:string_content)[last()] ! string()
};

declare function img:condition($node as element(), $within as element()) as xs:string? {
  let $if := ($node/ancestor::*:if_statement[. >> $within or . is $within])[last()]
  return $if/*[@field = 'condition'] ! normalize-space(replace(string(.), '^\s*\((.*)\)\s*$', '$1'))
};

declare function img:kind($when as xs:string?) as xs:string {
  if (empty($when)) then 'always' else if (matches($when, 'debug')) then 'debug' else 'when-used'
};

(: The definition of the function named $name in $tree. :)
declare function img:definition($tree as node(), $name as xs:string) as element()? {
  $tree//*:function_definition[*:function_declarator/*:identifier = $name or .//*:function_declarator[1]/*:identifier = $name][1]
};

(: The regions in the order ta_emit writes them, each a map: name, detail,
   when, kind, and the nodes that write it: 'calls', the calls of ta_emit
   since the previous section, and 'helpers', the definitions of emit.c
   that those calls run. :)
declare function img:regions($tree as node()) as map(*)* {
  let $helpers := $tree//*:function_definition
  let $emit := img:definition($tree, 'ta_emit')
  let $body := $emit/*[@field = 'body']
  let $writers := ('ta_section', 'ta_name')
  let $names := $helpers//*:function_declarator/*:identifier ! string()
  let $calls := $body//*:call_expression[*:identifier[@field = 'function'] = ($writers, $names)]
  let $helper := function($call) { $helpers[not(img:called($call) = $writers)][.//*:function_declarator/*:identifier = img:called($call)] }
  return (
    map { 'name': 'header', 'detail': '\0asm, version 1', 'kind': 'always',
          'calls': $body//*:call_expression[img:called(.) = 'ta_write'][.//*:identifier = 'header'][1] },
    for $call at $i in $calls
    let $own := $helper($call)
    let $previous := ($calls[position() lt $i][img:called(.) = 'ta_section' or exists($helper(.)//*:call_expression[img:called(.) = 'ta_section'])])[last()]
    let $since := $calls[position() le $i][empty($previous) or . >> $previous]
    let $when := img:condition($call, $body)
    return
      if ($own//*:call_expression[img:called(.) = 'ta_section']) then
        map { 'name': img:literal($own), 'detail': 'custom section', 'when': $when, 'kind': img:kind($when),
              'calls': $call, 'helpers': $own }
      else if (img:called($call) = 'ta_section') then
        let $id := xs:integer($call/*:argument_list/*:number_literal[1])
        let $name := if ($id = 0)
                     then (for $c in $since[position() lt last()]
                           let $h := $helper($c)
                           return if (exists($h)) then $h[not(.//*:call_expression[img:called(.) = 'ta_section'])] ! img:literal(.)
                                  else img:literal($c))[last()]
                     else $img:standard($id)
        return map { 'name': $name, 'id': $id, 'detail': if ($id = 0) then 'custom section' else 'section ' || $id,
                     'when': $when, 'kind': img:kind($when), 'calls': $since,
                     'helpers': $since ! $helper(.)[not(.//*:call_expression[img:called(.) = 'ta_section'])] }
      else ()
  )
};

(: The regions the C writes that have no text in $img:holds. :)
declare function img:missing($regions as map(*)*) as xs:string* {
  $regions[empty(?name) or not(map:contains($img:holds, ?name))] ! (?name, '(no name)')[1]
};
