declare function local:missing-include($module) {
  let $includes := analyze-string(unparsed-text(string($module/@path)), '#include\s+"([^"]+)"')/*:match/*:group ! string(.)
  let $needs := tokenize(string($module/@needs), ' ') ! tokenize(., '/')[last()]
  return $includes[not(. = $needs) and not(. = 'tinyparse.h' and $module/@uses = 'tinyparse')]
};

(: The type an element of an IR tree leaves (a type name, 'never', or '' when a parameter gives
   it): its own, its kind's, a local's, an intrinsic's result, its opcode's, or its if's. :)
declare function local:ir-type($element as element(), $container as element(), $root) as xs:string {
  let $ir := $root/ir
  let $kind := $ir/node[@name = local-name($element)]
  let $fragment := $ir/fragment[@name = local-name($element)]
  let $local := string($element/@local)
  let $parameters := tokenize(string($container/self::driver/@parameters), ' ')
  let $local-type :=
    if ($local = '') then ''
    else if ($container/local[@name = $local]) then string($container/local[@name = $local]/@type)
    else if (matches($local, '^[0-9]+$') and exists($parameters)) then
      (if (starts-with($parameters[1], '$')) then 'dynamic' else string($parameters[xs:integer($local) + 1]))
    else ''
  let $opcode := string($element/@opcode)
  return
    if ($element/self::box) then 'dynamic'
    else if ($fragment) then string(($element/@type, $fragment/@result[. != 'given'])[1])
    else if (empty($kind)) then ''
    else if ($element/@type) then (if (starts-with($element/@type, '$')) then '' else string($element/@type))
    else if (not($kind/@result = ('given', 'parent', 'variable'))) then string($kind/@result)
    else if ($kind/@result = 'variable') then string(($element/@variable, $local-type)[1])
    else if ($kind/@result = 'parent') then
      (if ($element/parent::*) then local:ir-type($element/parent::*, $container, $root) else '')
    else if ($element/self::local_get) then $local-type
    else if ($element/self::call_intrinsic) then
      let $result := $root/wasm-signatures/signature[@name = $root/wasm-intrinsics/intrinsic[@name = $element/@intrinsic]/@type]/@result
      return map { 'i32': 'boolean', 'i64': 'dynamic', 'f64': 'number', 'void': 'void' }(string($result))
    else if ($kind/@default = 'operand' and $opcode != '') then
      let $operation := substring-after($opcode, '.')
      return if (tokenize($operation, '_')[1] = ('eq', 'ne', 'lt', 'gt', 'le', 'ge', 'eqz')) then 'boolean'
        else map { 'i32': 'boolean', 'i64': 'dynamic', 'f32': 'f32', 'f64': 'number' }(substring-before($opcode, '.'))
    else string($kind/@default)
};

(: A type name's WebAssembly type: i32, i64, f64, void, never, or '' when unknown. :)
declare function local:ir-wasm($type as xs:string, $root) as xs:string {
  if ($type = ('never', 'void', '')) then $type else string(($root/export-abi/type[@name = $type]/@wasm, '')[1])
};

(: A body's statements: its element children, those of a when, unless or repeat in their place. :)
declare function local:ir-statements($element as element()) as element()* {
  (: An unless right after a when on the same flag is its alternative: one statement, not two. :)
  for $child in $element/*[not(self::about or self::parameter or self::local)]
  where not($child/self::unless and $child/preceding-sibling::*[1][self::when][@parameter = $child/@parameter])
  return if ($child/self::when or $child/self::unless or $child/self::repeat) then local:ir-statements($child) else $child
};

(: What is wrong with a tree of a fragment or a driver: elements that are no node kind, fragment or
   construct; attributes a kind does not take, or a value of the wrong form; a node kind's
   children, or a fragment's arguments, not matching it; a local, a label or a flag that is not
   declared; a body whose statements leave a value, or whose last one leaves another type than
   the body's; a branch's value of another type than its label's. :)
declare function local:ir-tree-errors($container as element(), $root) as element()* {
  let $ir := $root/ir
  let $kinds := $ir/node
  let $kind-names := $kinds/@name ! string(.)
  let $fragments := $ir/fragment
  let $types := $root/export-abi/type/@name ! string(.)
  let $valued := $ir/representation[@name != 'handle']/@name ! string(.)
  let $simple := $root/instructions/instruction[@operand = 'none']/@name ! string(.)
  let $literal := '^(-?[0-9]+|0x[0-9a-f]+|TA_[A-Z0-9_]+( \+ TA_[A-Z0-9_]+)?)$'
  let $parameters := $container/parameter
  let $locals := $container/local/@name ! string(.)
  let $tree := $container/*[not(self::about or self::parameter or self::local)]/descendant-or-self::*
  let $labelled := $tree[@label][local-name() = ('block', 'loop', 'if')]
  return (
    $tree[not(local-name() = ($kind-names, $fragments/@name, 'use', 'repeat', 'box', 'when', 'unless', 'local_run'))],
    $tree/self::use[*], $tree/self::box[count(*) ne 1], $tree/self::repeat[not(*)], $tree/self::local_run[*],
    $tree[self::when or self::unless][not(@parameter = $parameters[@kind = 'flag']/@name)],
    $tree/self::local_run[not(@type = ($valued, $types)) or not(matches(@first, $literal) or starts-with(@first, '$'))],
    $tree[@local][not(starts-with(@local, '$') or matches(@local, '^[0-9]+$') or @local = $locals)],
    $labelled[@label = (($labelled except .)/@label)],
    $tree[self::br or self::br_if][not(@label = ancestor::*/@label)],
    for $element in $tree[local-name() = $fragments/@name]
    let $fragment := $fragments[@name = local-name($element)]
    let $named := $fragment/parameter[@kind != 'node']/@name ! string(.)
    where exists($element/@*[not(local-name() = ($named, 'type'))])
       or not(every $name in $named satisfies exists($element/@*[local-name() = $name]))
       or count($element/*) ne count($fragment/parameter[@kind = 'node'])
       or exists(for $p in $fragment/parameter[@kind = 'flag'] return $element/@*[local-name() = $p/@name][not(. = ('true', 'false') or starts-with(., '$'))])
    return $element,
    for $element in $tree[local-name() = $kind-names]
    let $kind := $kinds[@name = local-name($element)]
    let $allowed := (tokenize(string($kind/@operands), ' '), 'type',
      if ($kind/@name = 'i64_const') then ('tag', 'payload') else (),
      if ($kind/@name = ('block', 'loop', 'if')) then 'label' else ())
    let $count := count(local:ir-statements($element))
    let $named := $kind/child[not(@list = 'true')]
    where exists($element/@*[not(local-name() = $allowed)])
       or exists($element/@*[not(starts-with(., '$')) and not(
            if (local-name() = 'opcode') then . = $simple
            else if (local-name() = 'intrinsic') then . = $root/wasm-intrinsics/intrinsic/@name
            else if (local-name() = ('type', 'variable') or (local-name() = 'tag' and $element/self::i64_const)) then . = ($valued, $types)
            else if (local-name() = 'local') then matches(., $literal) or . = $locals
            else if (local-name() = 'label') then true()
            else matches(., $literal))])
       or ($kind/@result = 'given' and local:ir-type($element, $container, $root) = '' and not($element/@type))
       or ($kind/@name = ('local_set', 'local_tee') and not($element/@variable) and local:ir-type($element, $container, $root) = '')
       or $count lt count($named[not(@optional = 'true')])
       or ($count gt count($named) and not($kind/child[@list = 'true']))
    return $element,
    (: The stack: a body's statements leave nothing, its last its type; a branch carries its label's. :)
    for $body in ($container/self::driver, $tree[local-name() = $kinds[child/@expects = 'body']/@name])
    let $type := if ($body/self::driver) then string($body/@result) else local:ir-type($body, $container, $root)
    let $statements := local:ir-statements($body)
    let $last := $statements[last()]
    let $want := local:ir-wasm($type, $root)
    let $have := local:ir-wasm(local:ir-type($last, $container, $root), $root)
    where exists($statements[. except $last][not(local:ir-wasm(local:ir-type(., $container, $root), $root) = ('void', 'never', ''))])
       or ($want != '' and $have != '' and $have != 'never' and $have != $want)
       or (empty($statements) and $want != 'void' and $want != '')
    return $body,
    for $if in $tree/self::if
    let $want := local:ir-wasm(local:ir-type($if, $container, $root), $root)
    where local:ir-wasm(local:ir-type($if/*[1], $container, $root), $root) = ('i64', 'f64', 'void')
       or ($want != 'void' and $want != '' and not($if/else))
    return $if,
    for $branch in $tree/self::br[*]
    let $target := $branch/ancestor::*[@label = $branch/@label][1]
    let $want := if ($target/self::loop) then 'void' else local:ir-wasm(local:ir-type($target, $container, $root), $root)
    let $have := local:ir-wasm(local:ir-type($branch/*, $container, $root), $root)
    where $want != '' and $have != '' and $have != 'never' and $have != $want
    return $branch
  )
};

(: The intermediate representation's declarations (d-ir-generated): every name spelled once, every
   operand, representation, child kind and instruction a node kind names declared, its steps
   matching its children, and every fragment's tree made of declared kinds and parameters. :)
declare function local:ir-errors($root) as xs:string* {
  let $ir := $root/ir
  let $kinds := $ir/node
  let $kind-names := $kinds/@name ! string(.)
  let $operands := $ir/operand
  let $representations := $ir/representation
  let $types := $root/export-abi/type/@name ! string(.)
  let $valued := $representations[@name != 'handle']/@name ! string(.)
  let $results := ($valued, 'given', 'variable', 'parent', 'never')
  let $expects := ($valued, 'any', 'variable', 'operand', 'signature', 'body', 'target', 'result')
  let $instructions := $root/instructions/instruction
  let $simple := $instructions[@operand = 'none']/@name ! string(.)
  let $names := ($representations/@name, $operands/@name, $kinds/@name, $ir/fragment/@name) ! string(.)
  let $literal := '^(-?[0-9]+|0x[0-9a-f]+|TA_[A-Z0-9_]+( \+ TA_[A-Z0-9_]+)?)$'
  return (
    (for $name in distinct-values($names) where count($names[. = $name]) gt 1 or $name = ('box', 'use', 'repeat', 'when', 'unless', 'local_run')
     return 'An IR name is spelled twice or reserved: ' || $name),
    (for $r in $representations[@name != 'handle']
     where not($root/export-abi/type[@name = $r/@name]/@wasm = $r/@wasm)
     return 'An IR representation is not the export-abi type of its WebAssembly type: ' || $r/@name),
    (for $kind in $kinds
     let $own := tokenize(string($kind/@operands), ' ')
     let $fields := $operands[@name = $own]/@field ! string(.)
     let $steps := $kind/emit/*
     where not(every $o in $own satisfies $o = $operands/@name)
        or count($fields) ne count(distinct-values($fields))
        or not($kind/@result = $results)
        or ($kind/@default and not($kind/@default = ($valued, 'operand')))
        or ($kind/@default = 'operand' and not('opcode' = $own))
        or exists($kind/child[not(@expects = $expects) or (@kind and not(@kind = $kind-names))])
        or exists($steps[@operand and not(@operand = $own)])
        or exists($steps/self::opcode[@name and not(@name = $instructions/@name)])
        or exists($steps/self::opcode[not(@name) and not(@operand = 'opcode')])
     return 'An IR node kind names an undeclared operand or representation: ' || $kind/@name),
    (for $kind in $kinds
     let $named := $kind/child[not(@list = 'true')]
     let $steps := $kind/emit/*
     let $open := $steps/self::open
     let $close := $steps/self::close
     where count($steps/self::child) ne count($named)
        or count($steps/self::children) ne count($kind/child[@list = 'true'])
        or exists($kind/child[@list = 'true']/following-sibling::child)
        or exists($kind/child[@optional = 'true']/following-sibling::child[not(@optional = 'true')])
        or exists($steps/self::children[following-sibling::child])
        or count($open) gt 1 or count($close) ne count($open)
        or ($open and not($open << $close))
        or exists($open/preceding-sibling::children)
     return 'An IR node kind''s steps do not match its children: ' || $kind/@name),
    (for $container in ($ir/fragment, $ir/driver)
     let $what := if ($container/self::driver) then 'driver' else 'fragment'
     let $parameters := $container/parameter
     let $tree := $container/*[not(self::about or self::parameter or self::local)]/descendant-or-self::*
     let $references := ($tree/@*, $container/self::driver/@parameters)[starts-with(., '$')] ! substring(., 2)
     where not(every $p in $parameters/@kind satisfies $p = ('node', 'type', 'i32', 'local', 'count', 'index', 'flag'))
        or ($container/self::driver and $parameters/@kind = 'node')
        or count($parameters) ne count(distinct-values($parameters/@name))
        or not(every $r in $references satisfies $r = $parameters/@name)
        or not(every $u in $tree/self::use/@parameter satisfies $u = $parameters[@kind = 'node']/@name)
        or not(every $c in ($tree/self::repeat/@count, $tree/self::local_run/@count) satisfies
               (matches($c, '^[0-9]+$') or substring($c, 2) = $parameters[@kind = 'count']/@name))
     return 'An IR ' || $what || ' uses an undeclared parameter: ' || $container/@name),
    (for $driver in $ir/driver
     let $types := tokenize(string($driver/@parameters), ' ')
     let $locals := $driver/local/@name ! string(.)
     where count($ir/driver[@name = $driver/@name]) gt 1
        or not($driver/@result = ($valued, 'void', $root/export-abi/type/@name))
        or not((count($types) = 1 and starts-with($types, '$')) or (exists($types) and (every $t in $types satisfies $t = ($valued, $root/export-abi/type/@name))))
        or not(every $l in $driver/local/@type satisfies $l = ($valued, $root/export-abi/type/@name))
        or count($locals) ne count(distinct-values($locals))
     return 'An IR driver''s signature or locals are not declared types: ' || $driver/@name),
    (for $container in ($ir/fragment, $ir/driver)
     let $bad := local:ir-tree-errors($container, $root)
     where exists($bad)
     return 'An IR ' || (if ($container/self::driver) then 'driver''s' else 'fragment''s') || ' tree does not match its node kinds: ' || $container/@name || ' (' || local-name($bad[1]) || ')'),
    (for $rw in $ir/rewrites/rewrite
     let $patterns := $rw/match/descendant-or-self::*
     let $binds := $patterns/@bind ! string(.)
     let $rep := $rw/replace
     let $args := tokenize(normalize-space(string($rep/@args)), ' ')[. != '']
     where count($ir/rewrites/rewrite[@name = $rw/@name]) gt 1
        or not($rw/match/@kind = $kind-names)
        or exists($patterns[@kind and not(@kind = $kind-names)])
        or exists($patterns[@opcode and not(@opcode = $instructions/@name)])
        or exists($patterns[@intrinsic and not(@intrinsic = $root/wasm-intrinsics/intrinsic/@name)])
        or exists($patterns[@type and not(@type = ($valued, $types))])
        or count($binds) ne count(distinct-values($binds))
        or (not($rep/@splice) and not($rep/@call))
        or ($rep/@splice and $rep/@call)
        or ($rep/@splice and not($rep/@splice = $binds))
        or ($rep/@call and (count($args) gt 4 or not(every $a in $args satisfies $a = $binds)))
     return 'An IR rewrite rule is malformed: ' || $rw/@name)
  )
};

(: The pseudo-opcodes and the operator tables (d-operator-tables): a pseudo-opcode's code is no real
   opcode's and no other pseudo-opcode's; an instruction an inlined branch body may hold has no
   operand; every operator names a declared opcode, intrinsic or comparison, each text once in its
   table, each opcode once among the operators (the BigInt table is keyed by it); a static call's
   result is a declared type. :)
(: What is wrong with the ESTree projection: a type spelled twice, a variant whose type is not
   declared, a property its type does not have, a type no variant writes, a symbol or a rule
   mapped twice, or a rule referred to that no map names. The symbols and fields themselves are
   checked against the grammars by spec/estree.xq. :)
declare function local:estree-errors($root) as xs:string* {
  let $estree := $root/estree
  let $types := $estree/type/@name ! string(.)
  let $rules := $estree/map/@rule ! string(.)
  let $written := $estree/map/(node | fold | template | follow)/@type ! string(.)
  return (
    $types[index-of($types, .)[2]] ! ('ESTree type declared twice: ' || .),
    $written[not(. = $types)] ! ('ESTree type not declared: ' || .),
    $types[not(. = ($written, 'MemberExpression', 'CallExpression', 'NewExpression', 'TaggedTemplateExpression',
                    'ChainExpression', 'TemplateElement'))] ! ('ESTree type no map writes: ' || .),
    for $property in $estree/map/node/*
    where not($property/@property = tokenize($estree/type[@name = $property/../@type]/@properties))
    return 'ESTree property ' || $property/@property || ' is not one of ' || $property/../@type || "'s",
    for $map in $estree/map
    let $name := string(($map/@symbol, $map/@rule)[1])
    where count($estree/map[string((@symbol, @rule)[1]) = $name]) gt 1 or ($map/@symbol and $map/@rule)
    return 'ESTree map named twice, or with both a symbol and a rule: ' || $name,
    $estree/map//@rule[not(parent::map)][not(. = $rules)] ! ('ESTree rule not mapped: ' || .))
};

declare function local:operator-errors($root) as xs:string* {
  let $instructions := $root/instructions/instruction
  let $pseudo := $root/instructions/pseudo-instruction
  let $opcodes := ($instructions/@name, $pseudo/@name) ! string(.)
  let $operators := $root/operators
  let $binary := $operators/binary
  let $unary := $operators/unary
  let $assignments := ($binary[@compound = 'true']/(@text || '='), $operators/assignment/@text ! string(.))
  let $intrinsics := $root/wasm-intrinsics/intrinsic/@name ! string(.)
  let $keyed := ($binary, $unary)/@opcode ! string(.)
  return (
    (for $p in $pseudo
     where xs:integer($p/@code) = $instructions/@code ! xs:integer(.) or
           count($pseudo[xs:integer(@code) = xs:integer($p/@code)]) gt 1
     return 'A pseudo-opcode clashes with an opcode: ' || $p/@name || ' ' || $p/@code),
    (for $p in $pseudo
     where not(matches($p/@name, '^[a-z][a-z_]*$')) or count($pseudo[@name = $p/@name]) gt 1 or $p/@name = $instructions/@name
     return 'A pseudo-opcode is misspelled or named twice: ' || $p/@name),
    $instructions[@inline = 'true'][@operand != 'none'] ! ('An instruction an inlined body copies has an operand: ' || @name),
    ($binary, $unary, $operators/assignment)[@opcode][not(@opcode = $opcodes)] ! ('An operator names an unknown opcode: ' || @text),
    ($binary, $unary)[@bigint][not(@bigint = $intrinsics) or @bigint-compare] ! ('An operator names an unknown BigInt intrinsic: ' || @text),
    $binary[@bigint-compare][not(@bigint-compare = $instructions[@operand = 'none']/@name)] ! ('An operator names an unknown comparison: ' || @text),
    (for $text in distinct-values($binary/@text) where count($binary[@text = $text]) gt 1 return 'A binary operator is declared twice: ' || $text),
    (for $text in distinct-values($unary/@text) where count($unary[@text = $text]) gt 1 return 'A unary operator is declared twice: ' || $text),
    (for $text in distinct-values($assignments) where count($assignments[. = $text]) gt 1 return 'An assignment operator is declared twice: ' || $text),
    (for $opcode in distinct-values($keyed) where count($keyed[. = $opcode]) gt 1 return 'Two operators share an opcode: ' || $opcode),
    $root/member-coverage/member[@static-result][not(@static-intrinsic) or not(@static-result = $root/export-abi/type/@name)]
      ! ('A static call result is not a declared type: ' || @path)
  )
};

let $root := /tinyscript
let $instructions := $root/instructions/instruction
let $signatures := $root/wasm-signatures/signature
let $intrinsics := $root/wasm-intrinsics/intrinsic
let $builtin-methods := ($intrinsics[@member], $root/native-methods/method)
let $methods := $root/host-protocol/method/@name
let $catalog := doc(string($root/member-coverage/@catalog))/inventory
let $paths := $catalog/area[@name = 'builtins']/item/@path
let $claims := $root/member-coverage/member
let $claim-keys := $claims ! concat((@area, "builtins")[1], "/", @path)
let $catalog-keys := $catalog/area/item ! concat(../@name,"/",@path)
let $features := $root/features/feature
let $keys := $features ! concat(@area, ':', @name)
let $native-abi := $root/native-abi/entry
let $native-names := (
  $root/object-prototype/method/@name ! upper-case(.), 'ERROR_TOSTRING', 'PROTO_FUNCTION_PROTOTYPE',
  'CONSOLE_LOG', 'CONSOLE_WARN', 'CONSOLE_ERROR', (: console is a Web API, not in mdn-surface.xml (d-effect-natives) :)
  ($intrinsics[@function-length], $root/native-methods/method)/@name ! upper-case(.),
  $root/features/feature[@native-length]/@name ! ('GLOBAL_' || upper-case(.)),
  $root/member-coverage/member[@static-length]/@path ! ('STATIC_' || upper-case(translate(replace(., '_static$', ''), '.@', '_'))),
  $root/member-coverage/member[@prototype-length]/@path ! ('PROTO_' || upper-case(translate(., '.@', '_'))),
  $root/member-coverage/member[@getter-name]/@path ! ('GET_' || upper-case(translate(., '.@', '_'))),
  $root/member-coverage/member[@setter-name]/@path ! ('SET_' || upper-case(translate(., '.@', '_'))),
  $root/native-methods/iterator/@source ! (upper-case(.) || '_ITERATOR_NEXT'),
  $root/native-methods/intrinsic-object/@name ! string(.))
let $api := $root/api/function[not(@header)]/@name ! string(.)
let $datamodel-api := $root/api/function[@header = 'datamodel/datamodel.h']/@name ! string(.)
(: Every function datamodel.h declares, whatever its return type and wherever its name falls: the
   header without its comments holds no call, so each name followed by a parenthesis is one. :)
let $datamodel-functions := analyze-string(replace(unparsed-text('datamodel/datamodel.h'), '/\*.*?\*/', '', 's'),
  '(ta_tinyscript_datamodel_[a-z0-9_]+)\s*\(')/*:match/*:group ! string(.)
let $header := unparsed-text('include/tinyscript.h')
let $prototypes := analyze-string($header, 'ta_tinyscript_[a-z_]+\s+\**(ta_tinyscript_[a-z0-9_]+)\s*\(([^()]*)\)\s*;')/*:match
let $wide-functions := $prototypes[count(tokenize(string(*:group[@nr=2]), ',')) gt 3] ! string(*:group[@nr=1])
(: Every function the header declares, whatever it returns; one that returns no status has its
   return type in its api entry's returns. :)
let $declared := analyze-string($header, '\n([a-z0-9_]+)\s+(ta_tinyscript_[a-z0-9_]+)\s*\(')/*:match[*:group[@nr=1] != 'typedef']
let $public-functions := for $match in $declared
  let $name := string($match/*:group[@nr=2]), $returns := string($match/*:group[@nr=1])
  (: A return type the entry does not name keeps the function out of the inventory's match. :)
  return if ($returns = 'ta_tinyscript_status' or $returns = $root/api/function[@name = $name]/@returns) then $name
         else $name || ' returning ' || $returns
let $plan := $root/plan
let $packets := $plan//packet
let $packet-ids := $packets/@id ! string(.)
let $readme-rows := analyze-string(unparsed-text('README.md'), '\| (p[0-9]-[a-z0-9-]+) \| ([a-z]+)( \(([0-9a-f]+)\))? \|')/*:match ! string-join((*:group[@nr=1], *:group[@nr=2], string(.//*:group[@nr=4])), ' ')
let $plan-rows := $packets ! string-join((@id, @status, string(@landed)), ' ')
let $tiers := doc('spec/tiers.xml')/tiers
let $tier-keys := $tiers/feature/@key ! string(.)
let $cases := $root/architecture-cases/case/@name ! string(.)
(: The id blocks (d-id-blocks): each table's ids in use, and its blocks. :)
let $blocks := $plan/id-blocks/block
let $table-ids := map {
  "native-abi": $native-abi/@id ! xs:integer(.),
  "intrinsic": $intrinsics/@id ! xs:integer(.),
  "opcode": $instructions/@code ! xs:integer(.) }
return
  if (count($keys) != count(distinct-values($keys))) then error((), 'Duplicate feature')
  else if (empty($paths) or
           (some $area in $catalog/area satisfies count($area/item) != count(distinct-values($area/item/@path))) or
           (some $owner in $paths[not(contains(., '.'))] satisfies not($owner = $features[@area='built-in']/@name)))
    then error((), 'Invalid JavaScript reference catalog or missing built-in owner')
  else if (exists($root/member-coverage/review[not(@owner = $paths)]) or
           count($root/member-coverage/review) != count(distinct-values($root/member-coverage/review/@owner)))
    then error((), 'Invalid built-in coverage review')
  else if (count($features/@catalog) != count(distinct-values($features/@catalog)) or
           (some $feature in $features satisfies
             ($feature/@catalog and not($feature/@catalog = $catalog-keys)) or
             ($feature/@evidence and not(unparsed-text-available(string($feature/@evidence))))))
    then error((), 'A language feature references a missing catalog entry or witness')
  else if (count($claims) != count(distinct-values($claim-keys)) or
           exists($claim-keys[not(. = $catalog-keys)]) or
           exists($claims[@status=('partial','implemented') and not(@evidence)]) or
           exists($claims[@evidence and not(unparsed-text-available(string(@evidence)))]) or
           (some $m in $root/(math-members | number-members)/* satisfies
              not((if ($m/parent::math-members) then 'Math.' else 'Number.') || $m/@name = $paths)))
    then error((), 'A built-in coverage claim lacks a reference entry or evidence')
  else if (count($root/array-visitors/method) != count(distinct-values($root/array-visitors/method/@name)) or
           (some $m in $root/array-visitors/method satisfies not((($m/@path, 'Array.' || $m/@name)[1]) = $claims/@path) or
            not($m/@result = ('array','number','boolean','dynamic','void'))))
    then error((), 'Invalid array traversal or MDN member')
  else if (not(let $kinds := sort($root/native-methods/iterator/@source ! string(.))
                return deep-equal($kinds, ('Array','Map','Set','String')) or
                       deep-equal($kinds, ('Array','Map','RegExpString','Set','String'))))
    then error((), 'Invalid built-in iterator kinds')
  else if (count($instructions) != count(distinct-values($instructions/@code ! xs:integer(.)))) then error((), 'Duplicate opcode')
  else if (count($instructions) != count(distinct-values($instructions/@name))) then error((), 'Duplicate opcode name')
  else if (exists($instructions[not(matches(@name, '^[a-z][a-z0-9._]*$'))])) then error((), 'Invalid opcode spelling')
  else if (exists($instructions[@operand = 'memory'][not(@lane and @align) or xs:integer(@align) gt 3]) or
           exists($instructions[@operand != 'memory'][@lane or @align]))
    then error((), 'Invalid scalar memory instruction descriptor')
  else if (exists($features[@native-length][@global-type != 'function' or xs:integer(@native-length) gt 255]))
    then error((), 'Invalid callable global descriptor')
  else if (exists($intrinsics[boolean(@coerce-hint) != boolean(@coerce-mask) or
           (@coerce-hint and (let $hints := tokenize(@coerce-hint), $mask := xs:integer(@coerce-mask)
             return exists($hints[not(. = ('default','string','number','text'))]) or not($mask = 1 to 7) or
                    not(count($hints) = (1, count((1, 2, 4)[$mask idiv . mod 2 = 1])))))]))
    then error((), 'Invalid operation coercion')
  else if (exists($features[@prototype-kind][not(@native-length and @constructible) or not(@prototype-kind=('array','bigint','boolean','function','number','record','string','symbol','map','set','weak_map','weak_set','weak_ref','iterator','void','regexp'))]))
    then error((), 'Invalid intrinsic constructor descriptor')
  else if (exists($claims[@static-intrinsic][not(@static-length) or not(@static-intrinsic=$root/wasm-intrinsics/intrinsic/@name)]))
    then error((), 'Invalid native static operation')
  (: The catalog names a web interface's statics with _static (URL.parse_static); their native drops it. :)
  else if (exists($claims[@static-length][not(matches(@path, '^[A-Za-z][A-Za-z0-9]*[.][A-Za-z][A-Za-z0-9]*(_static)?$')) or xs:integer(@static-length) gt 255])
           or exists($root/number-members/method[@implementation='global-alias'][not(@name = $features[@native-length]/@name)]))
    then error((), 'Invalid callable static member or alias')
  (: A prototype member's owner is a feature with a prototype and a constructor, or TypedArray, the
     abstract %TypedArray% whose prototype Uint8Array's inherits and which has no feature of its own. :)
  else if (exists($claims[@prototype-length][not(matches(@path, '^[A-Za-z][A-Za-z0-9]*[.](@@)?[A-Za-z][A-Za-z0-9]*$')) or
           not(substring-before(@path, '.') = ($features[@prototype-kind][@constructible]/@name, 'TypedArray')) or
           xs:integer(@prototype-length) gt 255 or @static-length]))
    then error((), 'Invalid callable prototype member')
  else if (count($root/number-members/*) != count(distinct-values($root/number-members/*/@name)) or
           exists($root/number-members/constant[not(matches(@bits, '^[0-9a-f]{16}$'))]))
    then error((), 'Invalid Number member')
  else if (some $n in 1 to count($features[@error-kind]) satisfies count($features[xs:integer(@error-kind) = $n]) != 1)
    then error((), 'Invalid Error class ID')
  else if (count($root/object-prototype/method) != count(distinct-values($root/object-prototype/method/@name)) or
           (some $i in 1 to count($root/object-prototype/method) satisfies
            xs:integer($root/object-prototype/method[$i]/@id) != $i or
            not('Object.' || $root/object-prototype/method[$i]/@name = $paths)))
    then error((), 'Invalid Object prototype method ID or MDN member')
  else if (some $i in 1 to count($root/well-known-symbols/symbol) satisfies
           xs:integer($root/well-known-symbols/symbol[$i]/@id) != $i or
           not('Symbol.' || $root/well-known-symbols/symbol[$i]/@name = $paths))
    then error((), 'Invalid well-known symbol ID or MDN member')
  else if (count($root/math-members/*) != count(distinct-values($root/math-members/*/@name)) or
           exists($root/math-members/method[@implementation = ('fold','unary','word')][not(@opcode = $instructions/@name)]) or
           (some $m in $root/math-members/method[@implementation=('native','word','fold','unary')] satisfies not('Math.' || $m/@name = $claims[@static-length]/@path)) or
           exists($root/math-members/constant[not(matches(@value, '^0x1[.][0-9a-f]+p[+-][0-9]+$'))]))
    then error((), 'Invalid Math member lowering')
  else if (count($root/export-abi/type) != count(distinct-values($root/export-abi/type/@name)) or
           count($root/export-abi/type) != count(distinct-values($root/export-abi/type/@tag ! xs:integer(.))) or
           exists($root/export-abi/type[not(@wasm = ('i32','i64','f64','void'))]))
    then error((), 'Invalid source ABI type')
  else if (count($root/modules/module) != count(distinct-values($root/modules/module/@path))) then error((), 'Duplicate source path')
  else if (some $module in $root/modules/module satisfies
    (some $path in tokenize(string($module/@needs), ' ') satisfies
      ($path = $module/@path or not($path = $root/modules/module/@path))))
    then error((), 'Unknown or self-referencing module dependency')
  else if (exists($root/modules/module[@uses and not(@uses = $root/dependencies/dependency/@name)]))
    then error((), 'Unknown external module dependency')
  else if (some $module in $root/modules/module[@layer != 'generated'][matches(@path,'[.][ch]$')]
           satisfies exists(local:missing-include($module)))
    then error((), 'A local include is missing from its module dependency list')
  else if (some $module in $root/modules/module[starts-with(@path, 'src/builtin')]
           satisfies analyze-string(unparsed-text(string($module/@path)), '#include\s+"([^"]+)"')/*:match/*:group = ('runtime.h', 'heap.h'))
    then error((), 'A built-in includes builtin.h, not the run loop''s or the heap''s own header')
  else if (not(deep-equal(sort($api), sort($public-functions)))) then error((), 'The C API inventory must match the public header')
  else if (not(deep-equal(sort($datamodel-api), sort($datamodel-functions)))) then error((), 'The datamodel API inventory must match datamodel/datamodel.h')
  else if (not(deep-equal(sort($native-abi/@name ! string(.)), sort($native-names))) or
    (: Ascending and unique from 1; a gap is an id a packet's block (d-native-blocks) has not used yet. :)
    xs:integer($native-abi[1]/@id) lt 1 or
    (some $i in 2 to count($native-abi) satisfies xs:integer($native-abi[$i]/@id) le xs:integer($native-abi[$i - 1]/@id)) or
    (some $m in $root/object-prototype/method satisfies
      $native-abi[@name=upper-case($m/@name)]/@id != $m/@id))
    then error((), 'Native image identifiers must ascend, be unique and cover every declared callable')
  else if (some $index in 1 to count($intrinsics) satisfies
    (: Ascending and unique from 0; a gap is an id a packet's block (d-id-blocks) has not used yet. :)
    (xs:integer($intrinsics[$index]/@id) != (if ($index = 1) then 0 else xs:integer($intrinsics[$index]/@id)) or
     ($index gt 1 and xs:integer($intrinsics[$index]/@id) le xs:integer($intrinsics[$index - 1]/@id)) or
     not(matches($intrinsics[$index]/@name, '^[a-z][a-z0-9_]*$'))))
    then error((), 'Invalid intrinsic identifier')
  else if (exists($builtin-methods[not(@member = $claims/@path) or not(@result-kind = ('map','set','weak_map','weak_set','void','boolean','number','dynamic','string'))]) or
           count($builtin-methods) != count(distinct-values($builtin-methods/@member)) or
           count($builtin-methods) != count(distinct-values($builtin-methods/@name)))
    then error((), 'Built-in method lacks a unique documented member or result kind')
  else if (count($intrinsics) != count(distinct-values($intrinsics/@name)))
    then error((), 'Duplicate intrinsic')
  else if (count($signatures) != count(distinct-values($signatures/@name)) or
           exists($intrinsics[not(@type = $signatures/@name)]))
    then error((), 'Invalid intrinsic signature')
  else if (exists($signatures[count(tokenize(@arguments, ' ')) > 18 or not(@result = ('i32', 'i64', 'f64', 'void'))]))
    then error((), 'Unsupported intrinsic signature shape')
  else if (exists($intrinsics[not(@extension)][preceding-sibling::intrinsic[@extension]]) or
           exists($signatures[not(@extension)][preceding-sibling::signature[@extension]]))
    then error((), 'Extension imports must follow the base imports')
  else if (count($methods) != count(distinct-values($methods)) or exists($methods[not(matches(., '^[a-z]+[.][a-z]+$'))]))
    then error((), 'Invalid host method name')
  else if (exists($intrinsics[@method and not(@method = $methods)]))
    then error((), 'Intrinsic maps to an unknown host method')
  else if (some $packet in $packets satisfies
             (some $id in tokenize($packet/@after) satisfies not($id = $packet/preceding::packet/@id)))
    then error((), 'A packet comes after a packet that is unknown or not earlier in the plan')
  else if (some $packet in $packets satisfies
             (some $id in tokenize($packet/@gates) satisfies not($id = $plan/gate/@id)) or
             (some $id in tokenize($packet/@decisions) satisfies not($id = $plan/decision/@id)))
    then error((), 'A packet names an unknown gate or decision')
  else if (exists($packets/covers[@feature and not(@feature = $keys)]) or
           exists($packets/covers[@case and not(@case = $cases)]) or
           exists($packets/covers[not(@feature or @case)]))
    then error((), 'A packet covers an unknown feature or architecture case')
  else if (exists($packets[@status = 'done' and not(@landed)]) or
           exists($packets[@status != 'done' and @landed]) or
           (some $packet in $packets[@status = 'done'] satisfies
              (some $id in tokenize($packet/@after) satisfies $packets[@id = $id]/@status != 'done')))
    then error((), 'A done packet lacks its commit, waits for an unfinished packet, or an unfinished one names a commit')
  else if (exists($plan/candidate[some $id in tokenize(@needs) satisfies not($id = $packet-ids)]))
    then error((), 'A candidate needs an unknown packet')
  else if (count($plan/corpus/project/@href) != count(distinct-values($plan/corpus/project/@href)) or
           not(unparsed-text-available(string($plan/corpus/@census))))
    then error((), 'A corpus project is listed twice, or the census query is missing')
  else if (not(deep-equal($readme-rows, $plan-rows)))
    then error((), 'The progress table in README.md differs from the plan')
  else if (exists($wide-functions))
    then error((), 'A public function takes more than three parameters: ' || string-join($wide-functions, ', '))
  else if (exists($keys[not(. = $tier-keys)]) or exists($tier-keys[not(. = $keys)]))
    then error((), 'spec/tiers.xml is stale: run mise run census (features differ: ' || string-join(($keys[not(. = $tier-keys)], $tier-keys[not(. = $keys)]), ', ') || ')')
  else if (exists($tiers/(feature | member)[@tier != (if (xs:integer(@everyday-projects) ge xs:integer($tiers/@everyday-projects)) then 'everyday' else 'complete')]))
    then error((), 'A tier in spec/tiers.xml differs from the census rule')
  else if (some $b in $blocks satisfies xs:integer($b/@first) gt xs:integer($b/@last) or
           (some $c in $blocks satisfies not($b is $c) and $b/@table = $c/@table and
              xs:integer($b/@first) le xs:integer($c/@last) and xs:integer($c/@first) le xs:integer($b/@last)))
    then error((), 'Two id blocks of one table overlap, or a block ends before it starts')
  else if (some $table in map:keys($table-ids) satisfies
             (some $id in $table-ids($table) satisfies
                not(some $b in $blocks[@table = $table] satisfies $id ge xs:integer($b/@first) and $id le xs:integer($b/@last))))
    then error((), 'An id in use lies in no block of its table: ' || string-join(
           for $table in map:keys($table-ids), $id in $table-ids($table)
           where not(some $b in $blocks[@table = $table] satisfies $id ge xs:integer($b/@first) and $id le xs:integer($b/@last))
           return $table || ' ' || $id, ', '))
  else if (exists($blocks[not(@packet = ($packet-ids, 'shared'))]))
    then error((), 'An id block names an unknown packet: ' || string-join($blocks[not(@packet = ($packet-ids, 'shared'))]/@packet, ', '))
  else if (exists(local:ir-errors($root))) then error((), local:ir-errors($root)[1])
  else if (exists(local:operator-errors($root))) then error((), local:operator-errors($root)[1])
  else if (exists(local:estree-errors($root))) then error((), local:estree-errors($root)[1])
  else 'Tinyscript specification valid'

