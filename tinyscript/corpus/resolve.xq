(: Every selected program resolves all its imports to the corpus, the
   vendored dependencies or a shim (packet p0-corpus-upstream, the query).

   sxml xquery corpus/resolve.xq                  the report, an error if one fails
   sxml xquery --method=text --param=list=files corpus/resolve.xq
                                                  every file the programs reach

   Run from the tinyscript directory. For each <program> of
   corpus/selection.xml, the module graph of its transcript,
   corpus/transcripts/NAME.xml, is walked as tests/transcripts/compile.xq
   walks it (tree-sitter:parse, every import and export ... from, the
   transcript's import map before the defaults). Each module must be a file
   of the program's own project under corpus/upstream/PROJECT/, of another
   pinned project it depends on (@statelyai/agent on xstate), of a
   vendored dependency under corpus/vendor/NAME@VERSION/ that the selection
   lists, a shim of tests/lib/ (vitest's globals too), or the corpus's own
   corpus/programs/; a specifier that resolves to no
   file, or to a file elsewhere, fails the program. :)

import module namespace graph = "urn:tinyscript:corpus:graph" at "corpus/tools/graph.xqm";

declare default element namespace "urn:tinyscript:corpus";
declare namespace t = "urn:tinyscript:transcript";

declare variable $list external := '';

declare variable $base := static-base-uri();
declare variable $corpus := resolve-uri('corpus/', $base);
declare variable $selection := doc(resolve-uri('selection.xml', $corpus))/selection;
declare variable $vendored := $selection/vendor ! resolve-uri('vendor/' || @name || '@' || @version || '/', $corpus);

(: Where a module is, or the empty sequence when it is nowhere a program may reach. :)
declare function local:place($path as xs:string, $project as xs:string) as xs:string? {
  if (starts-with($path, resolve-uri('upstream/' || $project || '/', $corpus))) then 'upstream'
  else if (starts-with($path, resolve-uri('upstream/', $corpus))) then 'project'
  else if (some $vendor in $vendored satisfies starts-with($path, $vendor)) then 'vendor'
  else if (starts-with($path, resolve-uri('tests/lib/', $base))) then 'shim'
  else if (starts-with($path, resolve-uri('programs/', $corpus))) then 'corpus'
  else ()
};

declare function local:check($program as element(program)) as element() {
  let $name := string($program/@name)
  let $project := string($program/../@id)
  let $transcript := resolve-uri('transcripts/' || $name || '.xml', $corpus)
  return if (not(doc-available($transcript))) then <program name="{$name}" failure="no transcript"/>
  else
    let $document := doc($transcript)
    let $element := $document/t:transcript/t:program
    let $imports := map:merge((
      $element/t:import ! map:entry(
        if (matches(@specifier, '^\.\.?/')) then resolve-uri(@specifier, base-uri($document)) else string(@specifier),
        resolve-uri(@to, base-uri($document))),
      graph:defaults($base)), {'duplicates': 'use-first'})
    let $root := resolve-uri(replace($element/@root, '([^/])$', '$1/'), base-uri($document))
    let $modules := graph:walk(resolve-uri($element/@entry, $root), $imports)
    let $unresolved := $modules ! (let $from := ?path return ?unresolved ! (. || ' from ' || $from))
    let $outside := $modules ! ?path[empty(local:place(., $project))]
    return <program name="{$name}" project="{$project}" modules="{count($modules)}"
             upstream="{count($modules[local:place(?path, $project) = 'upstream'])}"
             other="{count($modules[local:place(?path, $project) = 'project'])}"
             vendor="{count($modules[local:place(?path, $project) = 'vendor'])}"
             shim="{count($modules[local:place(?path, $project) = 'shim'])}">{
      if (exists(($unresolved, $outside))) then attribute failure {'unresolved'} else (),
      $unresolved ! <unresolved>{.}</unresolved>,
      $outside ! <outside>{.}</outside>,
      $modules ! <file>{?path}</file>
    }</program>
};

let $results := $selection/project/program ! local:check(.)
let $failed := $results[@failure]
return
  if ($list = 'files') then
    string-join(distinct-values($results/file ! substring-after(., $base)), '&#10;')
  else if (exists($failed)) then
    error(xs:QName('local:unresolved'), count($failed) || ' of ' || count($results) ||
      ' programs do not resolve: ' || string-join($failed ! (@name || ' (' || string-join((unresolved, outside, @failure)[1], '') || ')'), '; '))
  else
    <resolution programs="{count($results)}" files="{count(distinct-values($results/file))}">{
      $results ! <program>{@name, @project, @modules, @upstream, @other, @vendor, @shim}</program>
    }</resolution>
