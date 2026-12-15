(: Queries over the work files (work/*.xml), for mise run work (mise/lib/tinyscript/work.rb).
   $files: the audit files' absolute paths, joined by '|'; $priorities and $spec: paths.
   action=records  one line per item and per measured keep: its fields, each
                   encode-for-uri'd, joined by tabs (the task runs the measures);
   action=check    one line per broken reference between the files and the plan;
   action=show     the item or keep named by $id, as text. :)
declare variable $action external := 'records';
declare variable $files external;
declare variable $priorities external;
declare variable $spec external := '';
declare variable $id external := '';

declare function local:text($node as node()?) as xs:string { normalize-space(string($node)) };
declare function local:line($fields as xs:string*) as xs:string { string-join($fields ! encode-for-uri(.), '&#9;') };
declare function local:refs($evidence as element()?) as xs:string {
  string-join($evidence/ref ! (@path || (if (@lines) then ':' || @lines else '')), ' ')
};
declare function local:measure($m as element()?) as xs:string* {
  (if ($m/@at-most) then 'at-most' else 'at-least', string(($m/@at-most, $m/@at-least)[1]), string($m/@baseline), string($m))
};

let $paths := tokenize($files, '\|')
let $audits := $paths ! doc(.)/audit
let $path := function($audit as element()) as xs:string { $paths[doc(.)/audit/@id = $audit/@id][1] }
let $order := doc($priorities)/priorities/priority
let $items := $audits/item
let $nl := '&#10;'
return
  if ($action = 'priorities') then
    string-join($order ! local:line((@id, @title)), $nl)
  else if ($action = 'records') then
    string-join((
      for $item in $items
      let $cleared := $item/cleared
      return local:line(('item', $item/../@id, $item/@id, $item/@priority, $item/@kind, $item/@verdict, $item/@effort,
        string($item/@after), local:text($item/title), local:measure($item/measure), local:refs($item/evidence),
        if ($cleared) then string-join(($cleared/@date, $cleared/@commit, $cleared/@value, $cleared/@met), ' ') else '',
        local:text($cleared), $path($item/..))),
      for $keep in $audits/keep[measure]
      return local:line(('keep', $keep/../@id, $keep/@id, '', '', '', '', '', local:text($keep/title),
        local:measure($keep/measure), local:refs($keep/evidence), '', '', $path($keep/..)))), $nl)
  else if ($action = 'check') then
    let $ids := ($items/@id, $audits/keep/@id) ! string(.)
    let $packets := if ($spec = '') then () else doc($spec)/tinyscript/plan//packet
    return string-join((
      for $d in distinct-values($ids) where count($ids[. = $d]) gt 1 return 'the id ' || $d || ' is used more than once',
      for $a in distinct-values($audits/@id) where count($audits[@id = $a]) gt 1 return 'two audits are named ' || $a,
      $items[not(@priority = $order/@id)] ! (@id || ' names an unknown priority: ' || @priority),
      for $item in $items, $after in tokenize($item/@after) where not($after = $items/@id) return $item/@id || ' comes after an unknown item: ' || $after,
      for $from in $items/from where exists($packets) and not($packets[@id = $from/@packet]/@status = 'moved')
        return $from/../@id || ' carries on from ' || $from/@packet || ', which is not a moved packet of the plan',
      for $packet in $packets[@status = 'moved'], $work in tokenize($packet/@work) where not($work = $items/@id)
        return 'the plan''s packet ' || $packet/@id || ' moved to an unknown item: ' || $work,
      $packets[@status = ('todo', 'doing', 'later')] ! ('the plan''s packet ' || @id || ' is still ' || @status || ': outstanding work lives in work/')
    ), $nl)
  else if ($action = 'show') then
    let $entry := ($items, $audits/keep)[@id = $id]
    return if (empty($entry)) then error((), 'No item or keep ' || $id)
    else string-join((
      $entry/@id || ': ' || local:text($entry/title),
      '  audit: ' || $entry/../@id || ' (' || $entry/../@date || ', at ' || $entry/../@commit || ')',
      if ($entry/self::item) then (
        '  priority: ' || $entry/@priority || ' (' || $order[@id = $entry/@priority]/@title || ')',
        '  kind: ' || $entry/@kind || '   verdict: ' || $entry/@verdict || '   effort: ' || $entry/@effort,
        if ($entry/@after) then '  after: ' || $entry/@after else (),
        if ($entry/from) then '  from the plan: ' || string-join($entry/from/@packet, ' ') else (),
        '', 'Problem', '  ' || local:text($entry/problem)) else ('', 'Why keep it', '  ' || local:text($entry/why)),
      if ($entry/evidence) then ('', 'Evidence', $entry/evidence/ref ! ('  ' || @path || (if (@lines) then ':' || @lines else '') || (if (local:text(.) != '') then '  ' || local:text(.) else ''))) else (),
      if ($entry/self::item) then ('', 'Solution', '  ' || local:text($entry/solution), '', 'Done when', '  ' || local:text($entry/done)) else (),
      if ($entry/measure) then ('', 'Measure (' || (if ($entry/measure/@at-most) then 'at most ' || $entry/measure/@at-most else 'at least ' || $entry/measure/@at-least) || '; ' || $entry/measure/@baseline || ' when written)',
        '  ' || local:text($entry/measure)) else (),
      if ($entry/cleared) then ('', 'Cleared ' || $entry/cleared/@date || ' at ' || $entry/cleared/@commit || ', measuring ' || $entry/cleared/@value
        || (if (local:text($entry/cleared) != '') then ': ' || local:text($entry/cleared) else '')) else ()
    ), $nl)
  else error((), 'Unknown action ' || $action)
