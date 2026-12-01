declare namespace k="urn:corpo:compatibility";
declare namespace h="http://www.w3.org/1999/xhtml";
array {for $peer in /*/k:peer return map {
 "id":string($peer/@xml:id),"role":string($peer/@role),"selector":string($peer/@selector),"phase":string($peer/@phase),"enabled":$peer/@enabled='true',"behavior":string($peer/@behavior),"remove":string($peer/@remove),"expires":string($peer/@expires),"actor":string($peer/@actor),"classification":string($peer/@classification),"reason":normalize-space(string($peer/h:p))
}}
