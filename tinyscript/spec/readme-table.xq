(: README.md's Plan table, from the plan: mise run land and mise run spec:update
   write it into README.md (mise/lib/tinyscript/spec.rb), and validate.xq refuses
   a README whose table differs from the plan.
   sxml xquery --method=text --context-item=spec/tinyscript.xml spec/readme-table.xq :)
string-join(('| Packet | Status | What |', '|---|---|---|',
  for $p in /tinyscript/plan//packet return '| ' || $p/@id || ' | ' || $p/@status || (if ($p/@landed) then ' (' || $p/@landed || ')' else '') || ' | ' || $p/title || ' |'), '&#10;')
