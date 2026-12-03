xquery version "4.0";

(:~ The questions for the maintainer: open ones in full with their
    options, the recommended one marked; decided ones by id. :)
import module namespace packets = "https://tinyactors.dev/ns/adr-packets" at "docs/adr/packets/packets.xqm";
declare option output:method "text";

let $open := //question[@status = 'open']
let $decided := //question[@status = 'decided']
return string-join((
  if (empty($open)) then 'No open question.'
  else $open ! (
    '## ' || @id || ' (blocks ' || @blocks || ')', '', packets:markdown(ask), '',
    option ! (@n || '. ' || (if (@recommended = 'yes') then '**(recommended)** ' else '') || packets:markdown(.)), ''),
  if (empty($decided)) then () else 'Decided: ' || string-join($decided/@id, ', ') || '.'
), '&#10;') || '&#10;'
