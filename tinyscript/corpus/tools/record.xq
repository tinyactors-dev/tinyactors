(: A transcript from its draft and the recorder's recording.

   sxml xquery --allow-file-access --param=draft=DRAFT.xml \
     --param=recording=RECORDING.json --param=output=TRANSCRIPT.xml \
     corpus/tools/record.xq

   The draft (corpus/tools/draft.xq) gives the description, the program and
   the clock; the recording (corpus/tools/record-quickjs.c) gives the steps,
   each request with the arguments the program passed and the draft's reply,
   the output, the result and the exit. The transcript is validated against
   spec/transcript.xsd before it is written. :)

import schema default element namespace "urn:tinyscript:transcript" at "spec/transcript.xsd";

declare namespace file = "http://expath.org/ns/file";

declare variable $draft external;
declare variable $recording external;
declare variable $output external;

declare variable $old := doc($draft)/transcript;
declare variable $run := json-doc($recording);

declare function local:value($tagged as map(*)) as element() {
  let $kind := map:keys($tagged)[1]
  let $content := $tagged($kind)
  return switch ($kind)
    case 'map' return element map {
      $content?* ! element entry {attribute key {?1}, local:value(?2)}}
    case 'array' return element array {$content?* ! local:value(.)}
    case 'string' return element string {$content}
    case 'number' return element number {string(xs:double($content))}
    case 'bigint' return element bigint {$content}
    case 'boolean' return element boolean {string($content)}
    case 'null' return element null {}
    case 'undefined' return element undefined {}
    case 'bytes' return element bytes {upper-case($content)}
    default return error(xs:QName('local:value'), 'not a value: ' || $kind)
};

declare function local:step($step as map(*)) as element() {
  if (map:contains($step, 'advance')) then element advance {attribute ms {string(xs:double($step?advance))}}
  else element request {
    attribute method {$step?request},
    $step?arguments?* ! local:value(.),
    element {if ($step?throws) then 'throw' else 'return'} {local:value($step?reply)}
  }
};

let $transcript := validate strict { document {
  element transcript {
    $old/@name,
    $old/description,
    $old/program,
    $old/clock,
    $run?steps?* ! local:step(.),
    if ($run?stdout ne '') then element stdout {$run?stdout} else (),
    if (map:contains($run, 'result')) then element result {local:value($run?result)} else (),
    if ($run?exit ne 0) then element exit {$run?exit} else ()
  }
} }
return file:write($output, $transcript, {'indent': true()})
