(: The module graph of work/modules.xml as lines of tab-separated, URI-encoded fields, for
   mise run modules. Run with modules.xml as the context item. :)
declare variable $priorities external;
let $root := /modules
let $ids := $root/module/@id ! string(.)
let $problems := (
  for $a in $root/abstraction
  where not($a/@priority = doc($priorities)/priorities/priority/@id)
  return 'problem&#9;' || encode-for-uri($a/@id || ' names an unknown priority: ' || $a/@priority),
  for $a in $root/abstraction, $edge in tokenize($a/@removes)
  let $ends := tokenize($edge, '>')
  where count($ends) ne 2 or not($ends[1] = $ids) or not($ends[2] = $ids)
  return 'problem&#9;' || encode-for-uri($a/@id || ' removes an edge between unknown modules: ' || $edge))
return string-join((
  $problems,
  $root/module ! string-join(('module', @id, encode-for-uri(string(@files)), encode-for-uri(string(@uses)), encode-for-uri(normalize-space(role))), '&#9;'),
  $root/abstraction ! string-join(('abstraction', @id, @priority, encode-for-uri(string(@items)), encode-for-uri(string(@removes)),
                                   encode-for-uri(normalize-space(title)), encode-for-uri(normalize-space(what))), '&#9;')), '&#10;')
