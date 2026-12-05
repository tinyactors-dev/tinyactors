(: What the image browser on /docs/anatomy/ shows beside a section's bytes
   (examples/anatomy/sections.xml, of schema/sections.xsd): for each region
   image.xqm finds in src/emit.c, the C that writes it, the C that reads it
   (src/wasm.c) and, for tinyscript's own sections, the code that uses what
   the reader keeps. All of it is read with sxml's tree-sitter from
   tinyscript's sources at the pinned commit:

   $src     the directory of those sources (tinyscript/src);
   $files   the names of the .c files in it, separated by spaces;
   $pin     the commit;
   $images  the images the browser opens, `file=source` separated by
            spaces (source: the program's path in the repository).

   The reader of a custom section is the if of ta_custom_section that
   compares its name, or, for the section it reads last (tinyscript.abi),
   the rest of that function after those ifs. A standard
   section's reader is its case in ta_decode_module and the decoder that
   case calls. The users of a custom section are the functions outside
   wasm.c that read a field of the module its reader assigns: each one
   whole when it is short (ta_bind_abi_records), else the statements that
   read the field. :)
import module namespace img = "https://tinyscript.tinyactors.dev/ns/image-regions" at "render/image.xqm";
declare namespace ts = "urn:sxml:tree-sitter";
declare default element namespace "https://tinyscript.tinyactors.dev/ns/sections";
declare option output:indent "yes";

declare variable $src external;
declare variable $files external;
declare variable $pin external;
declare variable $images external;

(: The longest function shown whole, and the most users shown per section. :)
declare variable $whole := 40;
declare variable $most := 8;

declare function local:parse($file as xs:string) as node() {
  ts:parse(unparsed-text($src || '/' || $file), 'c', map { 'highlights': false(), 'positions': true() })
};

declare function local:lines($file as xs:string) as xs:string* {
  tokenize(unparsed-text($src || '/' || $file), '\r?\n')
};

declare function local:name($definition as element()) as xs:string {
  string(($definition//*:function_declarator)[1]/*:identifier)
};

(: The lines $from to $to of $file, as a <code> of $role, in $function. :)
declare function local:code($role as xs:string, $file as xs:string, $function as xs:string?, $from as xs:integer, $to as xs:integer) as element() {
  let $lines := local:lines($file)[position() = $from to $to]
  return <code role="{$role}" file="src/{$file}" line="{$from}">{
    if ($function) then attribute function { $function } else (),
    string-join($lines, '&#10;')
  }</code>
};

declare function local:node($role as xs:string, $file as xs:string, $node as element()) as element() {
  local:code($role, $file, $node/ancestor-or-self::*:function_definition[1] ! local:name(.), xs:integer($node/@line), xs:integer($node/@end-line))
};

(: The statement of $within that holds $node: the child of its body. :)
declare function local:statement($node as element(), $within as element()) as element()? {
  $node/ancestor-or-self::*[parent::*:compound_statement[. is $within/*[@field = 'body']]]
};

declare variable $emit := local:parse('emit.c');
declare variable $wasm := local:parse('wasm.c');
declare variable $custom := img:definition($wasm, 'ta_custom_section');
declare variable $decode := img:definition($wasm, 'ta_decode_module');
declare variable $others := tokenize($files)[not(. = ('emit.c', 'wasm.c'))];

declare function local:writers($region as map(*)) as element()* {
  let $ta-emit := img:definition($emit, 'ta_emit')
  let $statements := ($region?calls ! local:statement(., $ta-emit))/.
  return (
    if (exists($statements))
    then local:code('write', 'emit.c', 'ta_emit', min($statements/@line ! xs:integer(.)), max($statements/@end-line ! xs:integer(.)))
    else (),
    $region?helpers ! local:node('write', 'emit.c', .)
  )
};

declare function local:readers($region as map(*)) as element()* {
  let $name := $region?name
  return
    if ($name = 'header') then
      let $body := $decode/*[@field = 'body']
      let $before := $body/*[@line][. << $body/*:while_statement[1]]
      return local:code('read', 'wasm.c', 'ta_decode_module', xs:integer($before[1]/@line), xs:integer($before[last()]/@end-line))
    else if (starts-with($name, 'tinyscript.')) then
      let $named := $custom//*:string_content[. = $name]
      let $if := $named/ancestor::*:if_statement[1]
      return
        if ($if/*[@field = 'condition']/*:call_expression[img:called(.) = 'ta_equal'])
        then local:node('read', 'wasm.c', $if)
        else
          (: from the first line after the last if that compares a name, its comment included :)
          let $body := $custom/*[@field = 'body']
          let $compared := $body/*:if_statement[*[@field = 'condition']/*:call_expression[img:called(.) = 'ta_equal']][last()]
          let $first := ($body/*[@line][. >> $compared])[1]
          return local:code('read', 'wasm.c', 'ta_custom_section', xs:integer($first/@line), xs:integer($body/*[@line][last()]/@end-line))
    else if (exists($region?id) and $region?id ne 0) then
      let $case := $decode//*:case_statement[*[@field = 'value'] = string($region?id)]
      let $decoders := $case//*:call_expression[starts-with(img:called(.), 'ta_decode_')] ! img:definition($wasm, img:called(.))
      return ($case ! local:node('read', 'wasm.c', .), $decoders ! local:node('read', 'wasm.c', .))
    else ()
};

(: The fields of the module a reader assigns: module->name = … :)
declare function local:fields($readers as element()*) as xs:string* {
  distinct-values($readers ! tokenize(string(.), 'module->')[position() gt 1][matches(., '^[A-Za-z0-9_]+\s*=[^=]')] ! replace(., '^([A-Za-z0-9_]+).*$', '$1', 's'))
};

declare function local:users($fields as xs:string*) as element()* {
  (for $file in $others
   let $text := unparsed-text($src || '/' || $file)
   where some $field in $fields satisfies matches($text, 'module->' || $field || '([^A-Za-z0-9_]|$)')
   let $tree := local:parse($file)
   for $definition in $tree//*:function_definition
   let $reads := $definition//*:field_expression[*[@field = 'field'] = $fields][matches(string(*[@field = 'argument']), '(^|->|\.)module$')]
   where exists($reads)
   let $from := xs:integer($definition/@line)
   let $to := xs:integer($definition/@end-line)
   return
     if ($to - $from lt $whole) then local:code('use', $file, local:name($definition), $from, $to)
     else
       let $body := $definition/*[@field = 'body']
       for $statement in ($reads ! (ancestor::*[parent::*:compound_statement][xs:integer(@end-line) - xs:integer(@line) lt 10][last()], ancestor::*[parent::*:compound_statement][1])[1])/.
       order by xs:integer($statement/@line)
       return local:node('use', $file, $statement)
  )[position() le $most]
};

let $regions := img:regions($emit)
let $missing := img:missing($regions)
return
  if (exists($missing)) then error((), 'render/sections.xq: no text for ' || string-join($missing, ', ') || ' in src/emit.c')
  else
    <sections pin="{$pin}">
      <about>What writes, reads and uses each section of a tinyscript image, read from tinyscript's C at commit {substring($pin, 1, 8)} with tree-sitter</about>
      {
        for $image in tokenize($images)
        return <image file="{substring-before($image, '=')}" source="{substring-after($image, '=')}"/>,
        for $region in $regions
        let $readers := local:readers($region)
        return
          <section name="{$region?name}" kind="{$region?kind}" detail="{$region?detail}">{
            if (exists($region?when)) then attribute when { $region?when } else (),
            <holds>{ $img:holds($region?name) }</holds>,
            local:writers($region),
            $readers,
            if (starts-with($region?name, 'tinyscript.')) then local:users(local:fields($readers)) else ()
          }</section>
      }
    </sections>
