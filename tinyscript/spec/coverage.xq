declare namespace output = "http://www.w3.org/2010/xslt-xquery-serialization";
declare option output:indent "yes";
declare variable $area external := 'builtins';
declare variable $prefix external := '';
declare variable $status external := '';

let $root := /tinyscript
let $catalog := doc(string($root/member-coverage/@catalog))/inventory
let $entries := $catalog/area[@name=$area]
return if (empty($entries)) then error((), 'Unknown JavaScript catalog area: ' || $area)
else <coverage area="{$area}" source="{$catalog/@package}" version="{$catalog/@version}">{
  for $item in $entries/item
  let $path := string($item/@path)
  where $prefix = '' or $path = $prefix or starts-with($path, $prefix || '.')
  let $owner := tokenize($path, '[.]')[1]
  let $features := $root/features/feature
  let $family := if ($area = 'builtins') then $features[@area='built-in' and @name=$owner] else ()
  let $feature := if ($family and $path = $owner) then $family else
                  $features[@catalog = $area || '/' || $path or
                            (not(@catalog) and @area=$area and lower-case(@name)=$path)]
  let $claim := $root/member-coverage/member[string((@area,'builtins')[1])=$area and @path=$path]
  let $member := substring-after($path, '.')
  let $lowering := (if ($area != 'builtins') then ()
                    else if ($owner = 'Math') then $root/math-members
                    else if ($owner = 'Number') then $root/number-members else ())/*[@name=$member]
  let $state := if ($claim) then $claim/@status
                else if ($feature) then $feature/@status
                else if ($lowering/self::constant) then 'implemented'
                else if ($lowering/@implementation = ('predicate', 'global-alias')) then 'implemented'
                else if ($lowering/@implementation = 'planned' or $lowering/self::prototype) then 'planned'
                else if ($lowering) then 'partial'
                else if ($family/@status = ('planned', 'excluded')) then $family/@status
                else if ($area='builtins' and $owner = $root/member-coverage/review/@owner and
                         not(contains($member, '.')) and $item/@standard='true') then 'planned'
                else 'unassessed'
  where $status = '' or $state = $status
  return <item path="{$path}" status="{$state}">{
    $item/@standard, $item/@deprecated, $item/@experimental, $item/@mdn, $item/@spec,
    if ($claim) then ($claim/@evidence, string($claim))
    else if ($feature) then ($feature/@evidence, string($feature))
    else if ($lowering and $state != 'planned') then
      attribute evidence { if ($owner='Math') then 'tests/math.js' else if ($lowering/@implementation='global-alias') then 'tests/numeric-globals.js' else 'tests/numbers.js' }
    else ()
  }</item>
}</coverage>
