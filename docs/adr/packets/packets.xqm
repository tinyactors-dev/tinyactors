xquery version "4.0";

(:~ What the queries over an ADR's work packets share: the packets ready
    to start, prose as Markdown, and text laid out in columns. A packets
    file is docs/adr/NNNN-packets.xml, checked by packets.xsd and
    packets.sch in this directory. :)
module namespace packets = "https://tinyactors.dev/ns/adr-packets";

(:~ The ids `list` names, a space-separated attribute. :)
declare function packets:ids($list as attribute()?) as xs:string* {
  tokenize(string($list))
};

(:~ The packet, surface, question, candidate, phase or rule with id `id`. :)
declare function packets:element($root as node(), $id as xs:string) as element()? {
  ($root//*[@id = $id])[1]
};

(:~ Whether every packet `packet` waits for (`after`) is done. :)
declare function packets:unblocked($packet as element(packet)) as xs:boolean {
  every $id in packets:ids($packet/@after)
  satisfies string(packets:element(root($packet), $id)/@status) = 'done'
};

(:~ The packets that can start now: not started, everything they wait
    for done, and no open question blocking them. :)
declare function packets:ready($root as node()) as element(packet)* {
  $root//packet[@status = 'todo'][packets:unblocked(.)]
    [not(some $q in $root//question[@status = 'open'] satisfies packets:ids($q/@blocks) = string(@id))]
};

(:~ Prose as Markdown: code and paths in backticks, a reference as its
    text, or its target's id when it has none. :)
declare function packets:markdown($nodes as node()*) as xs:string {
  normalize-space(string-join(
    for $node in $nodes/node()
    return typeswitch ($node)
      case element(code) | element(path) return '`' || string($node) || '`'
      case element(ref) return (string($node)[.], string($node/@to))[1]
      case element() return packets:markdown($node)
      default return string($node)
  ))
};

(:~ Rows of strings as text columns, each as wide as its widest cell,
    the first row a header underlined with dashes. :)
declare function packets:columns($rows as array(xs:string*)*) as xs:string {
  let $count := max(for $row in $rows return array:size($row))
  let $widths := for $column in 1 to $count
                 return max((0, for $row in $rows
                                where array:size($row) ge $column
                                return string-length($row($column))))
  let $line := function($cells as xs:string*) as xs:string {
    replace(string-join(
      for $cell at $column in $cells
      return $cell || string-join((1 to $widths[$column] - string-length($cell)) ! ' ')
    , '  '), '\s+$', '')
  }
  return string-join((
    $line(array:flatten($rows[1])),
    $line($widths ! string-join((1 to .) ! '-')),
    for $row in tail($rows) return $line(array:flatten($row))
  ), '&#10;') || '&#10;'
};
