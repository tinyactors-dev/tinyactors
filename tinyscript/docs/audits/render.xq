(: Render a Tinyscript audit document (docs/audits/<subject>-<sha>.xml) as Markdown.
   Detail levels ($level):
     toc     - metadata and table of contents (sections, finding/proposal ids and titles)
     summary - executive summary, goals, section summaries, finding summaries, proposal recommendations
     full    - complete audit with full findings, scenarios, evidence, alternatives, pros/cons, and rationale
     entry   - one entry ($entry = finding, proposal, section, goal, or alternative id) in full :)
declare default element namespace "https://www.tinyactors.dev/ns/tinyscript/audit";

declare variable $level external := 'summary';
declare variable $entry external := '';

declare variable $nl := "&#10;";
declare variable $nl2 := "&#10;&#10;";

declare function local:norm($node as node()?) as xs:string {
  normalize-space(string($node))
};

declare function local:paras($container as element()?) as xs:string {
  string-join($container/p ! local:norm(.), $nl2)
};

declare function local:header($audit as element(audit)) as xs:string {
  string-join((
    '# ' || local:norm($audit/title),
    '',
    '- **Audit:** `' || $audit/@id || '` (`' || $audit/@subject || '` at `' || $audit/@commit || '`, ' || $audit/@date || ', status: `' || $audit/@status || '`)' ||
    (if ($audit/@supersedes) then ', supersedes `' || $audit/@supersedes || '`' else '')
  ), $nl)
};

declare function local:finding-full($f as element(finding), $audit as element(audit)) as xs:string {
  let $meta := string-join((
    'kind: `' || $f/@kind || '`',
    'severity: `' || $f/@severity || '`',
    'area: `' || $f/@area || '`',
    'verdict: `' || $f/@verdict || '`',
    'status: `' || $f/@status || '`',
    if ($f/@decisions) then 'decisions: ' || string-join(tokenize(string($f/@decisions)) ! ('`' || . || '`'), ', ') else (),
    if ($f/@addressed-by) then 'addressed by: ' || string-join(tokenize(string($f/@addressed-by)) ! ('`' || . || '`'), ', ') else ()
  ), ' | ')
  let $by := $audit/proposals/proposal[tokenize(string(@addresses)) = $f/@id]
  return string-join((
    '### `' || $f/@id || '` — ' || local:norm($f/title),
    '',
    $meta,
    '',
    '**Summary:** ' || local:norm($f/summary),
    '',
    local:paras($f/claim),
    '',
    '**Scenario:** ' || local:norm($f/scenario),
    '',
    '**Evidence:**',
    string-join(
      for $r in $f/evidence/ref
      let $loc := if ($r/@lines) then $r/@path || ':' || $r/@lines else string($r/@path)
      return '- `' || $loc || '` — ' || local:norm($r),
      $nl
    ),
    '',
    '**Impact:** ' || local:norm($f/impact),
    if ($f/notes) then ('', '**Notes:** ' || local:norm($f/notes)) else (),
    if (exists($by)) then ('', '**Related proposals:** ' || string-join($by/@id ! ('`' || . || '`'), ', ')) else ()
  ), $nl)
};

declare function local:alternative-full($a as element(alternative), $is-rec as xs:boolean, $audit as element(audit)) as xs:string {
  let $badge := if ($is-rec) then ' *(recommended)*' else ''
  return string-join((
    '#### `' || $a/@id || '` — ' || local:norm($a/title) || $badge,
    '',
    local:norm($a/summary),
    '',
    local:paras($a/approach),
    '',
    '**Pros:**',
    string-join(
      for $pt in $a/pros/point
      let $g := $audit/goals/goal[@id = $pt/@goal]
      return '- **[`' || $pt/@goal || '`: ' || $g/@title || ']** ' || local:norm($pt),
      $nl
    ),
    '',
    '**Cons:**',
    string-join(
      for $pt in $a/cons/point
      let $g := $audit/goals/goal[@id = $pt/@goal]
      return '- **[`' || $pt/@goal || '`: ' || $g/@title || ']** ' || local:norm($pt),
      $nl
    )
  ), $nl)
};

