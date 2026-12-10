xquery version "4.0";
(: The Markdown of a component's snapshot, made to stand alone in its
   release repository (Release.mirror_tree in mise/lib/release.rb; the
   rules are mirror.xml's, mirror.xsd their structure).

   Every Markdown file of the snapshot is parsed with tree-sitter, so only
   real link destinations are read: inline links, images, reference
   definitions, and the href and src of inline HTML. Code blocks and code
   spans hold none. A relative destination is resolved against the file's
   place in the monorepo and must name a file or directory of the
   monorepo at the release commit (or of the snapshot), or the snapshot
   fails. One that leaves the directory is rewritten as mirror.xml says;
   its query and anchor are kept, and nothing else in the file changes.
   README.md gets the notice under its first heading.

   It rewrites the files it changes in $files, where Release extracted
   them, and prints one line per result, tab-separated:
     file    <path>                    a file it changed or created
     copy    <from>    <to>            a monorepo file the snapshot carries
     link    <path>    <old>    <new>  a destination it rewrote
     broken  <path>    <link>   <why>  a destination with no target :)

declare variable $rules as xs:string external;          (: mirror.xml :)
declare variable $files as xs:string external;          (: the snapshot's Markdown files :)
declare variable $tree as xs:string external;           (: "<type> <path>" per entry of the snapshot :)
declare variable $monorepo-tree as xs:string external;  (: the same, of the monorepo at $commit :)
declare variable $directory as xs:string external;      (: the component, which names its release repository :)
declare variable $source as xs:string external;         (: where its files are in the monorepo :)
declare variable $commit as xs:string external;
declare variable $tag as xs:string external;            (: the release tag; '' for a development build :)
declare variable $github as xs:string external;         (: https://github.com :)
declare variable $organization as xs:string external;
declare variable $monorepo as xs:string external;       (: <organization>/<repository> :)

declare variable $mirror := doc($rules)/mirror;
declare variable $nl := '&#10;';
declare variable $tab := '&#9;';

(: path => type ("blob", "tree", "commit") of each entry of a listing. :)
declare function local:listing($file as xs:string) as map(*) {
  map:merge(
    for $line in tokenize(file:read-text($file), '\n')[. ne '']
    return map:entry(substring-after($line, ' '), substring-before($line, ' '))
  )
};

declare variable $snapshot-paths := local:listing($tree);
declare variable $monorepo-paths := local:listing($monorepo-tree);
declare variable $source-segments := tokenize($source, '/');
declare variable $monorepo-url := $github || '/' || $monorepo;

(: The copies this snapshot takes: those whose destination it lacks. :)
declare variable $copies := $mirror/copies/copy[not(map:contains($snapshot-paths, string(@to)))];

(: `rest` applied to `done`, both path segments; a ".." above the root
   raises local:above. :)
declare function local:normalize($done as xs:string*, $rest as xs:string*) as xs:string* {
  if (empty($rest)) then $done
  else
    let $segment := head($rest)
    return
      if ($segment = ('', '.')) then local:normalize($done, tail($rest))
      else if ($segment eq '..') then
        if (empty($done)) then error(QName('urn:local', 'above'))
        else local:normalize($done[position() lt last()], tail($rest))
      else local:normalize(($done, $segment), tail($rest))
};

(: The relative path from the directory `from` to `to`, both segments. :)
declare function local:relative($from as xs:string*, $to as xs:string*) as xs:string {
  if (exists($from) and exists($to) and $from[1] eq $to[1]) then local:relative(tail($from), tail($to))
  else (string-join(($from ! '..', $to), '/')[. ne ''], './')[1]
};

declare function local:decode($segment as xs:string) as xs:string {
  if (contains($segment, '%')) then decode-from-uri(replace($segment, '\+', '%2B')) else $segment
};

(: The link destinations of a parsed Markdown file. sxml parses a fenced
   block's code in its info string's language (```html, ```markdown), so
   what is under a code block or a code span is left out. :)
declare function local:destinations($document as node()) as element()* {
  ($document//link_destination,
   $document//attribute[lower-case(normalize-space(attribute_name)) = ('href', 'src')]
            /(quoted_attribute_value/attribute_value, attribute_value))
  [not(ancestor::fenced_code_block or ancestor::indented_code_block or ancestor::code_span)]
};

(: Whether the snapshot's file `file` is one of its component's
   <verbatim> paths: a file, or a directory when the path ends in "/". :)
declare function local:verbatim($file as xs:string) as xs:boolean {
  some $path in $mirror/components/component[@directory eq $directory]/verbatim/@path
  satisfies (if (ends-with($path, '/')) then starts-with($file, $path) else $file eq $path)
};

(: What becomes of the destination `raw` in the snapshot's file `file`:
   a map with "link", its new text, when it changes; with "broken", why,
   when its target does not exist; empty when it stays. :)
declare function local:resolve($file as xs:string, $raw as xs:string) as map(*) {
  let $bracketed := starts-with($raw, '<') and ends-with($raw, '>')
  let $url := if ($bracketed) then substring($raw, 2, string-length($raw) - 2) else $raw
  let $path := replace($url, '[?#].*$', '', 's')
  let $suffix := substring($url, string-length($path) + 1)
  return
    if ($path eq '' or matches($url, '^([A-Za-z][A-Za-z0-9+.\-]*:|//)')) then map { }
    else
      let $absolute := starts-with($path, '/')
      let $here := tokenize($file, '/')[position() lt last()]
      let $segments := try {
        local:normalize((), ((if ($absolute) then () else ($source-segments, $here)), tokenize($path, '/')))
      } catch * { '..' }
      let $target := string-join($segments ! local:decode(.), '/')
      let $inside := $target eq $source or starts-with($target, $source || '/')
      let $within := if ($inside) then $segments[position() gt count($source-segments)] else ()
      let $type := if ($target eq '') then 'tree'
                   else ($monorepo-paths($target),
                         if ($inside) then $snapshot-paths(string-join($within ! local:decode(.), '/')) else ())[1]
      let $wrap := function($link) { map { 'link': if ($bracketed) then '<' || $link || '>' else $link } }
      return
        if ($segments[1] eq '..' and empty($segments[2])) then
          map { 'broken': 'leaves the monorepo' }
        else if (empty($type)) then
          map { 'broken': 'no such file or directory in ' || $monorepo || ' at ' || $commit }
        else if ($inside) then
          if ($absolute) then $wrap(local:relative($here, $within) || $suffix) else map { }
        else if ($copies[@from eq $target]) then
          $wrap(local:relative($here, tokenize($copies[@from eq $target][1]/@to, '/')) || $suffix)
        else if ($mirror/components/component[@directory eq $target]) then
          $wrap($github || '/' || $organization || '/' || $target || $suffix)
        else
          $wrap(string-join(($monorepo-url, if ($type eq 'blob') then 'blob' else 'tree', $commit, $segments), '/')
                || $suffix)
};

(: The notice, a GitHub note: mirror.xml's text with its placeholders
   filled in. :)
declare function local:notice() as xs:string {
  let $short := substring($commit, 1, 7)
  let $commit-link := '[`' || $short || '`](' || $monorepo-url || '/commit/' || $commit || ')'
  let $parts :=
    for $node in $mirror/notice/node()
    return typeswitch ($node)
      case element(source) return
        '[`' || $source || '/`](' || $monorepo-url || '/tree/' || $commit || '/' || $source || ')'
      case element(monorepo) return '[' || $monorepo || '](' || $monorepo-url || ')'
      case element(revision) return
        if ($tag ne '') then '`' || $tag || '` (commit ' || $commit-link || ')' else 'commit ' || $commit-link
      default return string($node)
  return '> [!NOTE]' || $nl || '> ' || normalize-space(string-join($parts)) || $nl
};

(: The notice to put before `next`, the text that follows it: with a
   blank line after it unless `next` starts with one, so the next
   paragraph does not continue the quote. :)
declare function local:notice-before($next as xs:string) as xs:string {
  local:notice() || (if ($next eq '' or starts-with($next, $nl)) then '' else $nl)
};

let $markdown := sort(file:list($files, true())[ends-with(., '.md')] ! replace(., '\\', '/'))
let $results :=
  for $file in $markdown
  let $text := file:read-text($files || '/' || $file)
  let $document := tree-sitter:parse($text, 'markdown')
  let $readme := $file eq 'README.md'
  let $checked := not(local:verbatim($file))
  let $changed :=
    copy $copy := $document
    modify (
      for $node in local:destinations($copy)[$checked]
      let $link := local:resolve($file, string($node))?link
      where exists($link)
      return replace value of node $node with $link,
      if ($readme) then
        let $heading := ($copy//atx_heading[atx_h1_marker] | $copy//setext_heading[setext_h1_underline])[1]
        return if ($heading)
               then insert node text { $nl || local:notice-before(string-join($heading/following::text())) }
                    after $heading
               else insert node text { local:notice-before($text) } as first into $copy
      else ()
    )
    return string($copy)
  return (
    for $node in local:destinations($document)[$checked]
    let $result := local:resolve($file, string($node))
    return (
      if (exists($result?broken)) then string-join(('broken', $file, string($node), $result?broken), $tab) else (),
      if (exists($result?link)) then string-join(('link', $file, string($node), $result?link), $tab) else ()
    ),
    if ($changed eq $text) then ()
    else if (string($document) ne $text) then
      string-join(('broken', $file, '', 'its parse does not give back its text, so it cannot be rewritten'), $tab)
    else (file:write-text($files || '/' || $file, $changed), 'file' || $tab || $file)
  )
let $readme :=
  if ($markdown = 'README.md') then ()
  else (file:write-text($files || '/README.md', '# ' || $directory || $nl || $nl || local:notice()),
        'file' || $tab || 'README.md')
let $copied :=
  for $copy in $copies
  return if (map:contains($monorepo-paths, string($copy/@from)))
         then string-join(('copy', $copy/@from, $copy/@to), $tab)
         else string-join(('broken', 'mirror.xml', $copy/@from, 'a copy from no such file'), $tab)
return string-join(($results, $readme, $copied) ! (. || $nl))
