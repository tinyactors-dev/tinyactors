xquery version "4.0";

(:~ What refers to $id: the packets that wait for it, change it or are
    blocked by it, the candidates that need it, the prose that cites it;
    and, for a packet, what it waits for and changes. :)
import module namespace packets = "https://tinyactors.dev/ns/adr-packets" at "docs/adr/packets/packets.xqm";
declare option output:method "text";
declare variable $id external;

let $element := packets:element(., $id)
let $line := function($label as xs:string, $elements as element()*) as xs:string? {
  if (empty($elements)) then ()
  else $label || ': ' || string-join($elements ! (@id || (if (@status) then ' (' || @status || ')' else '')), ', ')
}
return if (empty($element)) then error(xs:QName('packets:unknown'), 'No element has the id ' || $id || '.')
else string-join((
  $id || ' is a ' || local-name($element) || '.',
  if ($element/self::packet) then (
    $line('waits for', packets:ids($element/@after) ! packets:element(root($element), .)),
    $line('changes', packets:ids($element/@surfaces) ! packets:element(root($element), .))
  ) else (),
  $line('waited for by', //packet[packets:ids(@after) = $id]),
  $line('changed by', //packet[packets:ids(@surfaces) = $id]),
  $line('blocked by', //question[packets:ids(@blocks) = $id]),
  $line('needed by', //candidate[packets:ids(@needs) = $id]),
  $line('cited in', //ref[@to = $id]/ancestor::*[@id][1])
), '&#10;') || '&#10;'
