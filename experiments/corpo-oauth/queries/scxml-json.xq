declare namespace m="urn:corpo:model";
declare variable $root external;
declare function local:node($n) {
 map {"tag":local-name($n),"ns":namespace-uri($n),"attrs":map:merge(for $a in $n/@* return map{local-name($a):string($a)}),"text":string-join($n/text(),''),"children":array{for $c in $n/* return local:node($c)}}
};
array{for $chart in /*/m:chart return local:node(doc(concat($root,'/charts/',$chart/@file))/*)}