declare function local:proposal-full($p as element(proposal), $audit as element(audit)) as xs:string {
  let $meta := string-join((
    'status: `' || $p/@status || '`',
    'recommended: `' || $p/@recommended || '`',
    'addresses: ' || string-join(tokenize(string($p/@addresses)) ! ('`' || . || '`'), ', '),
    if ($p/@packet) then 'packet: `' || $p/@packet || '`' else ()
  ), ' | ')
  return string-join((
    '### `' || $p/@id || '` — ' || local:norm($p/title),
    '',
    $meta,
    '',
    '**Summary:** ' || local:norm($p/summary),
    '',
    '**Problem:**',
    '',
    local:paras($p/problem),
    '',
    string-join(
      for $a in $p/alternative
      return local:alternative-full($a, $a/@id = $p/@recommended, $audit),
      $nl2
    ),
    '',
    '**Recommendation rationale (`' || $p/@recommended || '`):**',
    '',
    local:paras($p/rationale)
  ), $nl)
};

declare function local:render-toc($audit as element(audit)) as xs:string {
  let $findings := $audit/findings/finding
  let $proposals := $audit/proposals/proposal
  return string-join((
    local:header($audit),
    '',
    '## Table of contents',
    '',
    '- **Goals** (' || count($audit/goals/goal) || '): ' || string-join($audit/goals/goal/@id ! ('`' || . || '`'), ', '),
    for $sec in $audit/sections/section
    let $sf := $findings[@section = $sec/@id]
    let $sp := $proposals[@section = $sec/@id]
    return string-join((
      '- **`' || $sec/@id || '`** — ' || local:norm($sec/title),
      for $f in $sf
      return '  - Finding `' || $f/@id || '` (`' || $f/@kind || '`/`' || $f/@severity || '`): ' || local:norm($f/title),
      for $p in $sp
      return '  - Proposal `' || $p/@id || '` (`' || $p/@status || '`, recommends `' || $p/@recommended || '`): ' || local:norm($p/title)
    ), $nl),
    if ($audit/dropped/item) then '- **Dropped candidates** (' || count($audit/dropped/item) || ')' else ()
  ), $nl) || $nl
};

declare function local:render-summary($audit as element(audit)) as xs:string {
  let $findings := $audit/findings/finding
  let $proposals := $audit/proposals/proposal
  return string-join((
    local:header($audit),
    '',
    local:paras($audit/summary),
    '',
    '## Project goals',
    '',
    string-join(
      for $g in $audit/goals/goal
      return '- **`' || $g/@id || '` — ' || $g/@title || ':** ' || local:norm($g),
      $nl
    ),
    '',
    string-join(
      for $sec in $audit/sections/section
      let $sf := $findings[@section = $sec/@id]
      let $sp := $proposals[@section = $sec/@id]
      return string-join((
        '## `' || $sec/@id || '` — ' || local:norm($sec/title),
        '',
        local:norm($sec/summary),
        if (exists($sf)) then (
          '',
          '**Findings:**',
          string-join(
            for $f in $sf
            return '- **`' || $f/@id || '`** (`' || $f/@kind || '`, `' || $f/@severity || '`, `' || $f/@status || '`) — **' || local:norm($f/title) || ':** ' || local:norm($f/summary),
            $nl
          )
        ) else (),
        if (exists($sp)) then (
          '',
          '**Proposals:**',
          string-join(
            for $p in $sp
            let $rec := $p/alternative[@id = $p/@recommended]
            return '- **`' || $p/@id || '`** (`' || $p/@status || '`) — **' || local:norm($p/title) || ':** ' || local:norm($p/summary) ||
                   ' Recommends `' || $rec/@id || '` (' || local:norm($rec/title) || ').',
            $nl
          )
        ) else ()
      ), $nl),
      $nl2
    )
  ), $nl) || $nl
};

