let $root := /tinyscript
let $instructions := $root/instructions/instruction
let $signatures := $root/wasm-signatures/signature
let $intrinsics := $root/wasm-intrinsics/intrinsic
let $methods := $root/host-protocol/method/@name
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
  else if (count($root/math-members/*) != count(distinct-values($root/math-members/*/@name)) or
           exists($root/math-members/method[@implementation = ('fold','unary')][not(@opcode = $instructions/@name)]) or
           exists($root/math-members/constant[not(matches(@value, '^0x1[.][0-9a-f]+p[+-][0-9]+$'))]))
    then error((), 'Invalid Math member lowering')
  else if (count($root/modules/module) != count(distinct-values($root/modules/module/@path))) then error((), 'Duplicate source path')
  else if (not(deep-equal(sort($api), sort($public-functions)))) then error((), 'The C API inventory must match the public header')
  else if (some $index in 1 to count($intrinsics) satisfies
    (xs:integer($intrinsics[$index]/@id) != $index - 1 or
     not(matches($intrinsics[$index]/@name, '^[a-z][a-z0-9_]*$'))))
    then error((), 'Invalid intrinsic identifier')
  else if (count($intrinsics) != count(distinct-values($intrinsics/@name)))
    then error((), 'Duplicate intrinsic')
  else if (count($signatures) != count(distinct-values($signatures/@name)) or
           exists($intrinsics[not(@type = $signatures/@name)]))
    then error((), 'Invalid intrinsic signature')
  else if (exists($signatures[count(tokenize(@arguments, ' ')) > 2 or not(@result = ('i32', 'f64', 'void'))]))
    then error((), 'Unsupported intrinsic signature shape')
  else if (exists($intrinsics[not(@extension)][preceding-sibling::intrinsic[@extension]]) or
           exists($signatures[not(@extension)][preceding-sibling::signature[@extension]]))
    then error((), 'Extension imports must follow the base imports')
  else if (count($methods) != count(distinct-values($methods)) or exists($methods[not(matches(., '^[a-z]+[.][a-z]+$'))]))
    then error((), 'Invalid host method name')
  else if (exists($intrinsics[@method and not(@method = $methods)]))
    then error((), 'Intrinsic maps to an unknown host method')
  else 'Tinyscript specification valid'
