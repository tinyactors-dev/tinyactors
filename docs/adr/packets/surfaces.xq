xquery version "4.0";

(:~ Every surface the ADR changes, by product ($product, when given,
    is part of the names to keep, in any case): whether the change is
    breaking, the packets that change it (with their status), and the
    item it is. :)
import module namespace packets = "https://tinyactors.dev/ns/adr-packets" at "docs/adr/packets/packets.xqm";
declare option output:method "text";
declare variable $product external := '';

string-join(
  for $group in //product[contains(lower-case(@name), lower-case($product))]
  return '## ' || $group/@name || '&#10;&#10;' || packets:columns((
    ['surface', 'breaking', 'packets', 'item'],
    for $surface in $group/surface
    let $by := //packet[packets:ids(@surfaces) = string($surface/@id)]
    return [
      string($surface/@id),
      string($surface/@breaking),
      string-join($by ! (@id || ' (' || @status || ')'), ', '),
      packets:markdown($surface/item)
    ]
  ))
, '&#10;')
