(: The API contract (spec/api.xml, the context item) against the headers as clang reads them
   (tools/api-describe.rb, one JSON file per header, in api.xml's order) and against the host protocol's
   state table: the same functions with the same return and parameter types, the same types with the
   same fields and constants, the same constant values, and every call the table follows an operation.
   Prints every difference and fails when there is one. :)
declare default element namespace "https://www.tinyactors.dev/ns/tinyscript/api";
declare namespace hp = "https://www.tinyactors.dev/ns/tinyscript/host-protocol";
declare option Q{http://www.w3.org/2010/xslt-xquery-serialization}method "text";
(: The descriptions, space-separated, one per header. :)
declare variable $described external;

declare variable $api := /api;
declare variable $headers := $api/headers/header;
declare variable $descriptions := tokenize($described) ! json-doc(.);
declare variable $calls := distinct-values(doc(resolve-uri($api/@protocol, base-uri($api)))//hp:transition/@call);

declare function local:header($node as element()) as xs:string {
  ($node/@header, $headers[1]/@path)[1]
};

declare function local:fields($fields) as xs:string* {
  $fields ! (string(?name) || ': ' || string(?type))
};

declare function local:compare($what as xs:string, $spec as xs:string*, $header as xs:string*) as xs:string* {
  if (deep-equal($spec, $header)) then ()
  else $what || ': api.xml has [' || string-join($spec, ', ') || '], the header [' || string-join($header, ', ') || ']'
};

declare function local:names($what as xs:string, $spec as xs:string*, $header as xs:string*) as xs:string* {
  $spec[not(. = $header)] ! ($what || ' ' || . || ' is in api.xml, not in the header'),
  $header[not(. = $spec)] ! ($what || ' ' || . || ' is in the header, not in api.xml')
};

let $differences := (
  if (count($descriptions) ne count($headers)) then 'one description per header in api.xml' else (),
  for $header at $i in $headers
  let $description := $descriptions[$i]
  let $path := string($header/@path)
  let $operations := $api/operations/operation[local:header(.) = $path]
  let $types := $api/types/*[local:header(.) = $path]
  let $functions := $description?functions?*
  let $declared := $description?types?*
  return (
    local:names($path || ': function', $operations/@name ! string(.), $functions?name),
    local:names($path || ': type', $types/@name ! string(.), $declared?name),
    for $function in $functions
    let $operation := $operations[@name = $function?name]
    where exists($operation)
    return (
      local:compare($function?name || ' returns', string($operation/@returns), $function?returns),
      local:compare($function?name || ' parameters', $operation/param ! (@name || ': ' || @type), local:fields($function?params?*))
    ),
    for $type in $declared
    let $spec := $types[@name = $type?name]
    where exists($spec)
    return (
      local:compare($type?name || ' kind', local-name($spec) ! (if (. = 'record') then string($spec/@kind) else .),
        string($type?kind)),
      if ($spec/self::record) then
        local:compare($type?name || ' fields', $spec/field ! (@name || ': ' || @type), local:fields($type?fields?*))
      else if ($spec/self::enum) then
        local:compare($type?name || ' constants', $spec/constant ! (@name || ' = ' || @value),
          (for $c in $type?constants?* return $c || ' = ' || $description?constants?*[?name = $c]?value))
      else if ($spec/self::alias) then local:compare($type?name || ' type', string($spec/@type), string($type?type))
      else ()
    )
  ),
  (: The receiver is what the first parameter points to. :)
  for $operation in $api/operations/operation[@receiver]
  let $object := $api/objects/object[@name = $operation/@receiver]
  where not(replace($operation/param[1]/@type, '^const |[ *]+$', '') = $object/@type)
  return $operation/@name || ': its receiver ' || $operation/@receiver || ' is not its first parameter',
  for $call in $calls[not(. = $api/operations/operation/@call)]
  return 'the protocol''s call ' || $call || ' is no operation''s call',
  for $call in $api/operations/operation/@call[not(. = $calls)]
  return 'operation ' || $call/../@name || ' names a call the protocol does not have'
)
return if (empty($differences)) then 'api: spec/api.xml matches the headers and the protocol'
       else error(QName('', 'API'), 'spec/api.xml differs from the headers or the protocol:&#10;  ' ||
         string-join($differences, '&#10;  '))
