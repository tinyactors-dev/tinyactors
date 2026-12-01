declare namespace t="urn:corpo:tests";
declare namespace h="http://www.w3.org/1999/xhtml";
array {for $case in /t:interaction-suite/t:scenario return map {
 "id":string($case/@xml:id),
 "claims":array{$case//h:a[@rel='specification']/@href/string()},
 "steps":array{for $step in $case/t:step return map {
  "name":string($step/@name),"operation":string($step/@operation),
  "params":array{for $p in $step/t:param return map {"name":string($p/@name),"value":string($p/@value),"ref":string($p/@ref),"omit":string($p/@omit),"type":string($p/@type)}},
  "assertions":array{for $a in $step/t:assert return map {"path":string($a/@path),"equals":string($a/@equals),"ref":string($a/@ref),"type":string($a/@type)}}
 }}
}}
