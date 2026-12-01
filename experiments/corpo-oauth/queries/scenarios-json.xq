declare namespace t="urn:corpo:tests";
declare namespace h="http://www.w3.org/1999/xhtml";
array {for $case in /*/t:scenario return map {
 "id":string($case/@xml:id), "fixture":string($case/@fixture),
 "profile":string(($case/@profile,$case/../@profile)[1]),
 "claims":array{$case//h:a[@rel='specification']/@href/string()},
 "steps":array{for $step in $case/t:step return map {
  "id":string($step/@name),"operation":string($step/@operation),
  "params":array{for $p in $step/t:param return map {"name":string($p/@name),"value":string($p/@value),"ref":string($p/@ref),"omit":string($p/@omit),"type":string($p/@type),"transform":string($p/@transform)}},
  "assertions":array{for $a in $step/t:assert return map {"path":string($a/@path),"equals":string($a/@equals),"type":string($a/@type)}}
 }}
}}
