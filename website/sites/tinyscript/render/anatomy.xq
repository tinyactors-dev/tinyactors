(: The anatomy of a tinyscript image (data/anatomy.xml, a <layout> of the
   kit's layout.xsd), read from the C that writes it: tinyscript's
   src/emit.c at the pinned commit ($source, its path; $pin, the commit).
   image.xqm finds the regions and holds what each one is. :)
import module namespace img = "https://tinyscript.tinyactors.dev/ns/image-regions" at "render/image.xqm";
declare namespace ts = "urn:sxml:tree-sitter";
declare default element namespace "https://www.tinyactors.dev/ns/layout";
declare option output:indent "yes";

declare variable $source external;
declare variable $pin external;

let $regions := img:regions(ts:parse(unparsed-text($source), 'c', map { 'highlights': false(), 'positions': true() }))
let $missing := img:missing($regions)
return
  if (exists($missing)) then error((), 'render/anatomy.xq: no text for ' || string-join($missing, ', ') || ' in src/emit.c')
  else
    <layout>
      <about>The regions of a tinyscript image, in the order src/emit.c writes them at tinyscript commit {substring($pin, 1, 8)}, read from its C with tree-sitter</about>
      <kind id="always" tone="hot">In every image</kind>
      <kind id="when-used" tone="warm">When the program uses it</kind>
      <kind id="debug" tone="cold">In debug images only</kind>
      {
        for $r in $regions
        return <region kind="{$r?kind}" name="{$r?name}" detail="{$r?detail}">{
          if (exists($r?when)) then attribute when { $r?when } else (),
          $img:holds($r?name)
        }</region>
      }
    </layout>
