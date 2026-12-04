(: The module graph of a corpus program, as tests/transcripts/compile.xq
   reads it: every import and export ... from statement's source (type-only
   imports included), a relative specifier resolved as written, as a .ts
   beside a .js, or with an extension or an index added, and a bare one
   through an import map. Run from the tinyscript directory.

   graph:walk returns one map per module reached: path (an absolute URI),
   and unresolved, the specifiers of that module no rule resolves. :)
module namespace graph = "urn:tinyscript:corpus:graph";

declare namespace tree-sitter = "urn:sxml:tree-sitter";

(: The specifiers compile.xq maps itself, and the files they name. :)
declare function graph:defaults($base as xs:string) as map(*) {
  let $library := resolve-uri('tests/lib/', $base)
  return map {
    'vitest': resolve-uri('vitest.js', $library),
    'tinyscript:test': resolve-uri('vitest.js', $library),
    'node:path': resolve-uri('node-path.js', $library),
    'node:fs': resolve-uri('node-fs.js', $library),
    'tinyscript:host': resolve-uri('host.js', $library)
  }
};

declare function graph:language($path as xs:string) as xs:string {
  if (matches($path, '\.[mc]?ts$')) then 'typescript' else 'javascript'
};

declare function graph:specifiers($path as xs:string) as xs:string* {
  let $tree := tree-sitter:parse(unparsed-text($path), graph:language($path), {'highlights': false()})
  return $tree//(*:import_statement | *:export_statement)[not(matches(., '^(import|export)\s+type\s'))]/
    *:string[@field = 'source'] !
    string-join(*:string_fragment)
};

declare function graph:file($uri as xs:string) as xs:string? {
  (
    $uri,
    if (ends-with($uri, '.js')) then replace($uri, '\.js$', '.ts') else (),
    $uri || '.ts', $uri || '.js', replace($uri, '/$', '') || '/index.ts', replace($uri, '/$', '') || '/index.js'
  )[unparsed-text-available(.)][1]
};

(: The file a specifier names, or the empty sequence. $imports maps a bare
   specifier, or a file's URI (a path redirected), to a URI. tinyscript:host imported by host.js is the engine's. :)
declare function graph:resolve($specifier as xs:string, $from as xs:string, $imports as map(*))
    as xs:string? {
  if ($specifier = 'tinyscript:host' and ends-with($from, '/tests/lib/host.js')) then $from
  else if (map:contains($imports, $specifier)) then graph:file($imports($specifier))
  else if (starts-with($specifier, './') or starts-with($specifier, '../')) then
    let $file := graph:file(resolve-uri($specifier, $from))
    return if (exists($file) and map:contains($imports, $file)) then graph:file($imports($file)) else $file
  else ()
};

declare function graph:walk($entries as xs:string*, $imports as map(*)) as map(*)* {
  graph:collect($entries, (), $imports)
};

declare %private function graph:collect($queue as xs:string*, $seen as map(*)*, $imports as map(*))
    as map(*)* {
  if (empty($queue)) then $seen
  else
    let $path := head($queue)
    return if ($path = $seen ! ?path) then graph:collect(tail($queue), $seen, $imports)
    else
      let $specifiers := graph:specifiers($path)
      let $resolved := $specifiers ! map {'specifier': ., 'file': graph:resolve(., $path, $imports)}
      let $targets := $resolved[exists(?file)] ! ?file[. ne $path]
      return graph:collect((tail($queue), $targets),
        ($seen, map {'path': $path, 'unresolved': $resolved[empty(?file)] ! ?specifier}), $imports)
};
