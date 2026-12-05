declare namespace output = "http://www.w3.org/2010/xslt-xquery-serialization";
declare option output:indent "yes";
declare variable $derived external;
declare variable $characters external;
declare variable $special external;
declare variable $normalization external;
declare variable $proplist external;
declare variable $emoji external;
declare variable $mirrored external;
declare variable $categories external;
declare variable $scripts external;
declare variable $extensions external;
declare variable $names external;
declare variable $values external;
declare variable $sequences external;
declare variable $zwj external;

(: The fields of a UCD file's data lines, trimmed, its comments dropped. :)
declare function local:records($file as xs:string) as array(xs:string)* {
  for $line in tokenize(unparsed-text($file), '\r?\n')
  let $data := if (contains($line, '#')) then substring-before($line, '#') else $line
  where normalize-space($data) != ''
  return array { tokenize($data, ';') ! normalize-space(.) }
};

(: The bounds of a set whose ranges' bounds are given: a bound given an odd number of times stays.
   Ranges that do not overlap give their union; a set's bounds given again take it out. :)
declare function local:odd-bounds($points as xs:integer*) as xs:string {
  string-join(
    for $point in $points
    let $given := $point
    group by $point
    where count($given) mod 2 = 1
    order by $point
    return string($point), ' ')
};

declare function local:range-bounds($range as xs:string) as xs:integer* {
  let $ends := tokenize($range, '\.\.') ! parse-integer(., 16)
  return ($ends[1], $ends[last()] + 1)
};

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


(: ECMAScript's binary properties (ECMA-262, table "Binary Unicode property aliases"), each with
   its alias in PropertyAliases.txt; the value sets of General_Category (with its groups, from
   PropertyValueAliases.txt's comments), Script and Script_Extensions, each value with its
   aliases. Every set is its bounds: inclusive starts and exclusive ends. :)
declare function local:properties() as element(properties) {
  let $sources := (local:records(string($derived)), local:records(string($proplist)), local:records(string($emoji)),
                   local:records(string($mirrored)), local:records(string($normalization)))
  let $aliases := local:records(string($names))
  let $value-aliases := local:records(string($values))
  let $category-records := local:records(string($categories))
  let $script-records := local:records(string($scripts))
  let $extension-records := local:records(string($extensions))
  let $all := (0, 1114112)
  let $unassigned := $category-records[?2 = 'Cn'] ! local:range-bounds(?1)
  let $script-names := map:merge($value-aliases[?1 = 'sc'] ! map:entry(?3, ?2))
  return <properties>{
    <binary name="Any" bounds="{local:odd-bounds($all)}"/>,
    <binary name="ASCII" bounds="0 128"/>,
    <binary name="Assigned" bounds="{local:odd-bounds(($all, $unassigned))}"/>,
    for $name in ('ASCII_Hex_Digit', 'Alphabetic', 'Bidi_Control', 'Bidi_Mirrored', 'Case_Ignorable', 'Cased',
        'Changes_When_Casefolded', 'Changes_When_Casemapped', 'Changes_When_Lowercased', 'Changes_When_NFKC_Casefolded',
        'Changes_When_Titlecased', 'Changes_When_Uppercased', 'Dash', 'Default_Ignorable_Code_Point', 'Deprecated',
        'Diacritic', 'Emoji', 'Emoji_Component', 'Emoji_Modifier', 'Emoji_Modifier_Base', 'Emoji_Presentation',
        'Extended_Pictographic', 'Extender', 'Grapheme_Base', 'Grapheme_Extend', 'Hex_Digit', 'IDS_Binary_Operator',
        'IDS_Trinary_Operator', 'ID_Continue', 'ID_Start', 'Ideographic', 'Join_Control', 'Logical_Order_Exception',
        'Lowercase', 'Math', 'Noncharacter_Code_Point', 'Pattern_Syntax', 'Pattern_White_Space', 'Quotation_Mark',
        'Radical', 'Regional_Indicator', 'Sentence_Terminal', 'Soft_Dotted', 'Terminal_Punctuation',
        'Unified_Ideograph', 'Uppercase', 'Variation_Selector', 'White_Space', 'XID_Continue', 'XID_Start')
    let $entry := $aliases[?2 = $name][1]
    return <binary name="{$name}" alias="{if ($name = 'White_Space') then $entry?3 else $entry?1}"
                   bounds="{local:odd-bounds($sources[?2 = $name and array:size(.) = 2] ! local:range-bounds(?1))}"/>,
    for $value in $value-aliases[?1 = 'gc']
    let $name := $value?2
    let $members := if (string-length($name) = 1) then $value-aliases[?1 = 'gc' and string-length(?2) = 2 and starts-with(?2, $name)] ! ?2
                    else if ($name = 'LC') then ('Ll', 'Lt', 'Lu') else $name
    return <category name="{$name}" aliases="{array:subarray($value, 3)?*}"
                     bounds="{local:odd-bounds($category-records[?2 = $members] ! local:range-bounds(?1))}"/>,
    for $value in $value-aliases[?1 = 'sc']
    let $short := $value?2
    let $own := if ($short = 'Zzzz') then local:odd-bounds(($all, $script-records ! local:range-bounds(?1)))
                else local:odd-bounds($script-records[$script-names(?2) = $short] ! local:range-bounds(?1))
    (: Script_Extensions: the script's code points that ScriptExtensions.txt does not list, and those
       whose listed scripts hold it. :)
    let $listed := for $extension in $extension-records
      let $ends := local:range-bounds($extension?1)
      for $script in $script-records[$script-names(?2) = $short]
      let $range := local:range-bounds($script?1)
      let $start := max(($ends[1], $range[1])), $end := min(($ends[2], $range[2]))
      where $start lt $end
      return ($start, $end)
    let $extended := $extension-records[tokenize(?2, ' ') = $short] ! local:range-bounds(?1)
    return <script name="{$short}" aliases="{array:subarray($value, 3)?*}" bounds="{$own}"
                   extensions="{if ($short = 'Zzzz') then $own else local:odd-bounds((tokenize($own, ' ')[. != ''] ! xs:integer(.), $listed, $extended))}"/>
  }</properties>
};

(: ECMAScript's properties of strings (ECMA-262, table "Binary Unicode properties of strings") but
   RGI_Emoji, the union of the others: each with its single code points as bounds and its sequences
   of code points, sorted by their code points, from emoji-sequences.txt and emoji-zwj-sequences.txt. :)
declare function local:string-properties() as element(string-properties) {
  let $records := (local:records(string($sequences)), local:records(string($zwj)))
  return <string-properties>{
    for $name in ('Basic_Emoji', 'Emoji_Keycap_Sequence', 'RGI_Emoji_Modifier_Sequence', 'RGI_Emoji_Flag_Sequence',
                  'RGI_Emoji_Tag_Sequence', 'RGI_Emoji_ZWJ_Sequence')
    let $own := $records[?2 = $name]
    return <strings name="{$name}" bounds="{local:odd-bounds($own[not(contains(?1, ' '))] ! local:range-bounds(?1))}">{
      for $entry in $own[contains(?1, ' ')]
      let $points := local:points($entry?1)
      order by string-join($points ! format-integer(., '0000000'), ' ')
      return <sequence points="{$points}"/>
    }</strings>
  }</string-properties>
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
  <source file="PropList.txt" sha256="130dcddcaadaf071008bdfce1e7743e04fdfbc910886f017d9f9ac931d8c64dd"/>
  <source file="emoji-data.txt" sha256="2cb2bb9455cda83e8481541ecf5b6dfda66a3bb89efa3fa7c5297eccf607b72b"/>
  <source file="emoji-sequences.txt" sha256="12cc8267dc33cbd11ed32bcf6fc5dc2ad9c7a77bae1bdfba2f41b1b9b3ead8dd"/>
  <source file="emoji-zwj-sequences.txt" sha256="5b25441daed2322b068c5e70cda522946a4f0274df864445a1965a92e5fc5cad"/>
  <source file="DerivedBinaryProperties.txt" sha256="13dd09d35a9377e33eb388a01e6581d4bfec6b2685316078c341982fa444071a"/>
  <source file="DerivedGeneralCategory.txt" sha256="d62e5bab70ca74f099343f71224fa051cb1fdd61a1ab45c0488c44cfc0b6102e"/>
  <source file="Scripts.txt" sha256="9f5e50d3abaee7d6ce09480f325c706f485ae3240912527e651954d2d6b035bf"/>
  <source file="ScriptExtensions.txt" sha256="ec2107e58825a1586acee8e0911ce18260394ac8b87e535ca325f1ccbeb06bc6"/>
  <source file="PropertyAliases.txt" sha256="4441f573caf952ffece1d7c892e7715bd7136dfc26f96eb6f268bf1e474715fb"/>
  <source file="PropertyValueAliases.txt" sha256="64e9a5f76f7a1e8b5a47d6a1f9a26522a251208f5276bdfa1559dac7cf2e827a"/>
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
  {local:properties()}
  {local:string-properties()}
  <compositions>{
    for $point in $points
    let $mapping := $mappings($point)
    where not($mapping?compatibility) and count($mapping?targets) = 2 and not($point = $excluded)
    order by $mapping?targets[2], $mapping?targets[1]
    return <compose first="{$mapping?targets[1]}" second="{$mapping?targets[2]}" composite="{$point}"/>
  }</compositions>
</unicode>
