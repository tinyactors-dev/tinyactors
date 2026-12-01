declare namespace c="urn:corpo:contracts";
declare namespace j="http://www.w3.org/2005/xpath-functions";
map:merge((parse-json(xml-to-json(/c:contracts/c:metadata/j:map)),map{'$defs':parse-json(xml-to-json(/c:contracts/c:definitions/j:map)),'oneOf':array{for $m in /c:contracts/c:message/j:map return parse-json(xml-to-json($m))}}))
