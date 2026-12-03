xquery version "4.0";

(:~ Every packet's status by phase: its component, its commit, what it
    waits for and the commit it landed in; "ready" marks one that can
    start now. Then the count of each status. :)
import module namespace packets = "https://tinyactors.dev/ns/adr-packets" at "docs/adr/packets/packets.xqm";
declare option output:method "text";

let $ready := packets:ready(.)/@id ! string()
let $all := //packet
return string-join((
  //phase ! (
    '## ' || @title || '&#10;&#10;' ||
    packets:columns((
      ['packet', 'status', 'component', 'commit', 'after', 'landed'],
      for $packet in packet
      return [
        string($packet/@id),
        string($packet/@status) || (if ($packet/@id = $ready) then ' (ready)' else ''),
        string($packet/@component),
        string($packet/@commit),
        string($packet/@after),
        string($packet/@landed)
      ]
    ))
  ),
  string-join(
    for $status in ('todo', 'doing', 'done')
    return count($all[@status = $status]) || ' ' || $status
  , ', ') || ' of ' || count($all) || ' packets; ' || count($ready) || ' ready.&#10;'
), '&#10;')
