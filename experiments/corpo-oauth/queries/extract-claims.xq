declare namespace h="http://www.w3.org/1999/xhtml";
declare namespace s="urn:corpo:specs";
declare namespace c="urn:corpo:claims";
<c:claims version="1" status-rule="strict-evidence">{
 for $spec in collection()/s:spec
 for $block in $spec/s:block
 let $text := string($block/h:blockquote)
 where string-length($block/@inherited-normative) gt 0 or matches($text,'(^|[^A-Za-z])(MUST|REQUIRED|SHALL|SHOULD|RECOMMENDED|MAY|OPTIONAL)([^A-Za-z]|$)')
 return <c:claim xml:id="{string($block/@xml:id)}" spec="{string($spec/@xml:id)}" block="{string($block/@xml:id)}" status="grey" review="unreviewed" applicability="unclassified" unit="normative-paragraph" heading="{string($block/@heading)}" source="{string($spec/@source)}" source-fragment="{string($block/@source-fragment)}">
  <c:source href="../specs/xml/{string($spec/@xml:id)}.xml#{string($block/@xml:id)}" sha256="{string($spec/@sha256)}" path="{string($block/@source-path)}"/>
  <c:context>{string($block/@inherited-normative)}</c:context>{$block/h:blockquote}
 </c:claim>
}</c:claims>
