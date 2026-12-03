xquery version "4.0";

(:~ Sets packet $id's status to $status (todo, doing or done) and, for
    done, its `landed` to $landed, a commit; any other status removes
    `landed`. An updating query: sxml writes the file as it leaves it. :)
declare option output:omit-xml-declaration "no";
declare variable $id external;
declare variable $status external;
declare variable $landed external := '';

let $packet := //packet[@id = $id]
return
  if (empty($packet)) then error(xs:QName('set-status'), 'No packet has the id ' || $id || '.')
  else if (not($status = ('todo', 'doing', 'done'))) then error(xs:QName('set-status'), 'A status is todo, doing or done, not ' || $status || '.')
  else if ($status = 'done' and $landed = '') then error(xs:QName('set-status'), 'A done packet names the commit it landed in.')
  else (
    replace value of node $packet/@status with $status,
    if ($status = 'done') then
      if ($packet/@landed) then replace value of node $packet/@landed with $landed
      else insert node attribute landed { $landed } into $packet
    else delete node $packet/@landed
  )
