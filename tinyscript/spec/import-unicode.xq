declare namespace output = "http://www.w3.org/2010/xslt-xquery-serialization";
declare option output:indent "yes";
declare variable $derived external;
declare variable $characters external;
declare variable $special external;
declare variable $normalization external;

(: Store sorted pairs of inclusive-start, exclusive-end. Two adjoining source
   ranges contribute the same boundary twice and cancel each other. :)
declare function local:bounds($ranges as xs:string*) as element(bound)* {
  for $range in $ranges
  let $ends := tokenize($range, '\.\.')
  for $point in (parse-integer($ends[1],16), parse-integer($ends[last()],16) + 1)
  group by $point
  where count($range) = 1
  order by $point
  return <bound value="{$point}"/>
};

(: Group simple mappings, sorted by code point, into runs: code points
   start, start + stride, ... (stride 1 or 2, at most 1024 of them) that all
   map by the same delta. :)
declare function local:runs($pairs as array(xs:integer)*) as element(run)* {
  let $runs := fold-left($pairs, (), function($runs, $pair) {
    let $last := $runs[last()]
    let $delta := $pair(2) - $pair(1)
    let $next := if (empty($last)) then -1 else $last?start + $last?count * $last?stride
    return
      if (exists($last) and $last?delta = $delta and $last?count lt 1024 and (
            $pair(1) = $next or ($last?count = 1 and $pair(1) = $last?start + 2)))
      then ($runs[position() lt last()],
            map { 'start': $last?start, 'delta': $delta, 'count': $last?count + 1,
                  'stride': if ($last?count = 1) then $pair(1) - $last?start else $last?stride })
      else ($runs, map { 'start': $pair(1), 'delta': $delta, 'count': 1, 'stride': 1 })
  })
  for $run in $runs
  return <run start="{$run?start}" count="{$run?count}" stride="{$run?stride}" delta="{$run?delta}"/>
};

declare function local:points($field as xs:string) as xs:integer* {
  tokenize(normalize-space($field), ' ') ! parse-integer(., 16)
};


(: The full decomposition of a code point (Unicode 3.11, D68 and D65): each mapping applied again
   to what it gives, compatibility mappings only when $compatibility. :)
declare function local:decompose($point as xs:integer, $mappings as map(*), $compatibility as xs:boolean) as xs:integer* {
  let $mapping := $mappings($point)
  return if (empty($mapping) or ($mapping?compatibility and not($compatibility))) then $point
    else $mapping?targets ! local:decompose(., $mappings, $compatibility)
};

declare function local:units($points as xs:integer*) as xs:integer {
  sum($points ! (if (. ge 65536) then 2 else 1))
};

