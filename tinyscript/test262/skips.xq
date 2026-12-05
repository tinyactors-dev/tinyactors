(: test262/skips.xml as the tab-separated lines run-one.sh reads:
   kind <TAB> name <TAB> reason <TAB> explanation
   where reason is out-of-scope:<what selects it>, planned:<packet> or
   stage-3:<feature>. :)
declare option output:method "text";
string-join(
  for $skip in /skips/skip
  let $selector := ($skip/@feature, $skip/@flag, $skip/@include, $skip/@path)
  let $reason := switch (string($skip/@reason))
    case 'planned' return 'planned:' || $skip/@packet
    case 'stage-3' return 'stage-3:' || $skip/@feature
    default return $skip/@reason || ':' || $selector
  return string-join((local-name($selector), string($selector), $reason,
    normalize-space(translate($skip, '&#9;', ' '))), '&#9;') || '&#10;'
)