declare function local:render-full($audit as element(audit)) as xs:string {
  let $findings := $audit/findings/finding
  let $proposals := $audit/proposals/proposal
  return string-join((
    local:header($audit),
    '',
    '## Executive summary',
    '',
    local:paras($audit/summary),
    '',
    '## Scope',
    '',
    '**Questions:**',
    string-join($audit/scope/question ! ('- ' || local:norm(.)), $nl),
    '',
    '**Context:**',
    '',
    local:paras($audit/scope/context),
    if ($audit/scope/files/file) then (
      '',
      '**Files examined:** ' || string-join($audit/scope/files/file ! ('`' || local:norm(.) || '`'), ', ')
    ) else (),
    '',
    '## Project goals',
    '',
    string-join(
      for $g in $audit/goals/goal
      return '- **`' || $g/@id || '` — ' || $g/@title || '**' ||
             (if ($g/@ref) then ' (' || string-join(tokenize(string($g/@ref)) ! ('`' || . || '`'), ', ') || ')' else '') ||
             ': ' || local:norm($g),
      $nl
    ),
    '',
    string-join(
      for $sec in $audit/sections/section
      let $sf := $findings[@section = $sec/@id]
      let $sp := $proposals[@section = $sec/@id]
      return string-join((
        '## `' || $sec/@id || '` — ' || local:norm($sec/title),
        '',
        local:norm($sec/summary),
        if (exists($sf)) then ('', string-join($sf ! local:finding-full(., $audit), $nl2)) else (),
        if (exists($sp)) then ('', string-join($sp ! local:proposal-full(., $audit), $nl2)) else ()
      ), $nl),
      $nl2
    ),
    if ($audit/dropped/item) then (
      '',
      '## Dropped candidates',
      '',
      string-join(
        for $d in $audit/dropped/item
        return '- **' || $d/@title || ':** ' || local:norm($d),
        $nl
      )
    ) else ()
  ), $nl) || $nl
};

declare function local:render-entry($audit as element(audit), $target-id as xs:string) as xs:string {
  let $node := $audit//*[@id = $target-id]
  return if (empty($node)) then
    error((), 'No entry with id ' || $target-id || ' in ' || $audit/@id)
  else if (local-name($node) = 'finding') then
    local:finding-full($node, $audit) || $nl
  else if (local-name($node) = 'proposal') then
    local:proposal-full($node, $audit) || $nl
  else if (local-name($node) = 'alternative') then
    let $p := $node/..
    return string-join((
      '### Proposal `' || $p/@id || '` — ' || local:norm($p/title),
      '',
      local:alternative-full($node, $p/@recommended = $node/@id, $audit)
    ), $nl) || $nl
  else if (local-name($node) = 'goal') then
    string-join((
      '### Goal `' || $node/@id || '` — ' || $node/@title,
      if ($node/@ref) then ('', 'Spec references: ' || string-join(tokenize(string($node/@ref)) ! ('`' || . || '`'), ', ')) else (),
      '',
      local:norm($node)
    ), $nl) || $nl
  else if (local-name($node) = 'section') then
    let $sf := $audit/findings/finding[@section = $node/@id]
    let $sp := $audit/proposals/proposal[@section = $node/@id]
    return string-join((
      '## `' || $node/@id || '` — ' || local:norm($node/title),
      '',
      local:norm($node/summary),
      if (exists($sf)) then ('', string-join($sf ! local:finding-full(., $audit), $nl2)) else (),
      if (exists($sp)) then ('', string-join($sp ! local:proposal-full(., $audit), $nl2)) else ()
    ), $nl) || $nl
  else
    error((), 'Cannot render element ' || local-name($node) || ' (' || $target-id || ')')
};

let $audit := /audit
return
  if ($level = 'toc') then local:render-toc($audit)
  else if ($level = 'summary') then local:render-summary($audit)
  else if ($level = 'full') then local:render-full($audit)
  else if ($level = 'entry') then
    if ($entry = '') then error((), 'level=entry requires $entry (an id)')
    else local:render-entry($audit, $entry)
  else error((), 'Unknown render level: ' || $level || ' (expected toc, summary, full, or entry)')
