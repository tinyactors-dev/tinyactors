declare namespace output = "http://www.w3.org/2010/xslt-xquery-serialization";
declare option output:indent "yes";
declare variable $data external;

declare function local:entries($group as map(*), $parent as xs:string) as element(item)* {
  for $name in sort(map:keys($group)[. ne '__compat'])
  let $path := if ($parent eq '') then $name else $parent || '.' || $name
  let $node := $group($name)
  let $meta := $node?__compat
  return (
    if (exists($meta)) then
      element item {
        attribute path { $path },
        attribute standard { $meta?status?standard_track },
        if ($meta?status?deprecated) then attribute deprecated { 'true' } else (),
        if ($meta?status?experimental) then attribute experimental { 'true' } else (),
        if ($meta?mdn_url) then attribute mdn { $meta?mdn_url } else (),
        if (exists($meta?spec_url)) then attribute spec { array:flatten($meta?spec_url) } else ()
      }
    else (),
    local:entries($node, $path)
  )
};

(: The web-platform interfaces and globals d-web-platform makes built-ins (d-web-members), from BCD's api key. :)
declare variable $web := ('AbortController', 'AbortSignal', 'DOMException', 'Event', 'EventTarget', 'Headers', 'MessageChannel', 'MessageEvent', 'MessagePort', 'Performance', 'Request', 'Response', 'TextDecoder',
  'TextEncoder', 'URL', 'URLSearchParams', 'atob', 'btoa', 'clearTimeout', 'setTimeout', 'structuredClone');

let $document := json-doc(string($data))
return <inventory package="@mdn/browser-compat-data" version="{$document?__meta?version}" license="CC0-1.0">{
  for $area in sort(map:keys($document?javascript))
  return <area name="{$area}">{ local:entries($document?javascript($area), '') }</area>,
  <area name="web">{ local:entries(map:merge(for $name in $web return map:entry($name, $document?api($name))), '') }</area>
}</inventory>
