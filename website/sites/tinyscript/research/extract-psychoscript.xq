(:
  Extract the exact language and standard-library support map of
  anomalyco/psychoscript directly from its TypeScript source, prelude,
  Rust host table, interpreter-support.md checklist and test262 manifest
  using sxml's built-in tree-sitter support (typescript, javascript,
  markdown).

  Usage:
    mise exec -- sxml xquery --allow-file-access \
      --param=repo=/path/to/anomalyco/psychoscript \
      --param=commit=5428a8ae365dae9b81a05fb683a963bcdb17ae7d \
      --param=version=0.13.0 \
      research/extract-psychoscript.xq \
      > research/psychoscript-support.xml
:)
declare namespace output = "http://www.w3.org/2010/xslt-xquery-serialization";
declare namespace ps = "https://tinyscript.tinyactors.dev/ns/psychoscript-support";
declare option output:method "xml";
declare option output:indent "yes";
declare option output:omit-xml-declaration "no";
declare option output:encoding "UTF-8";

declare variable $repo as xs:string external;
declare variable $commit as xs:string external;
declare variable $version as xs:string external;
declare variable $repository as xs:string := "https://github.com/anomalyco/psychoscript";

declare function local:ts($rel as xs:string) as document-node() {
  tree-sitter:parse(unparsed-text($repo || "/" || $rel), "typescript")
};

declare function local:unquote($s as xs:string) as xs:string {
  replace(normalize-space($s), '^["''`]|["''`]$', '')
};

(: Extract string literals inside an array expression node :)
declare function local:string-items($node as node()*) as xs:string* {
  for $sf in $node//string/string_fragment
  return string($sf)
};

