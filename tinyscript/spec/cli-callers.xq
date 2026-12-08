(: Writes spec/cli-callers.xml: every file that still calls the tinyscript tool with a command or
   flag spec/cli.xml hides, how often, and what replaces it, so the callers can move at once.

     sxml xquery --output=spec/cli-callers.xml --force spec/cli-callers.xq

   Run it from tinyscript/ after moving callers; files are named from tinyscript/. A case file of
   tests/cases/ is read as cases (each command's first argument); every other file is searched
   as text, a script with the call it makes, prose with the spelling the reader would type. :)

declare namespace c = "https://www.tinyactors.dev/ns/tinyscript/cases";
declare namespace output = "http://www.w3.org/2010/xslt-xquery-serialization";
declare option output:indent "yes";

declare variable $replacements := map {
  'run': 'tinyscript FILE',
  'compile': 'tinyscript build',
  'disassemble': 'tinyscript inspect',
  '--entrypoint': 'the entry file as FILE',
  '--link': 'build --runtime PATH'
};

(: Scripts: the file, the legacy command or flag, and the text of each call that uses it. :)
declare variable $scripts := (
  ['test262/run-one.sh', 'run', '"\$TINYSCRIPT" run '],
  ['wpt/run.sh', 'run', '"\$TINYSCRIPT" run '],
  ['typescript-suite/run.mjs', 'run', '\["run", '],
  ['tests/wasm-host/test.mjs', 'compile', '\[''compile'', '],
  ['tests/wasm-host/test.mjs', 'run', '\[''run'', '],
  ['tests/wasm-host/test.mjs', '--link', '\[''--link'', '],
  ['tests/wasm-host/t262.mjs', 'compile', '\[''compile'', '],
  ['mise/lib/tinyscript/cases.rb', 'run', '\[''run'', '],
  ['mise/lib/tinyscript/cases.rb', 'disassemble', '\[''disassemble'', '],
  ['mise/lib/tinyscript/images.rb', 'compile', '''compile'', ''-g'''],
  ['mise/lib/tinyscript/refusals.rb', 'compile', 'cli\.to_s, ''compile'''],
  ['mise/tasks/real-code', 'compile', '\[cli, ''compile'''],
  ['mise/tasks/release', 'run', '%w\[run '],
  ['mise/tasks/release', 'compile', '%w\[compile '],
  ['mise/tasks/release', 'disassemble', '%w\[disassemble '],
  ['../website/sites/tinyscript/mise/site.rb', 'compile', '''compile'', ''-g''']
);

(: Prose and the commands it shows: documentation, comments, help texts, web pages. :)
declare variable $prose := (
  'README.md', 'bench/RESULTS.md', 'docs/compiler.md', 'docs/ir.md', 'docs/library-ahead.md',
  'docs/typescript.md', 'docs/wasm-host.md', 'spec/tinyscript.xml', 'test262/host-262.js',
  'mise/tasks/images', 'mise/tasks/wasm-host/t262', 'mise/tasks/wasm-host/test',
  'tests/wasm-host/bench.mjs', 'tests/wasm-host/host.mjs', 'tests/wasm-host/run.mjs',
  'tests/wasm-host/t262-divergences.txt', 'tests/wasm-host/test.mjs', 'tests/wasm-host/wasmtime-run.py',
  'tools/wasm-runtime/runtime.c',
  '../website/sites/tinyscript/content/news/aot-wasm-register-bytecode-temporal.xml',
  '../website/sites/tinyscript/content/pages/docs-anatomy.xml',
  '../website/sites/tinyscript/content/pages/home.xml',
  '../website/sites/tinyscript/content/pages/why.xml',
  '../website/sites/tinyscript/data/wasm-host.xml',
  '../website/sites/tinyscript/data/wip.xml',
  '../website/sites/tinyscript/examples/anatomy/page.mjs',
  '../website/sites/tinyscript/examples/playground/page.mjs',
  '../website/sites/tinyscript/render/site.xsl'
);

declare function local:text($file as xs:string) as xs:string {
  unparsed-text($file)
};

declare function local:count($text as xs:string, $pattern as xs:string) as xs:integer {
  count(analyze-string($text, $pattern)/*:match)
};

declare function local:use($legacy as xs:string, $count as xs:integer, $how as xs:string) as element(use)? {
  if ($count gt 0)
  then <use legacy="{$legacy}" modern="{$replacements($legacy)}" count="{$count}">{$how}</use>
  else ()
};

declare function local:caller($file as xs:string, $uses as element(use)*) as map(*)* {
  $uses ! map { 'file': $file, 'use': . }
};

let $found := (
  (: tests/cases/cli.xml calls the hidden commands to test that they stay; it is not a caller to move. :)
  for $uri in sort(uri-collection('tests/cases/?select=*.xml'))[not(ends-with(., '/cli.xml'))]
  let $commands := doc($uri)//c:command
  let $first := $commands ! (if (@args) then tokenize(normalize-space(@args), ' ')[1] else string(c:arg[1]))
  return local:caller('tests/cases/' || tokenize($uri, '/')[last()], (
    for $legacy in ('run', 'compile', 'disassemble')
    return local:use($legacy, count($first[. = $legacy]), 'command cases'),
    local:use('--entrypoint', count($commands[contains(string-join((@args, c:arg), ' '), '--entrypoint')]), 'command cases'),
    local:use('--link', count($commands[contains(string-join((@args, c:arg), ' '), '--link')]), 'command cases'))),

  for $script in $scripts
  return local:caller($script(1), local:use($script(2), local:count(local:text($script(1)), $script(3)), 'calls the tool')),

  for $file in $prose
  let $text := local:text($file)
  return local:caller($file, (
    for $legacy in ('run', 'compile', 'disassemble')
    return local:use($legacy, local:count($text, 'tinyscript ' || $legacy || '([^a-z\-]|$)'), 'shows the command'),
    local:use('--entrypoint', local:count($text, '--entrypoint'), 'shows the command'),
    local:use('--link', local:count($text, '--link'), 'shows the command')))
)
return <callers>{
  for $use in $found
  group by $file := $use?file
  return <caller file="{$file}">{$use?use}</caller>
}</callers>