(: Decompositions in runs of consecutive code points whose decompositions take the same number of
   UTF-16 units; a run's targets follow one another. :)
declare function local:decomposition-runs($entries as array(*)*) as element(run)* {
  let $runs := fold-left($entries, (), function($runs, $entry) {
    let $last := $runs[last()]
    return if (exists($last) and $last?units = local:units($entry(2)) and $entry(1) = $last?start + $last?count
               and $last?count lt 65535)
      then ($runs[position() lt last()], map:put(map:put($last, 'count', $last?count + 1), 'targets', ($last?targets, $entry(2))))
      else ($runs, map { 'start': $entry(1), 'count': 1, 'units': local:units($entry(2)), 'targets': $entry(2) })
  })
  for $run in $runs
  return <run start="{$run?start}" count="{$run?count}" units="{$run?units}" targets="{$run?targets}"/>
};

let $lines := tokenize(unparsed-text(string($derived)), '\r?\n')
let $records := tokenize(unparsed-text(string($characters)), '\r?\n')
let $fields := $records[. != ''] ! array { tokenize(., ';') }
let $casing := (tokenize(unparsed-text(string($special)), '\r?\n') ! substring-before(., '#'))[normalize-space(.) != '']
  ! array { tokenize(., ';') ! normalize-space(.) }
let $mappings := map:merge(
  for $record in $fields
  let $mapping := $record(6)
  where $mapping != ''
  let $compatibility := starts-with($mapping, '<')
  let $targets := tokenize(normalize-space(if ($compatibility) then substring-after($mapping, '>') else $mapping), ' ') ! parse-integer(., 16)
  return map:entry(parse-integer($record(1), 16), map { 'compatibility': $compatibility, 'targets': $targets }))
let $excluded := for $line in tokenize(unparsed-text(string($normalization)), '\r?\n')
  let $field := tokenize(substring-before($line, '#'), ';') ! normalize-space(.)
  where $field[2] = 'Full_Composition_Exclusion'
  let $ends := tokenize($field[1], '\.\.') ! parse-integer(., 16)
  return $ends[1] to $ends[last()]
let $points := sort(map:keys($mappings))
let $canonical := for $point in $points
  where not($mappings($point)?compatibility)
  return [$point, local:decompose($point, $mappings, false())]
let $compatible := for $point in $points
  let $full := local:decompose($point, $mappings, true())
  where not(deep-equal($full, local:decompose($point, $mappings, false())))
  return [$point, $full]
return <unicode version="17.0.0" license="Unicode-3.0">
  <source file="DerivedCoreProperties.txt" sha256="24c7fed1195c482faaefd5c1e7eb821c5ee1fb6de07ecdbaa64b56a99da22c08"/>
  <source file="UnicodeData.txt" sha256="2e1efc1dcb59c575eedf5ccae60f95229f706ee6d031835247d843c11d96470c"/>
  <source file="SpecialCasing.txt" sha256="efc25faf19de21b92c1194c111c932e03d2a5eaf18194e33f1156e96de4c9588"/>
  <source file="DerivedNormalizationProps.txt" sha256="71fd6a206a2c0cdd41feb6b7f656aa31091db45e9cedc926985d718397f9e488"/>
  {for $name in ('ID_Start','ID_Continue')
   return <property name="{$name}">{local:bounds(
     for $line in $lines
     let $fields := tokenize(substring-before($line,'#'),';') ! normalize-space(.)
     where $fields[2] = $name
     return $fields[1]
   )}</property>}
  <property name="Space_Separator">{local:bounds(
    for $line in $records[contains(.,';Zs;')]
    let $fields := tokenize($line,';')
    where $fields[3] = 'Zs'
    return $fields[1]
  )}</property>
  {for $name in ('Cased','Case_Ignorable')
   return <property name="{$name}" use="text">{local:bounds(
     for $line in $lines
     let $fields := tokenize(substring-before($line,'#'),';') ! normalize-space(.)
     where $fields[2] = $name
     return $fields[1]
   )}</property>}
  {for $mapping in (map { 'name': 'lower', 'field': 14 }, map { 'name': 'upper', 'field': 13 })
   return <case-mapping name="{$mapping?name}">{local:runs(
     for $record in $fields
     where $record($mapping?field) != ''
     return [parse-integer($record(1), 16), parse-integer($record($mapping?field), 16)]
   )}</case-mapping>}
  <special-casing>{
    for $entry in $casing
    where array:size($entry) le 5 and $entry(5) = ''
    let $lower := local:points($entry(2)), $upper := local:points($entry(4))
    where count($lower) gt 1 or count($upper) gt 1
    order by parse-integer($entry(1), 16)
    return <entry code="{parse-integer($entry(1), 16)}">{
      if (count($lower) gt 1) then attribute lower { $lower } else (),
      if (count($upper) gt 1) then attribute upper { $upper } else ()
    }</entry>
  }</special-casing>
  <combining-classes>{
    let $classes := for $record in $fields
      let $class := xs:integer($record(4))
      where $class ne 0
      return [parse-integer($record(1), 16), $class]
    for $entry at $position in $classes
    let $previous := $classes[$position - 1]
    let $next := $classes[$position + 1]
    return (
      if (empty($previous) or $previous(1) ne $entry(1) - 1 or $previous(2) ne $entry(2))
      then <class start="{$entry(1)}" value="{$entry(2)}"/> else (),
      if (empty($next) or $next(1) ne $entry(1) + 1)
      then <class start="{$entry(1) + 1}" value="0"/> else ())
  }</combining-classes>
  <decompositions name="canonical">{local:decomposition-runs($canonical)}</decompositions>
  <decompositions name="compatibility">{local:decomposition-runs($compatible)}</decompositions>
  <compositions>{
    for $point in $points
    let $mapping := $mappings($point)
    where not($mapping?compatibility) and count($mapping?targets) = 2 and not($point = $excluded)
    order by $mapping?targets[2], $mapping?targets[1]
    return <compose first="{$mapping?targets[1]}" second="{$mapping?targets[2]}" composite="{$point}"/>
  }</compositions>
</unicode>
