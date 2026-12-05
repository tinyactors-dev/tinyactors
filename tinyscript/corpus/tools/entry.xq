(: The transcript of a published library entry, for mise run real-code (packet p0-corpus-real).

   sxml xquery --allow-file-access --param=specifier=SPECIFIER --param=name=NAME \
     --param=output=TRANSCRIPT.xml corpus/tools/entry.xq

   Run from the tinyscript directory. SPECIFIER is a bare specifier of corpus/selection.xml's
   vendor records (zod, @xstate/store/undo); the program is the file it names, evaluated as a
   library entry (nothing called, nothing printed), with the import map draft.xq makes: the
   bare specifiers its module graph reaches. Paths are absolute, so the transcript may be
   written anywhere. A specifier its graph cannot resolve is an error naming it. :)

import module namespace graph = "urn:tinyscript:corpus:graph" at "corpus/tools/graph.xqm";
declare default element namespace "urn:tinyscript:corpus";
declare namespace file = "http://expath.org/ns/file";

declare variable $specifier external;
declare variable $name external;
declare variable $output external;

declare variable $corpus := resolve-uri('corpus/', static-base-uri());
declare variable $selection := doc(resolve-uri('selection.xml', $corpus))/selection;

declare function local:key($specifier as xs:string) as xs:string {
  if (matches($specifier, '^\.\.?/')) then resolve-uri($specifier, $corpus) else $specifier
};

declare variable $imports as map(*) := map:merge((
  $selection//package ! map:entry(local:key(@specifier), resolve-uri(@to, $corpus)),
  $selection/shim ! map:entry(string(@specifier), resolve-uri(@to, $corpus)),
  graph:defaults(static-base-uri())
), {'duplicates': 'use-first'});

declare variable $entry := if (map:contains($imports, $specifier)) then $imports($specifier)
  else error(xs:QName('local:entry'), 'no vendor package ' || $specifier || ' in corpus/selection.xml');
declare variable $modules := graph:walk($entry, $imports);
declare variable $unresolved := distinct-values($modules ! (
  let $from := ?path return ?unresolved ! (. || ' (from ' || replace($from, '^.*/vendor/', '') || ')')));
declare variable $used := distinct-values($modules ! graph:specifiers(?path))[
  not(starts-with(., './') or starts-with(., '../')) and map:contains($imports, .) and
  not(map:get(graph:defaults(static-base-uri()), .) = map:get($imports, .))];

if (exists($unresolved)) then
  error(xs:QName('local:unresolved'), 'unresolved: ' || string-join($unresolved, '; '))
else file:write($output, document {
  element {QName('urn:tinyscript:transcript', 'transcript')} {
    attribute name {$name},
    element {QName('urn:tinyscript:transcript', 'description')} {'The published entry ' || $specifier || ' (mise run real-code).'},
    element {QName('urn:tinyscript:transcript', 'program')} {
      attribute root {replace($entry, '[^/]*$', '')},
      attribute entry {replace($entry, '^.*/', '')},
      for $used-specifier in $used order by $used-specifier
      return element {QName('urn:tinyscript:transcript', 'import')} {
        attribute specifier {$used-specifier}, attribute {'to'} {map:get($imports, $used-specifier)}}
    }
  }
}, {'indent': true()})
