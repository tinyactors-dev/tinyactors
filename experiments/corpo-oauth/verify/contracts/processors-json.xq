(: verify/contracts/processors.xml as JSON: each processor with its messages' JSON Schemas. :)
declare namespace c="urn:corpo:contracts";
declare namespace j="http://www.w3.org/2005/xpath-functions";
map{
 'processors':array{for $p in /c:contracts/c:processor return map{'name':string($p/@name),'uri':string($p/@uri),'kind':string($p/@kind)}},
 'messages':array{for $m in /c:contracts/c:message return map{'id':string($m/@xml:id),'processor':string($m/@processor),'event':string($m/@event),'direction':string($m/@direction),'schema':parse-json(xml-to-json($m/j:map))}}
}
