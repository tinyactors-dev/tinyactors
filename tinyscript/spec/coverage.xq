declare namespace output = "http://www.w3.org/2010/xslt-xquery-serialization";
declare option output:indent "yes";
declare variable $prefix external := '';

let $root := /tinyscript
let $catalog := doc(string($root/member-coverage/@catalog))/inventory
return <coverage source="{$catalog/@package}" version="{$catalog/@version}">{
  for $item in $catalog/area[@name='builtins']/item
  let $path := string($item/@path)
  where $prefix = '' or $path = $prefix or starts-with($path, $prefix || '.')
  let $owner := tokenize($path, '[.]')[1]
  let $feature := $root/features/feature[@area='built-in' and @name=$owner]
  let $claim := $root/member-coverage/member[@path=$path]
  let $member := substring-after($path, '.')
  let $lowering := (if ($owner = 'Math') then $root/math-members else
                    if ($owner = 'Number') then $root/number-members else ())/*[@name=$member]
  let $status := if ($path = $owner) then $feature/@status
                 else if ($claim) then $claim/@status
                 else if ($lowering/self::constant) then 'implemented'
                 else if ($lowering/@implementation = 'predicate') then 'implemented'
                 else if ($lowering/@implementation = 'planned' or $lowering/self::prototype) then 'planned'
                 else if ($lowering) then 'partial'
                 else if ($feature/@status = ('planned', 'excluded')) then $feature/@status
                 else if ($owner = $root/member-coverage/review/@owner and
                          not(contains($member, '.')) and $item/@standard='true') then 'planned'
                 else 'unassessed'
  return <item path="{$path}" status="{$status}">{
    $item/@standard, $item/@deprecated, $item/@experimental, $item/@mdn, $item/@spec,
    if ($claim) then ($claim/@evidence, string($claim))
    else if ($path = $owner) then string($feature)
    else if ($lowering and $status != 'planned') then
      attribute evidence { if ($owner='Math') then 'tests/math.js' else 'tests/numbers.js' }
    else ()
  }</item>
}</coverage>
