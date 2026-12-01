declare variable $file external;
let $parse := invisible-xml(unparsed-text('specs/lines.ixml'))
return $parse(unparsed-text($file))
