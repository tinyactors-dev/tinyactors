(: The plan's status. Run with the specification as the context item:
   sxml xquery --context-item=spec/tinyscript.xml --param=action=status spec/plan.xq
   action=status  each phase's packets by status;
   action=next    the packets not done whose prerequisites are all done;
   action=show    the brief of the packet named by $packet. :)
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
              $phase/packet ! ('  ' || @id || ' ' || @status || ' ' || title)), '&#10;')
  else if ($action = 'next') then
    string-join(
      $packets[not(@status = ('done', 'later'))][every $id in tokenize(@after) satisfies $id = $done]
        ! (@id || ' ' || @status || ' ' || title), '&#10;')
  else if ($action = 'show') then
    let $p := $packets[@id = $packet]
    return if (empty($p)) then error((), 'No packet ' || $packet)
    else string-join((
      $p/@id || ' (' || $p/@status || '): ' || $p/title,
      'after: ' || string($p/@after),
      'gates:', for $id in tokenize($p/@gates) return '  ' || $id || ' ' || normalize-space($plan/gate[@id = $id]),
      'decisions:', for $id in tokenize($p/@decisions) return '  ' || $id || ' ' || normalize-space($plan/decision[@id = $id]),
      'covers: ' || string-join($p/covers ! (@feature, @case)[1], ', '),
      'now: ' || normalize-space($p/now),
      'then: ' || normalize-space($p/then),
      'work:', $p/work/step ! ('  - ' || normalize-space(.)),
      'done when:', $p/done-when/check ! ('  - (' || @kind || ') ' || normalize-space(.))), '&#10;')
  else error((), 'Unknown action ' || $action)
