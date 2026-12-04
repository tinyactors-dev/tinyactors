declare namespace output = "http://www.w3.org/2010/xslt-xquery-serialization";
declare option output:indent "yes";
declare variable $derived external;
declare variable $characters external;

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

let $lines := tokenize(unparsed-text(string($derived)), '\r?\n')
let $records := tokenize(unparsed-text(string($characters)), '\r?\n')
return <unicode version="17.0.0" license="Unicode-3.0">
  <source file="DerivedCoreProperties.txt" sha256="24c7fed1195c482faaefd5c1e7eb821c5ee1fb6de07ecdbaa64b56a99da22c08"/>
  <source file="UnicodeData.txt" sha256="2e1efc1dcb59c575eedf5ccae60f95229f706ee6d031835247d843c11d96470c"/>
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
</unicode>
