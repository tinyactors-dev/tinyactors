(: The census of the plan's corpus. For each TypeScript or JavaScript file
   named in $list (one path a line) it writes one line: the path, a tab, and
   the census keys the file uses, sorted and separated by spaces:

     kind           each tree-sitter node kind (call_expression, for_in_statement);
     kind/variant   what a kind leaves open: for_in_statement/of, /in and /await;
                    <function kind>/async; method_definition/get, /set and /static;
                    call_expression/optional and /tagged; lexical_declaration/let
                    and /const; meta_property/import.meta and /new.target;
                    yield_expression/delegate (yield*); import_statement/type and
                    export_statement/type (type-only), import_statement/relative
                    and /relative-ts (a specifier starting with "." and, for
                    relative-ts, ending in .ts or .tsx), export_statement/default;
                    parameter/default, parameter/rest and parameter/property (a
                    TypeScript parameter property); regex/backreference,
                    /named-group, /lookbehind, /unicode-property and /flag-<f>
                    (each flag);
     .name          each member read (a member_expression's property), by name
                    only: the receiver is not known;
     @Name          each identifier that names a global: the top-level items of
                    the specification's member catalog (spec/mdn-surface.xml,
                    area builtins) and the host globals of $host-globals;
     @Name.member   each member read directly off such a global (Math.max,
                    Object.keys, console.log): there the receiver is known;
     opX            each operator X of a binary, assignment, augmented
                    assignment, unary or update expression, except unary minus
                    and plus, which are opunary- and opunary+.

   A file sxml cannot read or parse (a character XML cannot hold: FOUT1190)
   gives the path, a tab, "!" and the error code instead, and the census goes
   on with the next file. Run from the tinyscript directory with
     sxml xquery --param=list=FILE spec/census.xq
   census/run.sh selects the files, runs this in batches and aggregates the
   lines into build/census/census.xml. :)
declare namespace sxml = "urn:sxml";
declare namespace tree-sitter = "urn:sxml:tree-sitter";
declare option Q{http://www.w3.org/2010/xslt-xquery-serialization}method "text";
declare variable $list external;
declare variable $catalog external := 'spec/mdn-surface.xml';
declare variable $host-globals := ('AbortController', 'AbortSignal', 'Blob',
  'Buffer', 'Event', 'EventTarget', 'File', 'FormData', 'Headers', 'ReadableStream',
  'Request', 'Response', 'TextDecoder', 'TextDecoderStream', 'TextEncoder',
  'TextEncoderStream', 'TransformStream', 'URL', 'URLSearchParams', 'WebSocket',
  'WritableStream', 'atob', 'btoa', 'clearInterval', 'clearTimeout', 'console',
  'crypto', 'document', 'fetch', 'navigator', 'performance', 'process',
  'queueMicrotask', 'require', 'setImmediate', 'setInterval', 'setTimeout',
  'structuredClone', 'window');
declare variable $globals := distinct-values((
  doc($catalog)/inventory/area[@name = 'builtins']/item/@path[not(contains(., '.'))] ! string(),
  $host-globals));
declare variable $functions := ('function_declaration', 'function_expression',
  'arrow_function', 'method_definition', 'generator_function_declaration',
  'generator_function');

(: The text of a node before its first child element: the keywords tree-sitter
   gives no node of their own (async, get, set, static, await, type, default). :)
declare function local:lead($node as element()) as xs:string {
  string-join($node/text()[empty(preceding-sibling::*)])
};

declare function local:variants($doc as node()) as xs:string* {
  for $loop in $doc//for_in_statement
  return (
    'for_in_statement/' || $loop/sxml:token[@field = 'operator'],
    if (contains(local:lead($loop), 'await')) then 'for_in_statement/await' else ()),
  for $function in $doc//*[local-name() = $functions]
  let $words := tokenize(local:lead($function))
  return (
    if ($words = 'async') then local-name($function) || '/async' else (),
    if ($function/self::method_definition) then
      $words[. = ('get', 'set', 'static')] ! ('method_definition/' || .) else ()),
  $doc//call_expression[text()[contains(., '?.')]] ! 'call_expression/optional',
  $doc//call_expression[*[@field = 'arguments'][self::template_string]] ! 'call_expression/tagged',
  $doc//lexical_declaration/sxml:token[@field = 'kind'] !
    (local-name(..) || '/' || string(.)),
  $doc//yield_expression[starts-with(local:lead(.), 'yield*')] ! 'yield_expression/delegate',
  for $statement in $doc//(import_statement|export_statement)
  let $kind := local-name($statement)
  let $lead := tokenize(local:lead($statement))
  let $source := string($statement/string[@field = 'source'])
                   ! substring(., 2, string-length(.) - 2)
  return (
    if ($lead = 'type' or $statement//(import_specifier|export_specifier)
                          [tokenize(local:lead(.)) = 'type']) then $kind || '/type' else (),
    if ($lead = 'default') then $kind || '/default' else (),
    if (starts-with($source, '.')) then $kind || '/relative' else (),
    if (matches($source, '^\.\.?/.*\.tsx?$')) then $kind || '/relative-ts' else ()),
  for $parameter in $doc//formal_parameters/*
  return (
    if ($parameter/self::assignment_pattern or $parameter/*[@field = 'value'])
    then 'parameter/default' else (),
    if ($parameter/self::rest_pattern or $parameter/rest_pattern[@field = 'pattern'])
    then 'parameter/rest' else (),
    if ($parameter/accessibility_modifier or tokenize(local:lead($parameter)) = 'readonly')
    then 'parameter/property' else ()),
  $doc//meta_property ! ('meta_property/' || normalize-space(.)),
  for $pattern in $doc//regex/regex_pattern
  return (
    if (matches($pattern, '\\[1-9]|\\k<')) then 'regex/backreference' else (),
    if (matches($pattern, '\(\?<[A-Za-z_$]')) then 'regex/named-group' else (),
    if (matches($pattern, '\(\?<[=!]')) then 'regex/lookbehind' else (),
    if (matches($pattern, '\\[pP]\{')) then 'regex/unicode-property' else ()),
  $doc//regex/regex_flags ! string-to-codepoints(.) ! ('regex/flag-' || codepoints-to-string(.))
};

declare function local:keys($path as xs:string) as xs:string* {
  let $text := unparsed-text($path)
  let $language := if (ends-with($path, '.tsx')) then 'tsx'
                   else if (matches($path, '\.[mc]?ts$')) then 'typescript'
                   else 'javascript'
  let $doc := tree-sitter:parse($text, $language, {'highlights': false()})
  return (
    $doc//*[not(self::sxml:*)] ! local-name(),
    local:variants($doc),
    $doc//member_expression/*[@field = 'property']
        [self::property_identifier or self::private_property_identifier] ! ('.' || .),
    $doc//identifier[. = $globals] ! ('@' || .),
    for $member in $doc//member_expression[*[@field = 'object'][self::identifier][. = $globals]]
    let $property := $member/*[@field = 'property'][self::property_identifier]
    where exists($property)
    return '@' || $member/*[@field = 'object'] || '.' || $property,
    $doc//(binary_expression|assignment_expression|augmented_assignment_expression|
           update_expression)/*[@field = 'operator'] ! ('op' || .),
    $doc//unary_expression/*[@field = 'operator'] !
      ('op' || (if (. = ('-', '+')) then 'unary' else '') || .))
};

string-join(
  for $path in tokenize(unparsed-text($list), '\n')[.]
  return $path || '&#9;' || (
    try { string-join(sort(distinct-values(local:keys($path))), ' ') }
    catch * { '!' || local-name-from-QName($err:code) }) || '&#10;')
