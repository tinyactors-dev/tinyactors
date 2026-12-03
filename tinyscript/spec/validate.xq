let $root := /tinyscript
let $instructions := $root/instructions/instruction
let $features := $root/features/feature
let $keys := $features ! concat(@area, ':', @name)
return
  if (count($keys) != count(distinct-values($keys))) then error((), 'Duplicate feature')
  else if (count($instructions) != count(distinct-values($instructions/@code ! xs:integer(.)))) then error((), 'Duplicate opcode')
  else if (count($instructions) != count(distinct-values($instructions/@name))) then error((), 'Duplicate opcode name')
  else if (exists($instructions[not(matches(@name, '^[a-z][a-z0-9._]*$'))])) then error((), 'Invalid opcode spelling')
  else if (count($root/modules/module) != count(distinct-values($root/modules/module/@path))) then error((), 'Duplicate source path')
  else 'Tinyscript specification valid'
