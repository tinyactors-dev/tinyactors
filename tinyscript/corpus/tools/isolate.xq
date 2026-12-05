(: Isolate published modules for mise run real-code's share of lines in files that compile alone
 : (packet p0-corpus-real; the probe at d-real-code-probe did the same with acorn).
 :
 :   sxml xquery --allow-file-access --param=files=LIST --param=out=DIR corpus/tools/isolate.xq
 :
 : LIST names the files, one absolute path a line. For the Nth file (from 0), DIR/N/m0.js is its
 : text with the specifier of every static import and export-from replaced by ./sK.js, and
 : DIR/N/sK.js a stub module that exports, as undefined, the names the file takes from it (an
 : empty module for a namespace, a star re-export or a bare import). So only the file's own text
 : is compiled. Dynamic import() is left as written. The text is tree-sitter's (sxml), whose
 : nodes hold every character of the file. Writes nothing to standard output. :)
declare namespace tree-sitter = "urn:sxml:tree-sitter";
declare namespace file = "http://expath.org/ns/file";
declare variable $files external;
declare variable $out external;

declare function local:names($statement as element()) as xs:string* {
  if (local-name($statement) = 'import_statement') then (
    $statement/import_clause/identifier ! 'default',
    $statement/import_clause/named_imports/import_specifier/*[@field = 'name'] ! local:name(.))
  else $statement/export_clause/export_specifier/*[@field = 'name'] ! local:name(.)
};

declare function local:name($node as element()) as xs:string {
  if (local-name($node) = 'string') then string($node/string_fragment) else string($node)
};

declare function local:stub($names as xs:string*) as xs:string {
  let $distinct := distinct-values($names)
  return if (empty($distinct)) then 'export {};&#10;' else string-join(
    for $name at $index in $distinct
    return if ($name = 'default') then 'export default undefined;&#10;'
      else if (matches($name, '^[A-Za-z_$][A-Za-z0-9_$]*$')) then 'export const ' || $name || ' = undefined;&#10;'
      else 'const stub' || $index || ' = undefined;&#10;export { stub' || $index || ' as "' || $name || '" };&#10;')
};

declare function local:text($node as node(), $sources as element()*) as xs:string {
  if ($node instance of text()) then string($node)
  else if (some $source in $sources satisfies $source is $node)
    then '"./s' || (index-where($sources, function($source) { $source is $node }) - 1) || '.js"'
  else string-join($node/node() ! local:text(., $sources))
};

for $path at $number in tokenize($files, '&#10;')[. != '']
let $directory := $out || '/' || ($number - 1) || '/'
let $doc := tree-sitter:parse(unparsed-text($path), 'javascript', {'highlights': false()})
let $statements := $doc/program/(import_statement | export_statement[*[@field = 'source']])
let $sources := $statements/*[@field = 'source']
return (
  file:create-dir($directory),
  file:write-text($directory || 'm0.js', local:text($doc/program, $sources)),
  for $statement at $index in $statements
  return file:write-text($directory || 's' || ($index - 1) || '.js', local:stub(local:names($statement)))
)
