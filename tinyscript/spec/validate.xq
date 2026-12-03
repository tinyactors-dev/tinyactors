let $root := /tinyscript
let $instructions := $root/instructions/instruction
let $features := $root/features/feature
let $keys := $features ! concat(@area, ':', @name)
let $api := $root/api/function/@name ! string(.)
let $header := unparsed-text('include/tinyscript.h')
let $public-functions := analyze-string($header, 'ta_tinyscript_status\s+(ta_tinyscript_[a-z_]+)\s*\(')/*:match/*:group ! string(.)
return
  if (count($keys) != count(distinct-values($keys))) then error((), 'Duplicate feature')
  else if (count($instructions) != count(distinct-values($instructions/@code ! xs:integer(.)))) then error((), 'Duplicate opcode')
  else if (count($instructions) != count(distinct-values($instructions/@name))) then error((), 'Duplicate opcode name')
  else if (exists($instructions[not(matches(@name, '^[a-z][a-z0-9._]*$'))])) then error((), 'Invalid opcode spelling')
  else if (count($root/modules/module) != count(distinct-values($root/modules/module/@path))) then error((), 'Duplicate source path')
  else if (not(deep-equal(sort($api), sort($public-functions)))) then error((), 'The C API inventory must match the public header')
  else if (some $index in 1 to count($root/capabilities/capability) satisfies
    (xs:integer($root/capabilities/capability[$index]/@id) != $index - 1 or
     not(matches($root/capabilities/capability[$index]/@name, '^[a-z][a-z0-9_]*$'))))
    then error((), 'Invalid capability identifier')
  else if (count($root/capabilities/capability) != count(distinct-values($root/capabilities/capability/@name)))
    then error((), 'Duplicate capability')
  else 'Tinyscript specification valid'
