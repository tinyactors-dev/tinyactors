(: The census of the plan's corpus: for each TypeScript or JavaScript file named
   in $list (one path a line), its path, a tab, and the features it uses: the
   tree-sitter node kinds, ".name" for each member read, "@Name" for each global
   of $globals, "op" and the operator for each operator. Run with
   sxml xquery --param=list=FILE spec/census.xq; plan/corpus says what it found. :)
declare namespace sxml = "urn:sxml"; declare namespace tree-sitter = "urn:sxml:tree-sitter";
declare variable $list external;
declare variable $globals := ('Promise','Map','Set','WeakMap','WeakSet','WeakRef','JSON','Object','Array','Date','RegExp','Symbol','Proxy','Reflect','BigInt','Math','Number','String','Error','TypeError','RangeError','AggregateError','structuredClone','AbortController','AbortSignal','TextEncoder','TextDecoder','URL','URLSearchParams','crypto','setTimeout','clearTimeout','setInterval','queueMicrotask','fetch','Response','Request','Headers','ReadableStream','Uint8Array','ArrayBuffer','DataView','Intl','console','globalThis','process','Buffer','encodeURIComponent','atob','btoa','parseInt','parseFloat','isNaN','eval','Function');
for $path in tokenize(unparsed-text($list), '\n')[.]
let $text := unparsed-text($path)
let $lang := if (ends-with($path, '.tsx')) then 'tsx' else if (ends-with($path, '.ts') or ends-with($path,'.mts')) then 'typescript' else 'javascript'
let $doc := tree-sitter:parse($text, $lang, {'highlights': false()})
let $kinds := distinct-values($doc//*[not(self::sxml:*)]/local-name())
let $members := distinct-values($doc//member_expression/*[@field='property'][self::property_identifier or self::private_property_identifier]/string() ! ('.' || .))
let $ids := distinct-values($doc//identifier[. = $globals]/string() ! ('@' || .))
let $ops := distinct-values($doc//(binary_expression|assignment_expression|augmented_assignment_expression|unary_expression|update_expression)/*[@field='operator']/string() ! ('op' || .))
return $path || '&#9;' || string-join(($kinds, $members, $ids, $ops), ' ') || '&#10;'
