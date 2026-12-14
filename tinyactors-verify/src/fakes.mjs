// The chart answers the sender. Only a link needs an envelope, with the
// forwarded send's own ID (each copy of a duplicate has a different one).
// Lower at compilation, leaving both chart source and application images alone.
import { load } from '@tinyactors/sxml';

const lower = String.raw`
declare default element namespace "http://www.w3.org/2005/07/scxml";
declare function local:origin($target) {
  matches(string($target), "^[a-zA-Z_$][a-zA-Z0-9_$]*(\.[a-zA-Z_$][a-zA-Z0-9_$]*)*\.origin$")
};
declare function local:payload($s) {
  if ($s/content/@expr) then string($s/content/@expr)
  else if ($s/content) then error((), "Fake replies need a content expression")
  else "({" || string-join((
    for $name in tokenize(normalize-space($s/@namelist), " +") return $name || ":" || $name,
    for $p in $s/param return serialize(string($p/@name), map{"method":"json"}) || ":" || ($p/@expr, $p/@location)[1]
  ), ",") || "})"
};
declare function local:reply($s) {
  let $explicit := exists($s/@type)
  let $target := string(($s/@targetexpr, "_event.origin")[1])
  let $request := substring($target, 1, string-length($target) - 7)
  let $event := if ($s/@event) then serialize(string($s/@event),map{"method":"json"}) else string($s/@eventexpr)
  let $kind := if ($s/@type="verify:fail") then "world.fail"
               else if ($s/@type="verify:progress") then "world.progress"
               else "world.answer"
  let $ack := $s/@type=("verify:ack","verify:fail")
  let $payload := "({id:" || $request || ".sendid" ||
    (if ($ack) then "" else ",event:(" || $event || "),data:(" || local:payload($s) || ")") || "})"
  let $send := <send targetexpr="{$target}" event="{$kind}">{
    $s/(@delay|@delayexpr|@id|@idlocation), <content expr="{$payload}"/>
  }</send>
  return if (not(local:origin($target)) or $s/@target or (not($ack) and $event=""))
    then error((), "Fake reply needs an event and a request.origin target")
    else if ($explicit) then $send
    else <if cond="{$request}.data?.via?.link != null">{$send}<else/>{$s}</if>
};
copy $chart := /*
modify (
  (: The service is registered by type. The core also requires a source. :)
  for $i in $chart//invoke[@type="verify:chooser" and not(@src or @srcexpr or content)]
  return insert node attribute src {"episode"} into $i,
  for $s in $chart//send[
    @type=("verify:ack","verify:fail","verify:reply","verify:progress") or
    (not(@type or @typeexpr) and local:origin(@targetexpr) and not(@event=("world.answer","world.fail","world.progress")))
  ] return replace node $s with local:reply($s)
)
return $chart`;

let query;
export async function compileFakes(text) {
  if (!text.includes('.origin') && !/verify:(ack|fail|reply|progress|chooser)/.test(text)) return text;
  query ??= load().then(wasm => {
    const processor = wasm.createProcessor();
    const transform = processor.compileQuery(lower);
    return source => transform.evaluate({context:processor.parse(source)}).serialize({method:'xml'});
  });
  return (await query)(text);
}
