<?xml version="1.0" encoding="UTF-8"?>
<!-- The rules between the elements of an ADR's work packets, which the
     XSD (docs/adr/packets.xsd) cannot state: what each reference names,
     that every surface has a packet, that `after` has no cycle, that a
     breaking surface lands in a breaking commit, and a landed packet's
     record.

     sxml validate - -schema=docs/adr/packets.xsd - -schematron=docs/adr/packets.sch docs/adr/NNNN-packets.xml
     (without the spaces between the dashes) -->
<schema xmlns="http://purl.oclc.org/dsdl/schematron" queryBinding="xpath31">
  <title>ADR work packets</title>

  <pattern id="references">
    <rule context="packet[@after]">
      <let name="packets" value="for $p in //packet return string($p/@id)"/>
      <assert test="every $t in tokenize(string(@after)) satisfies $t = $packets">Packet <value-of select="@id"/>: `after` names <value-of select="tokenize(string(@after))[not(. = $packets)]"/>, which is not a packet.</assert>
    </rule>
    <rule context="packet[@surfaces]" role="surfaces">
      <let name="surfaces" value="for $s in //surface return string($s/@id)"/>
      <assert test="every $t in tokenize(string(@surfaces)) satisfies $t = $surfaces">Packet <value-of select="@id"/>: `surfaces` names <value-of select="tokenize(string(@surfaces))[not(. = $surfaces)]"/>, which is not a surface.</assert>
    </rule>
    <rule context="candidate[@needs]">
      <let name="work" value="for $w in (//packet | //candidate) return string($w/@id)"/>
      <assert test="every $t in tokenize(string(@needs)) satisfies $t = $work">Candidate <value-of select="@id"/>: `needs` names <value-of select="tokenize(string(@needs))[not(. = $work)]"/>, which is neither a packet nor a candidate.</assert>
    </rule>
    <rule context="question">
      <let name="packets" value="for $p in //packet return string($p/@id)"/>
      <assert test="every $t in tokenize(string(@blocks)) satisfies $t = $packets">Question <value-of select="@id"/>: `blocks` names <value-of select="tokenize(string(@blocks))[not(. = $packets)]"/>, which is not a packet.</assert>
      <assert test="count(option[@recommended = 'yes']) le 1">Question <value-of select="@id"/> recommends more than one option.</assert>
    </rule>
  </pattern>

  <pattern id="coverage">
    <rule context="surface">
      <let name="named" value="//packet/tokenize(string(@surfaces))"/>
      <assert test="string(@id) = $named">Surface <value-of select="@id"/> is changed by no packet: the plan has a gap.</assert>
      <assert test="not(@breaking = 'yes') or (some $p in //packet satisfies (tokenize(string($p/@surfaces)) = string(current()/@id) and ends-with(string($p/@commit), '!')))">Surface <value-of select="@id"/> is breaking, but no packet that changes it has a `!` commit.</assert>
    </rule>
  </pattern>

  <pattern id="order">
    <rule context="packet[@after]">
      <let name="all" value="//packet"/>
      <let name="reached" value="fold-left(1 to count($all), tokenize(string(@after)), function($reach, $i) { distinct-values(($reach, for $r in $reach return tokenize(string(($all[@id = $r])[1]/@after)))) })"/>
      <assert test="not(string(@id) = $reached)">Packet <value-of select="@id"/> waits for itself through `after`: a cycle.</assert>
    </rule>
  </pattern>

  <pattern id="records">
    <rule context="packet[@status = 'done']">
      <assert test="@landed">Packet <value-of select="@id"/> is done but names no commit in `landed`.</assert>
      <assert test="every $t in tokenize(string(@after)) satisfies string((//packet[@id = $t])[1]/@status) = 'done'">Packet <value-of select="@id"/> is done before <value-of select="(for $t in tokenize(string(@after)) return if (string((//packet[@id = $t])[1]/@status) = 'done') then () else $t)"/>, which it waits for.</assert>
    </rule>
    <rule context="packet">
      <assert test="not(@landed)">Packet <value-of select="@id"/> names a commit in `landed` but is not done.</assert>
    </rule>
  </pattern>
</schema>
