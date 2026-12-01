declare namespace c="urn:corpo:contracts";
declare namespace h="http://www.w3.org/1999/xhtml";
declare namespace j="http://www.w3.org/2005/xpath-functions";
declare variable $file external;
let $d:=parse-json(unparsed-text($file))
return <c:contracts version="3" xml:id="contracts">
<h:section><h:h1>Provider effect contracts</h:h1><h:p>Canonical XML; generated JSON Schema is a transport projection. Primitive I/O performs effects; SCXML owns authorization, rotation cadence and retention decisions.</h:p></h:section>
<c:metadata>{json-to-xml(serialize(map:remove(map:remove($d,'oneOf'),'$defs'),map{'method':'json'}))/*}</c:metadata>
<c:definitions xml:id="data-types">{json-to-xml(serialize($d?('$defs'),map{'method':'json'}))/*}</c:definitions>
{for $message at $n in $d?oneOf?* let $type:=$message?properties?type?const let $event:=$message?properties?event?const return <c:message xml:id="{replace(substring-after($type,'urn:corpo:')||'-'||$event,'[^A-Za-z0-9_-]','-')}" processor="{$type}" event="{$event}">{json-to-xml(serialize($message,map{'method':'json'}))/*}</c:message>}
</c:contracts>
