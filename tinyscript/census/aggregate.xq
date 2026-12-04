(: The census's aggregate: build/census/census.xml from the lines of
   spec/census.xq, one file of them a project ($dir/files/<id>.tsv:
   role, path and keys, separated by tabs, or "!CODE" for keys when sxml
   refused the file) and each project's selection ($dir/select/<id>.xml).

   For every census key: per project, the number of parsed files that use it
   and the number of parsed files; its share, the mean over the projects of
   the fraction of each project's files that use it (so that one large
   project does not dominate), rounded to four places; the number of projects
   using it at all, and the number using it in at least 2 % of their files.
   Keys and projects are sorted by codepoint, so a run on the same files
   writes the same bytes.

   Run from the tinyscript directory with
     sxml xquery --context-item=spec/tinyscript.xml --param=dir=build/census census/aggregate.xq :)
declare variable $dir external := 'build/census';
declare variable $threshold := 0.02;
declare option Q{http://www.w3.org/2010/xslt-xquery-serialization}indent "yes";

let $projects :=
  for $project in //corpus/project
  let $id := string($project/@id)
  order by $id
  let $lines := unparsed-text-lines($dir || '/files/' || $id || '.tsv')[.]
  let $rows := $lines ! array { tokenize(., '&#9;') }
  return map {
    'project': $project,
    'selection': doc($dir || '/select/' || $id || '.xml')/selection,
    'parsed': $rows[not(starts-with(?3, '!'))],
    'refused': $rows[starts-with(?3, '!')] }
let $counts := $projects ! map:merge(
  for $key in ?parsed ! tokenize(?3, ' ')
  let $file := 1
  group by $key
  return map:entry($key, count($file)))
return
<census corpus="spec/tinyscript.xml" census="spec/census.xq" threshold="{$threshold}">{
  for $p in $projects
  let $parsed := $p?parsed
  return <project id="{$p?project/@id}" commit="{$p?project/@commit}"
    candidates="{$p?selection/@candidates}" selected="{$p?selection/@selected}"
    library="{count($parsed[?1 = 'library'])}" application="{count($parsed[?1 = 'application'])}" example="{count($parsed[?1 = 'example'])}"
    parsed="{count($parsed)}" refused="{count($p?refused)}">{
    $p?selection/rule,
    for $row in $p?refused
    return <refused path="{$row?2}" code="{substring($row?3, 2)}"/>
  }</project>,
  let $keys := sort(distinct-values($counts ! map:keys(.)))
  for $key in $keys
  let $uses :=
    for $p at $i in $projects
    let $files := ($counts[$i]($key), 0)[1]
    let $of := count($p?parsed)
    return map { 'id': string($p?project/@id), 'files': $files, 'of': $of,
                 'share': if ($of = 0) then 0 else $files div $of }
  return <key name="{$key}"
    share="{format-number(avg($uses?share), '0.0000')}"
    projects="{count($uses[?files > 0])}"
    everyday-projects="{count($uses[?share >= $threshold])}">{
    for $use in $uses[?files > 0]
    return <use project="{$use?id}" files="{$use?files}" of="{$use?of}"/>
  }</key>
}</census>
