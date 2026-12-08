(: Writes what spec/api.xml (the context item) generates, by $target:
     json  api/api.json: the types' constants, the objects, the operations and the state table, the
           tables every binding reads; and the scenarios every binding runs
     js    api/api.mjs: the same as a JavaScript module
     c     the scenarios as C tables, for the embedding suite's api group (tests/embedding/api.c)
   The json and js files are checked in; make spec fails when one is stale. :)
declare default element namespace "https://www.tinyactors.dev/ns/tinyscript/api";
declare namespace hp = "https://www.tinyactors.dev/ns/tinyscript/host-protocol";
declare namespace output = "http://www.w3.org/2010/xslt-xquery-serialization";
declare option output:method "text";
declare variable $target external;

declare variable $api := /api;
declare variable $protocol := doc(resolve-uri($api/@protocol, base-uri($api)))/hp:host-protocol;

declare function local:bytes($hex as xs:string?) as array(*) {
  array { if ($hex) then (for $i in 1 to string-length($hex) idiv 2
    return local:byte(substring($hex, 2 * $i - 1, 2))) else () }
};

declare function local:byte($hex as xs:string) as xs:integer {
  sum(for $i in 1 to 2 return
    (string-to-codepoints(upper-case(substring($hex, $i, 1))) ! (if (. le 57) then . - 48 else . - 55)) *
    (if ($i = 1) then 16 else 1))
};

declare function local:steps($scenario as element(scenario)) as map(*)* {
  for $step in $scenario/(call, run, reply, resume, cancel)
  return map:merge((
    map { 'step': local-name($step), 'expect': string(($step/@expect, 'OK')[1]) },
    $step/@export ! map { 'export': string(.) },
    $step/@fuel ! map { 'fuel': xs:integer(.) },
    if ($step/self::run and not($step/@fuel)) then map { 'fuel': 10000000 } else (),
    $step/@kind ! map { 'kind': string(.) },
    $step/@thrown ! map { 'thrown': string(.) },
    ($step/@message, $step/@result, $step/@frame, $step/@value) ! map { local-name(.): lower-case(.) }
  ))
};

declare function local:tables() as map(*) {
  map {
    'format': 'tinyscript-api/1',
    'generated': 'from spec/api.xml by spec/api-generate.xq; do not edit',
    'constants': map:merge($api/types/enum ! map { string(@name): map:merge(constant ! map { string(@name): xs:integer(@value) }) }),
    'objects': array { $api/objects/object ! map {
      'name': string(@name), 'type': string(@type), 'threading': string(@threading),
      'opens': array { tokenize(@opens) }, 'closes': array { tokenize(@closes) },
      'outlivedBy': array { tokenize(@outlived-by) } } },
    'operations': array { $api/operations/operation ! map:merge((
      map { 'name': string(@name), 'tier': string(@tier), 'returns': string(@returns),
            'params': array { param ! map { 'name': string(@name), 'type': string(@type),
              'direction': string((@direction, 'in')[1]), 'lifetime': string((@lifetime, 'for-call')[1]) } } },
      @receiver ! map { 'receiver': string(.) }, @call ! map { 'call': string(.) }, @header ! map { 'header': string(.) })) },
    'transitions': array { $protocol/hp:states/hp:transitions/hp:transition ! map:merge((
      map { 'from': string(@from), 'call': string(@call), 'returns': string(@returns), 'to': string(@to) },
      @case ! map { 'case': string(.) })) },
    'scenarios': array { $api/scenarios/scenario ! map {
      'id': string(@id), 'summary': string(summary), 'source': string(source), 'steps': array { local:steps(.) } } }
  }
};

(: A C string literal's body. :)
declare function local:c-text($text as xs:string) as xs:string {
  '"' || replace(replace(replace($text, '\\', '\\\\'), '"', '\\"'), '&#10;', '\\n') || '"'
};

declare function local:c-bytes($hex as xs:string?) as xs:string {
  if (not($hex)) then '{NULL, 0}'
  else '{(const uint8_t[]){' || string-join(local:bytes($hex)?* ! ('0x' || substring('0123456789abcdef', . idiv 16 + 1, 1) ||
    substring('0123456789abcdef', . mod 16 + 1, 1)), ', ') || '}, ' || string-length($hex) idiv 2 || '}'
};

declare function local:c() as xs:string {
  string-join((
    '/* Generated from spec/api.xml by spec/api-generate.xq (target c): the scenarios as C tables for',
    ' * tests/embedding/api.c, which defines api_step and api_scenario. Do not edit. */',
    for $scenario at $n in $api/scenarios/scenario
    return (
      'static const api_step api_steps_' || $n || '[] = {',
      for $step in $scenario/(call, run, reply, resume, cancel)
      let $bytes := ($step/@message, $step/@result, $step/@frame, $step/@value)[1]
      return '    {.step = API_' || upper-case(local-name($step)) ||
        ', .expect = TA_TINYSCRIPT_' || ($step/@expect, 'OK')[1] ||
        (if ($step/self::run) then ', .fuel = ' || ($step/@fuel, 10000000)[1] || 'u' else '') ||
        ($step/@export ! (', .text = ' || local:c-text(.))) ||
        ($step/@thrown ! (', .text = ' || local:c-text(.))) ||
        ($step/@kind ! (', .kind = TA_TINYSCRIPT_' || .)) ||
        (if ($step/@result) then ', .result = true' else '') ||
        ', .bytes = ' || local:c-bytes($bytes) || '},',
      '};'
    ),
    'static const api_scenario api_scenarios[] = {',
    for $scenario at $n in $api/scenarios/scenario
    return '    {' || local:c-text($scenario/@id) || ', ' || local:c-text($scenario/source) || ', api_steps_' || $n ||
      ', sizeof api_steps_' || $n || ' / sizeof api_steps_' || $n || '[0]},',
    '};',
    ''), '&#10;')
};

switch ($target)
  case 'json' return serialize(local:tables(), map { 'method': 'json', 'indent': true(), 'escape-solidus': false() }) || '&#10;'
  case 'js' return '// Generated from spec/api.xml by spec/api-generate.xq (target js); do not edit.&#10;' ||
    'export const api = ' || serialize(local:tables(), map { 'method': 'json', 'indent': true(), 'escape-solidus': false() }) || ';&#10;'
  case 'c' return local:c()
  default return error(QName('', 'TARGET'), 'target is json, js or c, not ' || $target)
