(: The tiers: build/census/tiers.xml from the census's lines
   ($dir/files/<id>.tsv), the mapping of census keys to the specification
   (census/keys.xml) and the specification itself (the context item).

   A file uses a feature or member when it uses any census key mapped to it.
   Its frequency is the share of each project's parsed files that use it,
   averaged over the projects, rounded to four places; "projects" counts the
   projects with at least one such file, "everyday-projects" those where the
   share is at least 2 %. The tier rule of packet p0-census:

     everyday  used by at least 2 % of the files in at least four projects;
     complete  otherwise.

   "excluded" is never computed: it is a decision, which the specification's
   status keeps. A feature or member no key maps to has measured="false".

   Written, sorted: every feature of <features> (by its key area:name), every
   catalog item a key maps to and every <member-coverage> member (by area and
   path), the keys that map to nothing (every syntax, operator and global key;
   the member keys, .name and @Global.name, used by at least 1 % of files on
   average, and how many more), the keys keys.xml ignores, with why, and the features no key maps
   to. A reference in keys.xml to a feature or item that does not exist is an
   error.

   Run from the tinyscript directory with
     sxml xquery --context-item=spec/tinyscript.xml --param=dir=build/census census/tiers.xq :)
declare variable $dir external := 'build/census';
declare variable $keys-file external := 'census/keys.xml';
declare variable $threshold := 0.02;
declare variable $everyday-projects := 4;
declare variable $member-listing := 0.01;
declare option Q{http://www.w3.org/2010/xslt-xquery-serialization}indent "yes";

declare function local:member-id($area as xs:string, $path as xs:string) as xs:string {
  'm ' || $area || '/' || $path
};

let $spec := /tinyscript
let $keys := doc($keys-file)/keys
let $census := doc($dir || '/census.xml')/census
let $catalog := doc(string($spec/member-coverage/@catalog))/inventory
let $feature-ids := $spec/features/feature ! ('f ' || @area || ':' || @name)
let $item-ids := $catalog/area/item ! local:member-id(../@name, @path)
let $builtins := $catalog/area[@name = 'builtins']/item/@path ! string()

(: Every reference of keys.xml exists. :)
let $references := ($keys/key/feature ! ('f ' || @ref),
                    $keys/key/member ! local:member-id((@area, 'builtins')[1], @path))
let $missing := $references[not(. = ($feature-ids, $item-ids))]
return if (exists($missing))
then error((), 'census/keys.xml names what the specification does not have: ' ||
              string-join(distinct-values($missing), ', '))
else

let $explicit := map:merge(
  for $key in $keys/key
  return map:entry(string($key/@name), (
    $key/feature ! ('f ' || @ref),
    $key/member ! local:member-id((@area, 'builtins')[1], @path))))
let $ignored := $keys/ignore/@name ! string()
let $is-item := map:merge($item-ids ! map:entry(., true()))
(: A member item is Owner.name, or Namespace.Class.name under Intl, Temporal
   and WebAssembly, but not the constructor item Owner.Owner. A static one,
   one whose specification anchor is sec-<its path in lower case> (Math.max,
   Object.keys, Promise.resolve, Temporal.Duration.from), is mapped from
   @Owner.name, where the census knows the receiver (it sees no receiver of
   two parts, so Temporal.Duration.from stays unused); every other member
   item from .name. :)
let $member-items := $catalog/area[@name = 'builtins']/item[
  let $segments := tokenize(@path, '\.')
  return (count($segments) = 2 or
          (count($segments) = 3 and $segments[1] = ('Intl', 'Temporal', 'WebAssembly')))
         and $segments[last()] != $segments[last() - 1]]
let $static := $member-items[substring-after(@spec, '#') = 'sec-' || lower-case(@path)]
let $by-name := map:merge(
  for $item in $member-items except $static
  group by $name := tokenize($item/@path, '\.')[last()]
  return map:entry($name, $item/@path ! local:member-id('builtins', .)))
(: A member item of a class of Intl, Temporal or WebAssembly counts in a file
   only when the file names that global: their objects come from nowhere else,
   so .add alone is not Temporal.Duration.add. :)
let $gate := map:merge(
  for $item in $member-items[count(tokenize(@path, '\.')) = 3]
  return map:entry(local:member-id('builtins', $item/@path),
                   '@' || substring-before($item/@path, '.')))
let $targets := map:merge(
  for $key in distinct-values(($census/key/@name, $keys/key/@name,
                                 $builtins[not(contains(., '.'))] ! ('@' || .),
                                 $spec/features/feature[@area = 'built-in']/@name ! ('@' || .),
                                 map:keys($by-name) ! ('.' || .),
                                 $static/@path ! ('@' || .)))
  let $mapped := distinct-values((
    $explicit($key),
    if (starts-with($key, '.')) then $by-name(substring($key, 2))
    else if (starts-with($key, '@')) then (
      ('f built-in:' || substring($key, 2))[not(contains(., '.'))][. = $feature-ids],
      (substring($key, 2), substring($key, 2)[not(contains(., '.'))] ! (. || '.' || .))
        ! local:member-id('builtins', .)[map:contains($is-item, .)])
    else ()))
  where exists($mapped)
  return map:entry($key, $mapped))
let $mapped-by := map:merge(
  for $key in map:keys($targets)
  for $target in $targets($key)
  group by $target
  return map:entry($target, sort($key)))

let $projects :=
  for $project in $census/project
  let $rows := unparsed-text-lines($dir || '/files/' || $project/@id || '.tsv')[.]
               ! substring-after(substring-after(., '&#9;'), '&#9;')[not(starts-with(., '!'))]
  return map {
    'id': string($project/@id),
    'parsed': count($rows),
    'counts': map:merge(
      for $row in $rows
      let $keys := tokenize($row, ' ')
      for $target in distinct-values($keys ! $targets(.))
      where empty($gate($target)) or $gate($target) = $keys
      let $file := 1
      group by $target
      return map:entry($target, count($file))) }

let $measure := function($id as xs:string) as attribute()* {
  let $uses := $projects ! map {
    'files': (?counts($id), 0)[1],
    'share': if (?parsed = 0) then 0 else (?counts($id), 0)[1] div ?parsed }
  let $wide := count($uses[?share >= $threshold])
  return if (empty($mapped-by($id))) then (
    attribute frequency { '0.0000' }, attribute projects { 0 },
    attribute everyday-projects { 0 }, attribute tier { 'complete' },
    attribute measured { 'false' })
  else (
    attribute frequency { format-number(avg($uses?share), '0.0000') },
    attribute projects { count($uses[?files > 0]) },
    attribute everyday-projects { $wide },
    attribute tier { if ($wide >= $everyday-projects) then 'everyday' else 'complete' },
    attribute keys { string-join($mapped-by($id), ' ') })
}
let $status := map:merge(
  for $area in distinct-values($catalog/area/@name)
  let $coverage := doc($dir || '/coverage' ||
                       (if ($area = 'builtins') then '' else '-' || $area) || '.xml')/coverage
  for $item in $coverage/item
  return map:entry(local:member-id($area, $item/@path), string($item/@status)))
let $claimed := $spec/member-coverage/member ! local:member-id((@area, 'builtins')[1], @path)
let $members := sort(distinct-values((
  map:keys($mapped-by)[starts-with(., 'm ')], $claimed)))

return
<tiers census="build/census/census.xml" keys="census/keys.xml"
       rule="everyday when used by at least 2 % of files in at least four projects; otherwise complete"
       threshold="{$threshold}" everyday-projects="{$everyday-projects}">{
  for $feature in $spec/features/feature
  let $key := $feature/@area || ':' || $feature/@name
  order by $key
  return <feature key="{$key}" status="{$feature/@status}">{$measure('f ' || $key)}</feature>,

  for $id in $members
  let $area := substring-before(substring($id, 3), '/')
  let $path := substring-after($id, '/')
  return <member area="{$area}" path="{$path}" status="{($status($id), 'uncatalogued')[1]}"
                 claimed="{$id = $claimed}">{$measure($id)}</member>,

  let $unmapped := $census/key[not(map:contains($targets, string(@name))) and not(@name = $ignored)]
  let $shown := $unmapped[not(starts-with(@name, '.') or (starts-with(@name, '@') and contains(@name, '.')))
                           or number(@share) >= $member-listing]
  return <unmapped members-not-shown="{count($unmapped) - count($shown)}"
                   member-listing="{$member-listing}">{
    for $key in $shown
    order by number($key/@share) descending, string($key/@name)
    return <key name="{$key/@name}" share="{$key/@share}" projects="{$key/@projects}"
                everyday-projects="{$key/@everyday-projects}"/>
  }</unmapped>,

  <ignored>{
    for $ignore in $keys/ignore
    let $key := $census/key[@name = $ignore/@name]
    order by string($ignore/@name)
    return <key name="{$ignore/@name}" share="{($key/@share, '0.0000')[1]}">{string($ignore)}</key>
  }</ignored>,

  <features-without-key>{
    for $feature in $spec/features/feature
    let $key := $feature/@area || ':' || $feature/@name
    where empty($mapped-by('f ' || $key))
    order by $key
    return <feature key="{$key}" status="{$feature/@status}"/>
  }</features-without-key>
}</tiers>
