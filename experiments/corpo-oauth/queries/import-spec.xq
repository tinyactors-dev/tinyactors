declare namespace h="http://www.w3.org/1999/xhtml";
declare namespace s="urn:corpo:specs";
declare variable $file external;
declare variable $format external;
declare variable $id external;
declare variable $title external;
declare variable $url external;
declare variable $sha external;

declare function local:inline($nodes, $url) {
 for $node in $nodes return typeswitch($node)
 case text() return $node
 case element() return
  if (local-name($node) = ('xref','eref')) then <h:a href="{if (local-name($node)='xref') then concat($url,'#',$node/@target) else string($node/@target)}">{if (normalize-space(string($node))) then string($node) else concat('[',string($node/@target),']')}</h:a>
  else if (local-name($node)='a') then <h:a href="{if ($node/@href) then resolve-uri(string($node/@href),$url) else $url}">{local:inline($node/node(),$url)}</h:a>
  else if (local-name($node)=('tt','code')) then <h:code>{local:inline($node/node(),$url)}</h:code>
  else local:inline($node/node(),$url)
 default return ()
};

let $source := if ($format = "html") then parse-html(unparsed-text($file)) else if ($format = "rfcxml") then doc($file) else ()
let $blocks := if ($format = "text") then tokenize(unparsed-text($file), '\r?\n[ \t]*\r?\n') ! <p>{.}</p>
  else if ($format = "rfcxml") then $source//*[local-name() = "t" or (local-name() = "li" and not(.//*[local-name() = "t"]))]
  else ($source//*[local-name() = "main"],$source//*[local-name() = "body"])[1]//*[local-name() = "p" or (local-name() = "dd" and not(.//*[local-name() = ("p","dd")])) or (local-name() = "li" and not(.//*[local-name() = ("p","li")]))]
return <s:spec xml:id="{$id}" title="{$title}" source="{$url}" sha256="{$sha}" format="{$format}">{
 for $block at $i in $blocks
 let $text := normalize-space(string-join($block//text(), ''))
 where string-length($text) gt 0
 let $section := ($block/ancestor::*[local-name()="section"])[last()]
 let $heading := if ($format="rfcxml") then string(($section/*[local-name()="name"],$section/@title)[1]) else string(($block/preceding::*[matches(local-name(),'^h[1-6]$')])[last()])
 let $list := ($block/ancestor::*[local-name()=('ul','ol','list')])[last()]
 let $listhead := ($list/preceding-sibling::*[1])[1]
 let $inherited := if ($listhead and matches(normalize-space(string($listhead)), '(MUST|SHALL|SHOULD|REQUIRED)') and ends-with(normalize-space(string($listhead)),':')) then normalize-space(string($listhead)) else ''
 let $anchor := string(($block/@pn,$block/@anchor,$block/@id,$section/@anchor,($block/preceding::*[@id][matches(local-name(),'^h[1-6]$')])[last()]/@id)[1])
 return <s:block xml:id="{$id}-b{format-integer($i,'0000')}" source-fragment="{$anchor}" source-path="{if ($format='text') then concat('paragraph[',$i,']') else path($block)}" heading="{normalize-space($heading)}" inherited-normative="{$inherited}"><h:blockquote>{local:inline($block/node(),$url)}</h:blockquote><s:original>{$block}</s:original></s:block>
}</s:spec>
