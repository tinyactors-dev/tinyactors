declare namespace t="urn:corpo:tests";
declare namespace h="http://www.w3.org/1999/xhtml";
array{for $case in /t:feature-suite/t:scenario return map{'id':string($case/@xml:id),'checks':array{$case/t:check/@name/string()},'claims':array{$case//h:a[@rel='specification']/@href/string()}}}
