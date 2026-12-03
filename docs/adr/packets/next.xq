xquery version "4.0";

(:~ The packets that can start now (not started, every packet they wait
    for done, no open question blocking them), each with its title and
    the projects whose tests its commit runs; then the packets in
    progress. :)
import module namespace packets = "https://tinyactors.dev/ns/adr-packets" at "docs/adr/packets/packets.xqm";
declare option output:method "text";

let $ready := packets:ready(.)
let $doing := //packet[@status = 'doing']
return string-join((
  if (empty($ready)) then 'No packet can start now.&#10;'
  else packets:columns((
    ['ready', 'phase', 'commit', 'reruns', 'title'],
    $ready ! [string(@id), string(../@id), string(@commit), normalize-space(reruns), normalize-space(title)]
  )),
  if (empty($doing)) then ()
  else packets:columns((
    ['in progress', 'phase', 'commit', 'title'],
    $doing ! [string(@id), string(../@id), string(@commit), normalize-space(title)]
  ))
), '&#10;')
