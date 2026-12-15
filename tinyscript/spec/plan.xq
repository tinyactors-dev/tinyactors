(: The plan's record. The plan is closed: outstanding work is mise run work (work/*.xml). Run with the specification as the context item:
   sxml xquery --context-item=spec/tinyscript.xml --param=action=status spec/plan.xq
   action=status  each phase's packets: done, moved to work items, or dropped;
   action=show    the brief of the packet named by $packet;
   action=ids     each numbered table's id blocks (d-id-blocks): their use, the next free id,
                  and the ranges no block reserves. :)
declare variable $action external := 'status';
declare variable $packet external := '';

let $plan := /tinyscript/plan
let $packets := $plan//packet
let $done := $packets[@status = 'done']/@id ! string(.)
return
  if ($action = 'status') then
    string-join(
      for $phase in $plan/phase
      return ($phase/@id || ' ' || $phase/@title,
              $phase/packet ! ('  ' || @id || ' ' || @status || (if (@work) then ' to ' || @work else '') || ' ' || title)), '&#10;')
  else if ($action = 'show') then
    let $p := $packets[@id = $packet]
    return if (empty($p)) then error((), 'No packet ' || $packet)
    else string-join((
      $p/@id || ' (' || $p/@status || '): ' || $p/title,
      'after: ' || string($p/@after),
      if ($p/@work) then 'moved to: ' || $p/@work || ' (mise run work --show ID)' else (),
      if ($p/@note) then 'dropped: ' || $p/@note else (),
      'gates:', for $id in tokenize($p/@gates) return '  ' || $id || ' ' || normalize-space($plan/gate[@id = $id]),
      'decisions:', for $id in tokenize($p/@decisions) return '  ' || $id || ' ' || normalize-space($plan/decision[@id = $id]),
      'covers: ' || string-join($p/covers ! (@feature, @case)[1], ', '),
      'now: ' || normalize-space($p/now),
      'then: ' || normalize-space($p/then),
      'work:', $p/work/step ! ('  - ' || normalize-space(.)),
      'done when:', $p/done-when/check ! ('  - (' || @kind || ') ' || normalize-space(.))), '&#10;')
  else if ($action = 'ids') then
    let $root := /tinyscript
    return string-join(
      for $table in ('native-abi', 'intrinsic', 'opcode')
      let $used := (if ($table = 'native-abi') then $root/native-abi/entry/@id
                    else if ($table = 'intrinsic') then $root/wasm-intrinsics/intrinsic/@id
                    else $root/instructions/instruction/@code) ! xs:integer(.)
      let $blocks := for $b in $plan/id-blocks/block[@table = $table] order by xs:integer($b/@first) return $b
      return ($table || ': ' || count($used) || ' ids used, the highest ' || max($used),
        for $b in $blocks
        let $first := xs:integer($b/@first)
        let $last := xs:integer($b/@last)
        let $in := $used[. ge $first and . le $last]
        let $next := if (empty($in)) then $first else max($in) + 1
        return '  ' || $first || '-' || $last || ' ' || $b/@packet || ': ' || count($in) || ' used'
          || (if (exists($in)) then ', the highest ' || max($in) else '')
          || (if ($next le $last) then ', next ' || $next else ', full')
          || (if ($b/@note) then ' (' || $b/@note || ')' else ''),
        '  unreserved: ' || string-join((
          for $b at $i in $blocks
          let $from := if ($i gt 1) then xs:integer($blocks[$i - 1]/@last) + 1 else if ($table = 'native-abi') then 1 else 0
          where $from lt xs:integer($b/@first)
          return $from || '-' || (xs:integer($b/@first) - 1),
          (xs:integer($blocks[last()]/@last) + 1) || ' and above'), ', ')), '&#10;')
  else error((), 'Unknown action ' || $action)
