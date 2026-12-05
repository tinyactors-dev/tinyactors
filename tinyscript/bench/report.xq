(: The benchmark's report (bench/report.xsd), from the workloads
   (bench/workloads.xml, the context item) and what mise run bench:report
   measured ($data, a JSON file it wrote: the run, the machine, the engines
   and each workload's outcome per engine). The task validates the result
   against the schema before keeping it as bench/report.xml. :)
declare default element namespace "https://www.tinyactors.dev/ns/tinyscript/bench";
declare option output:indent "yes";

declare variable $data external;
declare variable $run := json-doc($data);

<report date="{$run?date}" commit="{$run?commit}">{
  if ($run?dirty) then attribute dirty { 'true' } else (),
  <machine>
    <cpu>{$run?machine?cpu}</cpu>
    <cores>{$run?machine?cores}</cores>
    <system>{$run?machine?system}</system>
  </machine>,
  <method measurements="{$run?measurements}">{$run?method}</method>,
  for $engine in $run?engines?*
  return <engine id="{$engine?id}" name="{$engine?name}" version="{$engine?version}" runs="{$engine?runs}" host="{$engine?host}"/>,
  for $workload in /workloads/workload
  let $outcome := $run?outcomes($workload/@id/string())
  return
    <workload id="{$workload/@id}" file="{$workload/@file}">{
      if (exists($outcome?result)) then attribute result { $outcome?result } else (),
      <label>{$workload/string()}</label>,
      for $engine in $run?engines?*
      let $o := $outcome?engines($engine?id)
      return
        if ($o?kind = 'time') then <time engine="{$engine?id}" milliseconds="{$o?value}"/>
        else element { $o?kind } { attribute engine { $engine?id }, $o?value }
    }</workload>,
  for $profile in $run?profiles?*
  return
    <profile id="{$profile?id}" file="{$profile?file}">{
      if (exists($profile?result)) then attribute result { $profile?result } else (),
      <label>{$profile?label}</label>,
      <description>{$profile?description}</description>,
      for $engine in $run?engines?*
      let $o := $profile?engines($engine?id)
      return
        if ($o?kind = 'time') then <time engine="{$engine?id}" milliseconds="{$o?value}"/>
        else element { $o?kind } { attribute engine { $engine?id }, $o?value }
    }</profile>
}</report>
