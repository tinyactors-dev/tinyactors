(: The draft transcript of one selected program, for the recorder.

   sxml xquery --allow-file-access --param=name=NAME --param=output=DRAFT.xml \
     corpus/tools/draft.xq

   Run from the tinyscript directory. The program is corpus/selection.xml's
   <program name="NAME">. Its <program> element is made from the selection:
   the root and entry, the runner or export, and an import map holding the
   bare specifiers its module graph reaches (packages of the corpus, the
   vendored dependencies, the shims) and the path specifiers that redirect
   a library's source files its graph reaches to the library's published
   JavaScript. A test file that uses vitest's globals
   gets an entry of its own, corpus/programs/NAME.js, which installs them
   (tests/lib/vitest-globals.js) before it imports the test; this query
   writes it. When corpus/transcripts/NAME.xml exists, its description,
   clock, requests and advances are kept: the requests' replies answer the
   recorder in order (their arguments are recorded again). A bare specifier
   no entry maps is an error naming it. :)

import module namespace graph = "urn:tinyscript:corpus:graph" at "corpus/tools/graph.xqm";
import schema default element namespace "urn:tinyscript:corpus" at "corpus/selection.xsd";

declare namespace t = "urn:tinyscript:transcript";
declare namespace file = "http://expath.org/ns/file";

declare variable $name external;
declare variable $output external;

declare variable $corpus := resolve-uri('corpus/', static-base-uri());
declare variable $selection := (validate strict { doc(resolve-uri('selection.xml', $corpus)) })/selection;
declare variable $program := let $found := $selection/project/program[@name = $name]
  return if (exists($found)) then $found else error(xs:QName('local:program'), 'no program ' || $name || ' in corpus/selection.xml');
declare variable $project := $program/..;
declare variable $transcripts := resolve-uri('transcripts/', $corpus);
declare variable $existing := resolve-uri($name || '.xml', $transcripts);

(: Every bare specifier of the selection, as an absolute URI, and every
   path one (./upstream/..., a library's source redirected to its published
   JavaScript) as the absolute URI of the file it redirects. :)
declare function local:key($specifier as xs:string) as xs:string {
  if (matches($specifier, '^\.\.?/')) then resolve-uri($specifier, $corpus) else $specifier
};

declare variable $imports as map(*) := map:merge((
  $selection//package ! map:entry(local:key(@specifier), resolve-uri(@to, $corpus)),
  $selection/shim ! map:entry(string(@specifier), resolve-uri(@to, $corpus)),
  graph:defaults(static-base-uri())
), {'duplicates': 'use-first'});

declare variable $upstream := resolve-uri('upstream/' || $project/@id || '/', $corpus);
(: The program's file, or its published replacement when the selection
   redirects it (a library entry point taken from its package). :)
declare variable $file := let $source := resolve-uri($program/@path, $upstream)
  return if (map:contains($imports, $source)) then map:get($imports, $source) else $source;
declare variable $wrapper := resolve-uri('programs/' || $name || '.js', $corpus);

(: The path from the transcripts directory to a URI under corpus/ or tinyscript/. :)
declare function local:relative($uri as xs:string) as xs:string {
  if (starts-with($uri, $corpus)) then '../' || substring-after($uri, $corpus)
  else '../../' || substring-after($uri, resolve-uri('../', $corpus))
};

declare variable $entry := if ($program/@globals = 'vitest') then (
  file:write-text($wrapper,
    '// ' || $name || ': ' || $project/@id || '/' || $program/@path ||
    ' with vitest''s globals installed first,&#10;// as the project''s vitest configuration sets them. Written by corpus/tools/draft.xq.&#10;' ||
    'import "../../tests/lib/vitest-globals.js";&#10;' ||
    'import "../upstream/' || $project/@id || '/' || $program/@path || '";&#10;'),
  $wrapper) else $file;

declare variable $modules := graph:walk($entry, $imports);
declare variable $unresolved := distinct-values($modules ! (
  let $from := ?path return ?unresolved ! (. || ' (from ' || $from || ')')));
declare variable $used := distinct-values($modules ! graph:specifiers(?path))[
  not(starts-with(., './') or starts-with(., '../')) and map:contains($imports, .) and
  not(map:get(graph:defaults(static-base-uri()), .) = map:get($imports, .))];

(: The redirected files a relative specifier of the program names. :)
declare variable $redirected := distinct-values($modules ! (
  let $from := ?path
  return graph:specifiers($from)[starts-with(., './') or starts-with(., '../')] !
    graph:file(resolve-uri(., $from))))[map:contains($imports, .) and starts-with(., $corpus)];

declare variable $old := if (doc-available($existing)) then doc($existing)/t:transcript else ();

if (exists($unresolved)) then
  error(xs:QName('local:unresolved'), $name || ': unresolved: ' || string-join($unresolved, '; '))
else
  let $document := document {
    element {QName('urn:tinyscript:transcript', 'transcript')} {
      attribute name {$name},
      ($old/t:description, element {QName('urn:tinyscript:transcript', 'description')} {
        normalize-space(($program/description, $project/@id || ': ' || $program/@path)[1])})[1],
      element {QName('urn:tinyscript:transcript', 'program')} {
        attribute root {local:relative(replace($entry, '[^/]*$', ''))},
        attribute entry {replace($entry, '^.*/', '')},
        if ($program/@kind = 'test') then attribute runner {'vitest'} else (),
        $program/@export,
        for $specifier in $used order by $specifier
        return element {QName('urn:tinyscript:transcript', 'import')} {attribute specifier {$specifier},
                                 attribute {'to'} {local:relative(map:get($imports, $specifier))}},
        for $file in $redirected order by $file
        return element {QName('urn:tinyscript:transcript', 'import')} {attribute specifier {local:relative($file)},
                                 attribute {'to'} {local:relative(map:get($imports, $file))}}
      },
      $old/t:clock,
      $old/(t:request | t:advance)
    }
  }
  return file:write($output, $document, {'indent': true()})
