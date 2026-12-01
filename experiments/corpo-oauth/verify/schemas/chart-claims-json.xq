(: The claims a verifier chart checks, by state: each state's specification-links aside. :)
declare namespace s="http://www.w3.org/2005/07/scxml";
declare namespace h="http://www.w3.org/1999/xhtml";
map{
 'name':string(/s:scxml/@name),
 'states':array{for $state in //(s:state|s:final|s:parallel)[h:aside[@class='specification-links']]
   return map{'id':string($state/@id),
     'claims':array{distinct-values($state/h:aside[@class='specification-links']//h:a[@rel='specification']/substring-after(@href,'#'))},
     'note':normalize-space(string-join($state/h:aside[@class='specification-links']/h:p[@class='observability'],' '))}}
}
