(: Common queries over a Tinyscript audit document (docs/audits/<subject>-<sha>.xml).
   Run via mise run audit:* or directly with sxml:
     sxml xquery --method=text --context-item=docs/audits/compiler-d1169c6c.xml --param=action=overview docs/audits/query.xq :)
declare default element namespace "https://www.tinyactors.dev/ns/tinyscript/audit";

declare variable $action external := 'overview';
declare variable $kind external := '';
declare variable $severity external := '';
declare variable $area external := '';
declare variable $status external := '';
declare variable $section external := '';
declare variable $id external := '';

declare function local:norm($node as node()?) as xs:string {
  normalize-space(string($node))
};

let $audit := /audit
let $findings := $audit/findings/finding
let $proposals := $audit/proposals/proposal
let $nl := "&#10;"
return
  if ($action = 'find') then
    if (exists($audit//*[@id = $id])) then 'yes' else 'no'

  else if ($action = 'list-line') then
    string-join((
      string($audit/@id),
      string($audit/@subject),
      string($audit/@commit),
      string($audit/@date),
      string($audit/@status),
      count($findings) || ' findings (' || count($findings[@status = 'open']) || ' open)',
      count($proposals) || ' proposals',
      local:norm($audit/title)
    ), "&#9;")

  else if ($action = 'overview') then
    string-join((
      local:norm($audit/title) || ' [' || $audit/@id || ']',
      '  subject: ' || $audit/@subject || '  commit: ' || $audit/@commit || '  date: ' || $audit/@date || '  status: ' || $audit/@status,
      '',
      'Findings (' || count($findings) || ' total):',
      '  by kind: ' || string-join(
        for $k in ('strength', 'weakness', 'ceiling', 'oddity', 'bug')
        let $n := count($findings[@kind = $k])
        where $n > 0
        return $k || '=' || $n, ', '),
      '  by severity: ' || string-join(
        for $s in ('high', 'medium', 'low', 'info')
        let $n := count($findings[@severity = $s])
        where $n > 0
        return $s || '=' || $n, ', '),
      '  by status: ' || string-join(
        for $st in ('open', 'accepted', 'addressed', 'superseded', 'wont-fix')
        let $n := count($findings[@status = $st])
        where $n > 0
        return $st || '=' || $n, ', '),
      '',
      'Sections:',
      for $sec in $audit/sections/section
      let $sf := $findings[@section = $sec/@id]
      let $sp := $proposals[@section = $sec/@id]
      return '  ' || $sec/@id || '  ' || local:norm($sec/title) || ' (' || count($sf) || ' findings, ' || count($sp) || ' proposals)',
      '',
      'Proposals (' || count($proposals) || '):',
      for $p in $proposals
      let $rec := $p/alternative[@id = $p/@recommended]
      return '  ' || $p/@id || ' [' || $p/@status || '] ' || local:norm($p/title) || ' -> ' || $rec/@id || (if ($p/@packet) then ' (' || $p/@packet || ')' else '')
    ), $nl) || $nl

  else if ($action = 'findings') then
    let $matched := $findings[
      ($kind = '' or @kind = $kind) and
      ($severity = '' or @severity = $severity) and
      ($area = '' or @area = $area) and
      ($status = '' or @status = $status) and
      ($section = '' or @section = $section)
    ]
    return if (empty($matched)) then
      'No findings matched the filter.' || $nl
    else
      string-join(
        for $f in $matched
        return $f/@id || '  [' || $f/@kind || '/' || $f/@severity || '/' || $f/@area || '/' || $f/@status || ']  ' || local:norm($f/title) || $nl ||
               '    ' || local:norm($f/summary),
        $nl
      ) || $nl

  else if ($action = 'proposals') then
    let $matched := $proposals[
      ($status = '' or @status = $status) and
      ($section = '' or @section = $section)
    ]
    return if (empty($matched)) then
      'No proposals matched the filter.' || $nl
    else
      string-join(
        for $p in $matched
        return string-join((
          $p/@id || '  [' || $p/@status || ']' || (if ($p/@packet) then '  packet=' || $p/@packet else '') || '  ' || local:norm($p/title),
          '  addresses: ' || string($p/@addresses),
          for $a in $p/alternative
          let $mark := if ($a/@id = $p/@recommended) then '* ' else '  '
          return '  ' || $mark || $a/@id || ': ' || local:norm($a/title) ||
                 ' (+' || count($a/pros/point) || '/-' || count($a/cons/point) || ')'
        ), $nl),
        $nl || $nl
      ) || $nl

  else if ($action = 'goals') then
    string-join(
      for $g in $audit/goals/goal
      let $pros := count($proposals/alternative/pros/point[@goal = $g/@id])
      let $cons := count($proposals/alternative/cons/point[@goal = $g/@id])
      return $g/@id || '  ' || $g/@title || (if ($g/@ref) then ' (spec: ' || $g/@ref || ')' else '') ||
             ' [pros=' || $pros || ', cons=' || $cons || ']' || $nl ||
             '  ' || local:norm($g),
      $nl
    ) || $nl

  else if ($action = 'refs') then
    let $target := $audit//*[@id = $id]
    return if (empty($target)) then
      error((), 'No entry with id ' || $id || ' in ' || $audit/@id)
    else if (local-name($target) = 'finding') then
      let $by := $proposals[tokenize(string(@addresses)) = $id]
      return string-join((
        'finding ' || $id || ': ' || local:norm($target/title),
        '  section: ' || $target/@section,
        if ($target/@decisions) then '  decisions: ' || $target/@decisions else (),
        if ($target/@addressed-by) then '  addressed-by: ' || $target/@addressed-by else (),
        '  addressed by proposals: ' || (if (exists($by)) then string-join($by/@id ! string(.), ', ') else '(none)')
      ), $nl) || $nl
    else if (local-name($target) = 'proposal') then
      string-join((
        'proposal ' || $id || ': ' || local:norm($target/title),
        '  section: ' || $target/@section,
        if ($target/@packet) then '  packet: ' || $target/@packet else (),
        '  recommended: ' || $target/@recommended,
        '  addresses findings:',
        for $fid in tokenize(string($target/@addresses))
        let $f := $findings[@id = $fid]
        return '    ' || $fid || ' [' || $f/@kind || '/' || $f/@severity || '] ' || local:norm($f/title),
        '  alternatives:',
        for $a in $target/alternative
        return '    ' || $a/@id || (if ($a/@id = $target/@recommended) then ' (recommended)' else '') || ': ' || local:norm($a/title)
      ), $nl) || $nl
    else if (local-name($target) = 'goal') then
      string-join((
        'goal ' || $id || ': ' || $target/@title,
        '  cited in pros:',
        for $pt in $proposals/alternative/pros/point[@goal = $id]
        return '    ' || $pt/../../../@id || ' / ' || $pt/../../@id || ': ' || local:norm($pt),
        '  cited in cons:',
        for $pt in $proposals/alternative/cons/point[@goal = $id]
        return '    ' || $pt/../../../@id || ' / ' || $pt/../../@id || ': ' || local:norm($pt)
      ), $nl) || $nl
    else if (local-name($target) = 'section') then
      string-join((
        'section ' || $id || ': ' || local:norm($target/title),
        '  findings:',
        for $f in $findings[@section = $id]
        return '    ' || $f/@id || ' [' || $f/@kind || '/' || $f/@severity || '] ' || local:norm($f/title),
        '  proposals:',
        for $p in $proposals[@section = $id]
        return '    ' || $p/@id || ' [' || $p/@status || '] ' || local:norm($p/title)
      ), $nl) || $nl
    else if (local-name($target) = 'alternative') then
      let $p := $target/..
      return string-join((
        'alternative ' || $id || ' of ' || $p/@id || (if ($p/@recommended = $id) then ' (recommended)' else '') || ': ' || local:norm($target/title),
        '  goals in pros: ' || string-join(distinct-values($target/pros/point/@goal ! string(.)), ', '),
        '  goals in cons: ' || string-join(distinct-values($target/cons/point/@goal ! string(.)), ', ')
      ), $nl) || $nl
    else
      local-name($target) || ' ' || $id || $nl

  else
    error((), 'Unknown audit query action: ' || $action)
