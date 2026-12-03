xquery version "4.0";

(:~ One element of a packets file in full, as Markdown: a packet (its
    surfaces, now, then, steps, checks), a surface, a question, a
    candidate or a phase. $id names it. :)
import module namespace packets = "https://tinyactors.dev/ns/adr-packets" at "docs/adr/packets/packets.xqm";
declare option output:method "text";
declare variable $id external;

declare function local:list($items as element()*) as xs:string* {
  $items ! ('- ' || (if (@kind) then '*' || @kind || ':* ' else '') || packets:markdown(.))
};

declare function local:packet($packet as element(packet)) as xs:string* {
  '# ' || $packet/@id || ': ' || normalize-space($packet/title),
  '',
  '- **Status:** ' || $packet/@status || (if ($packet/@landed) then ', landed in ' || $packet/@landed else ''),
  '- **Phase:** ' || $packet/../@title,
  '- **Component:** ' || $packet/@component || '; **commit:** `' || $packet/@commit || '`',
  '- **Decisions:** ' || $packet/@decisions,
  '- **After:** ' || (string($packet/@after)[.], 'nothing')[1],
  '- **Reruns:** ' || normalize-space($packet/reruns),
  '',
  '## Surfaces',
  '',
  for $surface in packets:ids($packet/@surfaces) ! packets:element(root($packet), .)
  return '- **' || $surface/@id || '** (breaking: ' || $surface/@breaking || '): ' || packets:markdown($surface/item),
  '', '## Now', '', packets:markdown($packet/now),
  '', '## Then', '', packets:markdown($packet/then),
  '', '## Work', '', local:list($packet/work/step),
  '', '## Done when', '', local:list($packet/done-when/check),
  if ($packet/unverified) then ('', '## Unverified', '', packets:markdown($packet/unverified)) else ()
};

let $element := packets:element(., $id)
return if (empty($element)) then error(xs:QName('packets:unknown'), 'No element has the id ' || $id || '.')
else string-join(
  typeswitch ($element)
    case element(packet) return local:packet($element)
    case element(surface) return (
      '# ' || $element/@id || ' (' || $element/../@name || ', breaking: ' || $element/@breaking || ')', '',
      packets:markdown($element/item), '', packets:markdown($element/change))
    case element(question) return (
      '# ' || $element/@id || ' (' || $element/@status || '; blocks ' || $element/@blocks || ')', '',
      packets:markdown($element/ask), '',
      $element/option ! (@n || '. ' || packets:markdown(.) || (if (@recommended = 'yes') then ' (recommended)' else '')))
    case element(candidate) return (
      '# ' || $element/@id || ': ' || normalize-space($element/title), '',
      '- **Opportunity:** ' || $element/@opportunity,
      '- **Needs:** ' || (string($element/@needs)[.], 'nothing')[1], '',
      '**Serves:** ' || packets:markdown($element/serves), '',
      '**What:** ' || packets:markdown($element/what), '',
      '**Costs:** ' || packets:markdown($element/costs),
      if ($element/unverified) then ('', '**Unverified:** ' || packets:markdown($element/unverified)) else ())
    case element(phase) return (
      '# ' || $element/@title, '', packets:markdown($element/goal), '',
      $element/packet ! ('- ' || @id || ' (' || @status || '): ' || normalize-space(title)), '',
      '**Gate:** ' || packets:markdown($element/gate))
    default return ('# ' || $id, '', packets:markdown($element))
, '&#10;') || '&#10;'
