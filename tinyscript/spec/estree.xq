(: The ESTree projection's tables (build/estree.inc) from the specification's <estree>
   (d-estree, d-ir-generated), which src/estree.c reads: each map's variants and each variant's
   properties, in order, and a rule per grammar symbol and per named map.

   Every symbol and field a map names must be one of the grammar's constants, which
   tools/grammar-symbols.xq wrote into $symbols (build/grammar-symbols.h): a name that is not
   stops the generation here, before the C compiler would. :)
declare option output:method "text";

declare variable $symbols external;

declare variable $estree := /tinyscript/estree;
declare variable $header := unparsed-text($symbols);
declare variable $known-symbols := analyze-string($header, 'TA_GRAMMAR_([A-Za-z0-9_]+) = ')/*:match/*:group ! string(.);
declare variable $known-fields := analyze-string($header, 'TA_GRAMMAR_FIELD_([A-Za-z0-9_]+) = ')/*:match/*:group ! string(.);

declare variable $symbol-attributes := ('symbol', 'when-symbol', 'when-parent', 'when-lacks', 'when-last', 'when-scope-lacks', 'when-in', 'when-is',
  'when-has', 'in', 'separator');
declare variable $field-attributes := ('field', 'when-first', 'when-field', 'when-without');

declare variable $unknown :=
  ($estree//@*[local-name() = $symbol-attributes][not(parent::map) or local-name() = 'symbol']
     [not(string(.) = $known-symbols)] ! ('symbol ' || string(.)),
   ($estree/(skip, scopes)/@symbols ! tokenize(.), $estree/scopes/@head ! string(.))[not(. = $known-symbols)] ! ('symbol ' || .),
   $estree/scopes/@key[not(. = $known-fields)] ! ('field ' || string(.)),
   $estree//@*[local-name() = $field-attributes][not(string(.) = $known-fields)] ! ('field ' || string(.)));

declare variable $maps := $estree/map;
declare variable $named := $maps[@rule];
declare variable $variants := $maps/*;
declare variable $properties := $variants/*;

declare function local:c-name($rule as xs:string) as xs:string { 'TA_ESTREE_RULE_' || translate($rule, '-', '_') };

declare function local:symbol($name as attribute()?) as xs:string {
  if (empty($name)) then '0' else 'TA_GRAMMAR_' || string($name)
};

declare function local:field($name as attribute()?) as xs:string {
  if (empty($name)) then '0' else 'TA_GRAMMAR_FIELD_' || string($name)
};

declare function local:string($text as xs:string?) as xs:string {
  if (empty($text)) then 'NULL' else '"' || replace(replace($text, '\\', '\\\\'), '"', '\\"') || '"'
};

declare function local:rule($name as attribute()?) as xs:string {
  if (empty($name)) then '0' else local:c-name(string($name))
};

declare function local:condition($element as element()) as xs:string {
  let $parts := (
    $element/@when-mode ! ('.mode = TA_ESTREE_' || upper-case(.)),
    $element/@when-symbol ! ('.symbol = ' || local:symbol(.)),
    $element/@when-parent ! ('.parent = ' || local:symbol(.)),
    $element/@when-lacks ! ('.lacks = ' || local:symbol(.)),
    $element/@when-last ! ('.last = ' || local:symbol(.)),
    $element/@when-without ! ('.without = ' || local:field(.)),
    $element/@when-scope-lacks ! ('.scope_lacks = ' || local:symbol(.)),
    $element/@when-in ! ('.in = ' || local:symbol(.)),
    $element/@when-first ! ('.first = ' || local:field(.)),
    $element/@when-field ! ('.field = ' || local:field(.)),
    $element/@when-is ! ('.is = ' || local:symbol(.)),
    $element/@when-has ! ('.has = ' || local:symbol(.)),
    $element/@when-text ! ('.text = ' || local:string(.)))
  return '{' || (if (empty($parts)) then '0' else string-join($parts, ', ')) || '}'
};

declare variable $sources := map {
  'child': 'NODE', 'children': 'NODES', 'name': 'NAME', 'elements': 'ELEMENTS', 'slot': 'SLOT', 'text': 'TEXT', 'has': 'HAS',
  'string': 'STRING', 'word': 'WORD', 'goal': 'GOAL', 'directive': 'DIRECTIVE', 'regex': 'REGEX'
};

declare function local:property($property as element()) as xs:string {
  let $source := if ($property/self::same) then (if ($property/@array = 'true') then 'SAMES' else 'SAME')
                 else $sources(local-name($property))
  return '    {' || string-join((
    '.when = ' || local:condition($property),
    '.source = TA_ESTREE_SOURCE_' || $source,
    '.mode = TA_ESTREE_' || (if ($property/@mode = 'pattern') then 'PATTERN' else if ($property/@mode = 'inherit') then 'ANY' else 'EXPRESSION'),
    $property/@in ! ('.in = ' || local:symbol(.)),
    $property/@field ! ('.field = ' || local:field(.)),
    ($property/@symbol, $property/@separator) ! ('.symbol = ' || local:symbol(.)),
    $property/@rule ! ('.rule = ' || local:rule(.)),
    ($property/@from, $property/@index) ! ('.from = ' || string(.)),
    $property/@to ! ('.to = ' || string(.)),
    '.name = ' || local:string($property/@property),
    $property/@value ! ('.value = ' || local:string(.))), ', ') || '},'
};

declare function local:variant($variant as element()) as xs:string {
  let $first := count($variant/preceding::*[parent::*/parent::map][ancestor::estree])
  return '    {' || string-join((
    '.when = ' || local:condition($variant),
    '.kind = TA_ESTREE_' || upper-case(local-name($variant)),
    $variant/@field ! ('.field = ' || local:field(.)),
    $variant/@type ! ('.type = ' || local:string(.)),
    '.first = ' || $first,
    '.count = ' || count($variant/*)), ', ') || '},'
};

if (exists($unknown)) then error((), 'spec/estree.xq: not in the grammars: ' || string-join(distinct-values($unknown), ', '))
else string-join((
  '/* Generated by spec/estree.xq from spec/tinyscript.xml; do not edit. */',
  '',
  '/* The named rules, after the grammar' || "'" || 's symbols. */',
  'enum {',
  for $map at $index in $named
  return '    ' || local:c-name($map/@rule) || (if ($index = 1) then ' = TA_GRAMMAR_SYMBOL_COUNT' else '') || ',',
  '    TA_ESTREE_RULE_COUNT',
  '};',
  '',
  'static const ta_estree_property ta_estree_properties[] = {',
  $properties ! local:property(.),
  '    {0}',
  '};',
  '',
  'static const ta_estree_variant ta_estree_variants[] = {',
  $variants ! local:variant(.),
  '    {.kind = TA_ESTREE_SKIP},',
  '};',
  '',
  'enum { TA_ESTREE_SCOPE_KEY = ' || local:field($estree/scopes/@key) || ', TA_ESTREE_SCOPE_HEAD = ' || local:symbol($estree/scopes/@head) || ' };',
  '',
  'static const bool ta_estree_scopes[TA_GRAMMAR_SYMBOL_COUNT] = {',
  tokenize($estree/scopes/@symbols) ! ('    [TA_GRAMMAR_' || . || '] = true,'),
  '};',
  '',
  'static const ta_estree_rule ta_estree_rules[TA_ESTREE_RULE_COUNT] = {',
  for $map in $maps
  let $first := count($map/preceding-sibling::map/*)
  return '    [' || (if ($map/@rule) then local:c-name($map/@rule) else local:symbol($map/@symbol)) || '] = {' || $first || ', ' || count($map/*) || '},',
  for $symbol in tokenize($estree/skip/@symbols)
  return '    [TA_GRAMMAR_' || $symbol || '] = {' || count($variants) || ', 1},',
  '};',
  ''), '&#10;')