(: Extract first string literal of each [name, arity, impl] tuple in a methods(...) array :)
declare function local:method-tuples($arg as node()?) as xs:string* {
  if (not($arg instance of element(array))) then ()
  else
  for $el in $arg/*
  return
    if ($el instance of element(array)) then
      string(($el/string/string_fragment)[1])
    else if ($el instance of element(call_expression)) then
      let $arg1 := string(($el/arguments/string/string_fragment)[1])
      return if ($arg1 != '') then $arg1 else ()
    else if ($el instance of element(spread_element)) then
      let $expr := $el/*[not(self::sxml:token)]
      return
        if ($expr//identifier = 'iteratorMethods') then
          ('entries', 'keys', 'values')
        else if ($expr//call_expression/*[@field = 'function']/property_identifier = 'map') then
          local:string-items($expr//call_expression/*[@field = 'function']/parenthesized_expression)
        else ()
    else ()
};

(: Map a file's methods(), constants(), defineAccessor(), and special arrays to a built-in record :)
declare function local:extract-builtin(
  $name as xs:string,
  $file as xs:string,
  $fn-name as xs:string,
  $extra-statics as xs:string*,
  $extra-proto as xs:string*,
  $extra-accessors as xs:string*
) as element(ps:builtin) {
  let $doc := local:ts($file)
  let $fn := $doc//variable_declarator[identifier[@field = 'name'] = $fn-name][1]
  let $scope := if (exists($fn)) then $fn else $doc/*

  (: Partition methods(builtins, target, [...]) into static vs prototype by target name.
     Targets of the form builtins.<X> / ctx.builtins.<X> are always intrinsic prototypes;
     only builtins.<$name> belongs to this built-in, and none of them are statics. :)
  let $method-calls := $scope//call_expression[identifier[@field = 'function'] = 'methods']
  let $statics-from-methods :=
    for $c in $method-calls
    let $args := $c/arguments/*[not(self::sxml:token)]
    let $target := normalize-space($args[2])
    where not($target = ('proto', 'prototype'))
      and not(starts-with($target, 'builtins.'))
      and not(starts-with($target, 'ctx.builtins.'))
    return local:method-tuples($args[3])
  let $proto-from-methods :=
    for $c in $method-calls
    let $args := $c/arguments/*[not(self::sxml:token)]
    let $target := normalize-space($args[2])
    where $target = ('proto', 'prototype', 'builtins.' || $name, 'ctx.builtins.' || $name)
    return local:method-tuples($args[3])

  let $const-calls := $scope//call_expression[identifier[@field = 'function'] = 'constants']
  let $consts :=
    for $c in $const-calls
    let $obj := $c/arguments/*[not(self::sxml:token)][2]
    for $k in $obj/pair/*[@field = 'key']
    return local:unquote(string($k))

  let $accessor-calls := $scope//call_expression[identifier[@field = 'function'] = 'defineAccessor']
  let $accessors :=
    for $c in $accessor-calls
    let $key := $c/arguments/*[not(self::sxml:token)][2]
    where $key instance of element(string)
    return string($key/string_fragment)

  let $all-statics := sort(distinct-values(($statics-from-methods, $extra-statics)[. != '']))
  let $all-consts := sort(distinct-values($consts[. != '']))
  let $all-proto := sort(distinct-values(($proto-from-methods, $extra-proto)[. != '']))
  let $all-accessors := sort(distinct-values(($accessors, $extra-accessors)[. != '']))

  return
    <builtin xmlns="https://tinyscript.tinyactors.dev/ns/psychoscript-support" name="{$name}" source="{$file}">
      { if (exists($all-consts)) then <constants>{ for $x in $all-consts return <item>{$x}</item> }</constants> else () }
      { if (exists($all-statics)) then <statics>{ for $x in $all-statics return <item>{$x}</item> }</statics> else () }
      { if (exists($all-accessors)) then <accessors>{ for $x in $all-accessors return <item>{$x}</item> }</accessors> else () }
      { if (exists($all-proto)) then <prototype>{ for $x in $all-proto return <item>{$x}</item> }</prototype> else () }
    </builtin>
};

(: 1. Syntax from src/compiler/compile.ts :)
let $compile := local:ts("src/compiler/compile.ts")
let $statements :=
  sort(distinct-values(
    for $p in $compile//variable_declarator[identifier[@field = 'name'] = 'statements']/object/pair/*[@field = 'key']
    return local:unquote(string($p))
  ))
let $expressions :=
  sort(distinct-values(
    for $p in $compile//variable_declarator[identifier[@field = 'name'] = 'expressions']/object/pair/*[@field = 'key']
    return local:unquote(string($p))
  ))
let $patterns :=
  sort(distinct-values(
    for $c in $compile//switch_statement[parenthesized_expression//member_expression = 'pattern.type']//switch_case/string/string_fragment
    return string($c)
  ))

(: 2. Globals & intrinsics from src/runtime/globals.ts & intrinsics.ts :)
let $globals-doc := local:ts("src/runtime/globals.ts")
let $intrinsics-doc := local:ts("src/runtime/intrinsics.ts")
let $error-types :=
  for $s in $intrinsics-doc//variable_declarator[identifier[@field = 'name'] = 'errorTypes']//string/string_fragment
  return string($s)
let $builtin-protos :=
  for $s in $intrinsics-doc//variable_declarator[identifier[@field = 'name'] = 'builtins']//string/string_fragment
  return string($s)
let $global-names :=
  distinct-values((
    for $p in $globals-doc//variable_declarator[identifier[@field = 'name'] = 'table']/object/pair/*[@field = 'key']
    return local:unquote(string($p)),
    'Buffer',
    $error-types
  ))

(: 3. Prelude-installed methods from src/prelude/source.ts (TS -> embedded JS via tree-sitter) :)
let $prelude-ts := local:ts("src/prelude/source.ts")
let $prelude-raw := string(($prelude-ts//variable_declarator[identifier[@field = 'name'] = 'code']//template_string)[1])
let $prelude-js := tree-sitter:parse(replace($prelude-raw, '^`|`$', ''), "javascript")
let $prelude-installed :=
  for $fn in $prelude-js/program/(function_declaration | generator_function_declaration)
  let $name := string($fn/identifier[@field = 'name'])
  where contains($name, '$')
  return $name

(: Helper to collect prelude methods for a given owner (static or prototype) :)
let $prelude-for := function($owner as xs:string, $kind as xs:string) as xs:string* {
  for $n in $prelude-installed
  let $parts := tokenize($n, '\$')
  where $parts[1] = $owner
    and (if ($kind = 'prototype') then $parts[2] = 'prototype' and count($parts) = 3
         else count($parts) = 2)
  return $parts[last()]
}

(: Dynamic-array definitions parsed with tree-sitter from their source files :)
let $date-doc := local:ts("src/stdlib/date.ts")
let $date-getters := local:string-items($date-doc//variable_declarator[identifier[@field = 'name'] = 'getters'])
let $date-setters :=
  for $a in $date-doc//variable_declarator[identifier[@field = 'name'] = 'setters']//array/array
  return string(($a/string/string_fragment)[1])
let $date-locales :=
  for $m in $date-doc//spread_element//call_expression[member_expression/property_identifier = 'map']/member_expression/parenthesized_expression
  return local:string-items($m)

let $regexp-doc := local:ts("src/stdlib/regexp.ts")
let $regexp-flags := local:string-items($regexp-doc//variable_declarator[identifier[@field = 'name'] = 'flagProperties'])

let $url-doc := local:ts("src/stdlib/url.ts")
let $url-props := local:string-items($url-doc//variable_declarator[identifier[@field = 'name'] = 'urlProperties'])

let $ta-doc := local:ts("src/stdlib/typed-array.ts")
let $dv-types :=
  for $a in $ta-doc//variable_declarator[identifier[@field = 'name'] = 'viewTypes']//array/array
  let $t := string(($a/string/string_fragment)[1])
  return ('get' || $t, 'set' || $t)

let $prom-doc := local:ts("src/runtime/promises.ts")
let $prom-statics := local:string-items($prom-doc//variable_declarator[identifier[@field = 'name'] = 'promiseStatics'])

let $console-doc := local:ts("src/stdlib/console.ts")
let $console-methods := local:string-items($console-doc//variable_declarator[identifier[@field = 'name'] = 'consoleMethods'])

let $buffer-doc := local:ts("src/stdlib/buffer.ts")
let $buffer-numeric := local:string-items($buffer-doc//variable_declarator[identifier[@field = 'name'] = 'numeric'])

let $builtins := (
  local:extract-builtin("Object", "src/stdlib/object.ts", "objectGlobal", $prelude-for("Object", "static"), $prelude-for("Object", "prototype"), ()),
  local:extract-builtin("Function", "src/runtime/globals.ts", "functionGlobal", $prelude-for("Function", "static"), $prelude-for("Function", "prototype"), ("caller", "arguments")),
  local:extract-builtin("Array", "src/stdlib/array.ts", "arrayGlobal", $prelude-for("Array", "static"), $prelude-for("Array", "prototype"), ()),
  local:extract-builtin("String", "src/stdlib/string.ts", "stringGlobal", $prelude-for("String", "static"), $prelude-for("String", "prototype"), ()),
  local:extract-builtin("Number", "src/stdlib/number.ts", "numberGlobal", $prelude-for("Number", "static"), $prelude-for("Number", "prototype"), ()),
  local:extract-builtin("BigInt", "src/stdlib/number.ts", "bigintGlobal", $prelude-for("BigInt", "static"), $prelude-for("BigInt", "prototype"), ()),
  local:extract-builtin("Boolean", "src/stdlib/number.ts", "booleanGlobal", (), (), ()),
  local:extract-builtin("Symbol", "src/runtime/globals.ts", "symbolGlobal", (), (), ()),
  local:extract-builtin("Math", "src/stdlib/math.ts", "mathGlobal", $prelude-for("Math", "static"), (), ()),
  local:extract-builtin("JSON", "src/stdlib/json.ts", "jsonGlobal", (), (), ()),
  local:extract-builtin("Date", "src/stdlib/date.ts", "dateGlobal", (), ($date-getters, $date-setters, $date-locales), ()),
  local:extract-builtin("RegExp", "src/stdlib/regexp.ts", "regexpGlobal", (), (), $regexp-flags),
  local:extract-builtin("Map", "src/stdlib/collections.ts", "mapGlobal", $prelude-for("Map", "static"), $prelude-for("Map", "prototype"), ()),
  local:extract-builtin("Set", "src/stdlib/collections.ts", "setGlobal", $prelude-for("Set", "static"), $prelude-for("Set", "prototype"), ()),
  local:extract-builtin("WeakMap", "src/stdlib/collections.ts", "weakMapGlobal", (), (), ()),
  local:extract-builtin("WeakSet", "src/stdlib/collections.ts", "weakSetGlobal", (), (), ()),
  local:extract-builtin("Promise", "src/runtime/promises.ts", "promiseGlobal", $prom-statics, (), ()),
  local:extract-builtin("Iterator", "src/stdlib/iterator.ts", "iteratorGlobals", $prelude-for("Iterator", "static"), $prelude-for("Iterator", "prototype"), ()),
  local:extract-builtin("Generator", "src/runtime/generators.ts", "generatorGlobals", (), (), ()),
  local:extract-builtin("AsyncGenerator", "src/runtime/generators.ts", "generatorGlobals", (), (), ()),
  local:extract-builtin("IteratorHelper", "src/runtime/generators.ts", "generatorGlobals", (), (), ()),
  local:extract-builtin("AsyncFromSyncIterator", "src/runtime/generators.ts", "generatorGlobals", (), (), ()),
  local:extract-builtin("Error", "src/runtime/errors.ts", "errorGlobal", ("isError"), ("toString"), ()),
  local:extract-builtin("ArrayBuffer", "src/stdlib/typed-array.ts", "arrayBufferGlobal", (), (), ()),
  local:extract-builtin("DataView", "src/stdlib/typed-array.ts", "dataViewGlobal", (), $dv-types, ()),
  local:extract-builtin("Uint8Array", "src/stdlib/bytes.ts", "uint8ArrayGlobal", $prelude-for("Uint8Array", "static"), $prelude-for("Uint8Array", "prototype"), ()),
  local:extract-builtin("Buffer", "src/stdlib/buffer.ts", "bufferGlobal", ("poolSize"), $buffer-numeric, ()),
  local:extract-builtin("URL", "src/stdlib/url.ts", "urlGlobal", (), (), $url-props),
  local:extract-builtin("URLSearchParams", "src/stdlib/url.ts", "urlSearchParamsGlobal", (), (), ()),
  local:extract-builtin("Headers", "src/stdlib/headers.ts", "headersGlobal", (), (), ()),
  local:extract-builtin("TextEncoder", "src/stdlib/bytes.ts", "textEncoderGlobal", (), (), ()),
  local:extract-builtin("TextDecoder", "src/stdlib/bytes.ts", "textDecoderGlobal", (), (), ()),
  local:extract-builtin("crypto", "src/stdlib/web.ts", "cryptoGlobal", (), (), ()),
  local:extract-builtin("console", "src/stdlib/console.ts", "consoleGlobal", $console-methods, (), ())
)

(: 4. Rust-only globals from rust/crates/psychoscript/src/host.rs :)
let $rust-host := unparsed-text($repo || "/rust/crates/psychoscript/src/host.rs")
let $rust-global-block := substring-before(substring-after($rust-host, 'pub const GLOBAL_NAMES: &amp;[&amp;str] = &amp;['), '];')
let $rust-globals :=
  for $m in analyze-string($rust-global-block, '"([A-Za-z0-9_$]+)"')//fn:match
  return string($m/fn:group[@nr = 1])
let $rust-extra-globals := $rust-globals[not(. = $global-names)]

(: 5. interpreter-support.md checklist parsed via tree-sitter markdown :)
let $md := tree-sitter:parse(unparsed-text($repo || "/interpreter-support.md"), "markdown")
let $md-sections :=
  for $sec in $md//section[atx_heading/atx_h2_marker]
  let $title := normalize-space($sec/atx_heading/*[@field = 'heading_content'])
  let $checked := $sec/list/list_item[task_list_marker_checked]
  let $unchecked := $sec/list/list_item[task_list_marker_unchecked]
  let $gaps :=
    for $u in $unchecked
    return normalize-space(string-join($u/paragraph, ' '))
  return
    <section xmlns="https://tinyscript.tinyactors.dev/ns/psychoscript-support" title="{$title}" checked="{count($checked)}" unchecked="{count($unchecked)}">
      { for $text in $gaps return <gap>{$text}</gap> }
    </section>

(: 6. test262 manifest & skipped counts :)
let $manifest := parse-json(unparsed-text($repo || "/test/test262/manifest.json"))
let $skipped-lines :=
  for $line in tokenize(unparsed-text($repo || "/test/test262/skipped.txt"), '\r?\n')
  let $t := normalize-space($line)
  where $t != '' and not(starts-with($t, '#'))
  return $t

return
<psychoscript-support xmlns="https://tinyscript.tinyactors.dev/ns/psychoscript-support" repository="{$repository}" commit="{$commit}" version="{$version}">
  <syntax>
    <statements count="{count($statements)}">{ for $s in $statements return <node>{$s}</node> }</statements>
    <expressions count="{count($expressions)}">{ for $e in $expressions return <node>{$e}</node> }</expressions>
    <patterns count="{count($patterns)}">{ for $p in $patterns return <node>{$p}</node> }</patterns>
  </syntax>
  <globals count="{count($global-names)}">
    { for $g in $global-names return <global>{$g}</global> }
  </globals>
  <rust-extra-globals count="{count($rust-extra-globals)}">
    { for $g in $rust-extra-globals return <global>{$g}</global> }
  </rust-extra-globals>
  <error-types count="{count($error-types)}">
    { for $e in $error-types return <error>{$e}</error> }
  </error-types>
  <intrinsics count="{count($builtin-protos)}">
    { for $b in $builtin-protos return <intrinsic>{$b}</intrinsic> }
  </intrinsics>
  <builtins count="{count($builtins)}">
    {$builtins}
  </builtins>
  <prelude-installed count="{count($prelude-installed)}">
    { for $p in sort($prelude-installed) return <fn>{replace($p, '\$', '.')}</fn> }
  </prelude-installed>
  <checklist total-checked="{sum($md-sections/@checked)}" total-unchecked="{sum($md-sections/@unchecked)}">
    {$md-sections}
  </checklist>
  <test262 revision="{$manifest?revision}" skipped-files="{count($skipped-lines)}">
    <excluded-flags>{ for $f in $manifest?flags?* return <flag>{$f}</flag> }</excluded-flags>
    <excluded-boundaries>{ for $k in sort(map:keys($manifest?boundaries)) return <boundary name="{$k}">{$manifest?boundaries($k)}</boundary> }</excluded-boundaries>
    <excluded-features count="{count($manifest?features?*)}">{ for $f in $manifest?features?* return <feature>{$f}</feature> }</excluded-features>
  </test262>
</psychoscript-support>
