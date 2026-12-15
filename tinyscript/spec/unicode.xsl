<xsl:stylesheet version="3.0" xmlns:xsl="http://www.w3.org/1999/XSL/Transform"
                xmlns:xs="http://www.w3.org/2001/XMLSchema"
                xmlns:local="urn:local" exclude-result-prefixes="local">
  <xsl:output method="text"/>

  <xsl:function name="local:count" as="xs:integer">
    <xsl:param name="points" as="attribute()?"/>
    <xsl:sequence select="count(tokenize(string($points)))"/>
  </xsl:function>

  <xsl:template name="bounds">
    <xsl:param name="property" as="element(property)"/>
    <xsl:text>static const uint32_t ta_ucd_</xsl:text><xsl:value-of select="lower-case($property/@name)"/>
    <xsl:text>[] = {&#10;</xsl:text>
    <xsl:for-each-group select="$property/bound" group-adjacent="(position() - 1) idiv 10">
      <xsl:value-of select="'    ' || string-join(current-group()/@value, ', ') || ',&#10;'"/>
    </xsl:for-each-group>
    <xsl:text>};&#10;</xsl:text>
  </xsl:template>

  <!-- A set's bounds as LEB128 bytes of their differences, each from the one before (the first from 0). -->
  <xsl:function name="local:leb" as="xs:integer*">
    <xsl:param name="bounds" as="xs:string?"/>
    <xsl:variable name="values" select="tokenize(string($bounds)) ! xs:integer(.)"/>
    <xsl:sequence select="for $index in 1 to count($values)
      let $delta := $values[$index] - (if ($index = 1) then 0 else $values[$index - 1])
      return if ($delta lt 128) then $delta
        else if ($delta lt 16384) then ($delta mod 128 + 128, $delta idiv 128)
        else ($delta mod 128 + 128, $delta idiv 128 mod 128 + 128, $delta idiv 16384)"/>
  </xsl:function>

<!-- A value as LEB128 bytes. -->
<xsl:function name="local:leb-value" as="xs:integer*">
  <xsl:param name="value" as="xs:integer"/>
  <xsl:sequence select="if ($value lt 128) then $value
    else if ($value lt 16384) then ($value mod 128 + 128, $value idiv 128)
    else ($value mod 128 + 128, $value idiv 128 mod 128 + 128, $value idiv 16384)"/>
</xsl:function>

<!-- A property of strings' sequences, each as the count of code points it shares with the one
     before, the count of those that follow, and those code points as LEB128 values. -->
<xsl:function name="local:sequences" as="xs:integer*">
  <xsl:param name="strings" as="element(strings)"/>
  <xsl:variable name="all" select="$strings/sequence ! array { tokenize(@points) ! xs:integer(.) }"/>
  <xsl:sequence select="for $index in 1 to count($all)
    let $points := $all[$index]?*, $before := if ($index = 1) then () else $all[$index - 1]?*
    let $differ := (for $k in 1 to min((count($points), count($before))) return if ($points[$k] ne $before[$k]) then $k else ())[1]
    let $shared := if (exists($differ)) then $differ - 1 else min((count($points), count($before)))
    return ($shared, count($points) - $shared, subsequence($points, $shared + 1) ! local:leb-value(.))"/>
</xsl:function>

  <xsl:template match="/unicode">
    <xsl:text>/* Unicode </xsl:text><xsl:value-of select="@version"/>
    <xsl:text> properties. Each pair of bounds is an inclusive start and exclusive end. */&#10;</xsl:text>
    <xsl:text>#if defined(TA_UNICODE_SPACES)&#10;</xsl:text>
    <xsl:text>static bool ta_space_separator(uint32_t p)&#10;{&#10;    return </xsl:text>
    <xsl:for-each select="property[@name='Space_Separator']/bound[position() mod 2 = 1]">
      <xsl:variable name="last" select="xs:integer(following-sibling::bound[1]/@value) - 1"/>
      <xsl:value-of select="if ($last = xs:integer(@value)) then 'p == ' || @value else '(p &gt;= ' || @value || ' &amp;&amp; p &lt;= ' || $last || ')'"/>
      <xsl:if test="position() ne last()"> || </xsl:if>
    </xsl:for-each>
    <xsl:text>;&#10;}&#10;#elif defined(TA_UNICODE_CASE)&#10;</xsl:text>
    <xsl:for-each select="property[@use = 'text']">
      <xsl:call-template name="bounds"><xsl:with-param name="property" select="."/></xsl:call-template>
    </xsl:for-each>
    <xsl:text>/* Simple case mappings in runs: start | (count - 1) &lt;&lt; 21 | (stride - 1) &lt;&lt; 31, and each run's delta. */&#10;</xsl:text>
    <xsl:for-each select="case-mapping">
      <xsl:text>static const uint32_t ta_ucd_</xsl:text><xsl:value-of select="@name"/><xsl:text>_runs[] = {&#10;</xsl:text>
      <xsl:for-each-group select="run" group-adjacent="(position() - 1) idiv 8">
        <xsl:value-of select="'    ' || string-join(current-group() ! (
          if (xs:integer(@start) ge 2097152 or xs:integer(@count) gt 1024 or xs:integer(@stride) gt 2)
          then error((), 'A case mapping run does not fit its packing: ' || @start)
          else string(xs:integer(@start) + (xs:integer(@count) - 1) * 2097152 + (xs:integer(@stride) - 1) * 2147483648) || 'u'), ', ') || ',&#10;'"/>
      </xsl:for-each-group>
      <xsl:text>};&#10;static const int32_t ta_ucd_</xsl:text><xsl:value-of select="@name"/><xsl:text>_deltas[] = {&#10;</xsl:text>
      <xsl:for-each-group select="run" group-adjacent="(position() - 1) idiv 10">
        <xsl:value-of select="'    ' || string-join(current-group()/@delta, ', ') || ',&#10;'"/>
      </xsl:for-each-group>
      <xsl:text>};&#10;</xsl:text>
    </xsl:for-each>
    <xsl:text>/* SpecialCasing's unconditional mappings to more than one code point: each
 * mapping is (offset &lt;&lt; 2) | length into the pool, 0 when the simple mapping applies. */&#10;</xsl:text>
    <xsl:text>typedef struct { uint16_t code, lower, upper; } ta_ucd_special;&#10;</xsl:text>
    <xsl:text>static const ta_ucd_special ta_ucd_specials[] = {&#10;</xsl:text>
    <xsl:variable name="entries" select="special-casing/entry"/>
    <xsl:for-each select="$entries">
      <xsl:variable name="position" select="position()"/>
      <xsl:variable name="offset" select="sum($entries[position() lt $position] ! (local:count(@lower) + local:count(@upper)))"/>
      <xsl:if test="xs:integer(@code) gt 65535 or (tokenize(string(@lower)), tokenize(string(@upper)))[xs:integer(.) gt 65535]">
        <xsl:sequence select="error((), 'A special casing entry leaves the BMP: ' || @code)"/>
      </xsl:if>
      <xsl:value-of select="'    {' || @code || ', ' ||
        (if (@lower) then $offset * 4 + local:count(@lower) else 0) || ', ' ||
        (if (@upper) then ($offset + local:count(@lower)) * 4 + local:count(@upper) else 0) || '},&#10;'"/>
    </xsl:for-each>
    <xsl:text>};&#10;static const uint16_t ta_ucd_special_pool[] = {&#10;</xsl:text>
    <xsl:for-each-group select="$entries ! (tokenize(string(@lower)), tokenize(string(@upper)))" group-adjacent="(position() - 1) idiv 12">
      <xsl:value-of select="'    ' || string-join(current-group(), ', ') || ',&#10;'"/>
    </xsl:for-each-group>
    <xsl:text>};&#10;#elif defined(TA_UNICODE_TEXT)&#10;</xsl:text>
    <xsl:text>/* Canonical combining classes: start &lt;&lt; 8 | class, each up to the next start. */&#10;</xsl:text>
    <xsl:text>static const uint32_t ta_ucd_combining_classes[] = {&#10;</xsl:text>
    <xsl:for-each-group select="combining-classes/class" group-adjacent="(position() - 1) idiv 8">
      <xsl:value-of select="'    ' || string-join(current-group() ! (string(xs:integer(@start) * 256 + xs:integer(@value)) || 'u'), ', ') || ',&#10;'"/>
    </xsl:for-each-group>
    <xsl:text>};&#10;</xsl:text>
    <xsl:text>/* Full decompositions in runs of consecutive code points: start | (units - 1) &lt;&lt; 21, then
 * offset &lt;&lt; 16 | count; a run's UTF-16 units follow one another in its pool. */&#10;</xsl:text>
    <xsl:for-each select="decompositions">
      <xsl:variable name="runs" select="run"/>
      <xsl:variable name="name" select="@name"/>
      <xsl:text>static const uint32_t ta_ucd_</xsl:text><xsl:value-of select="$name"/><xsl:text>_runs[] = {&#10;</xsl:text>
      <xsl:for-each-group select="$runs" group-adjacent="(position() - 1) idiv 4">
        <xsl:value-of select="'    ' || string-join(current-group() ! (
          let $position := count(preceding-sibling::run) + 1,
              $offset := sum($runs[position() lt $position] ! (xs:integer(@count) * xs:integer(@units)))
          return if (xs:integer(@units) gt 32 or xs:integer(@count) gt 65535 or $offset gt 65535)
            then error((), 'A decomposition run does not fit its packing: ' || @start)
            else (string(xs:integer(@start) + (xs:integer(@units) - 1) * 2097152) || 'u, ' ||
                  string($offset * 65536 + xs:integer(@count)) || 'u')), ', ') || ',&#10;'"/>
      </xsl:for-each-group>
      <xsl:text>};&#10;static const uint16_t ta_ucd_</xsl:text><xsl:value-of select="$name"/><xsl:text>_pool[] = {&#10;</xsl:text>
      <xsl:for-each-group select="$runs ! (tokenize(@targets) ! xs:integer(.)) ! (
          if (. ge 65536) then (55296 + (. - 65536) idiv 1024, 56320 + (. - 65536) mod 1024) else .)"
          group-adjacent="(position() - 1) idiv 12">
        <xsl:value-of select="'    ' || string-join(current-group() ! string(.), ', ') || ',&#10;'"/>
      </xsl:for-each-group>
      <xsl:text>};&#10;</xsl:text>
    </xsl:for-each>
    <xsl:variable name="seconds" select="distinct-values(compositions/compose/xs:integer(@second))"/>
    <xsl:text>/* Primary composites (Unicode 3.11, D114): the second code points, then, sorted, each pair as
 * index of its second &lt;&lt; 17 | first, and its composite less its first. */&#10;</xsl:text>
    <xsl:text>static const uint32_t ta_ucd_composition_seconds[] = {&#10;</xsl:text>
    <xsl:for-each-group select="$seconds" group-adjacent="(position() - 1) idiv 10">
      <xsl:value-of select="'    ' || string-join(current-group() ! string(.), ', ') || ',&#10;'"/>
    </xsl:for-each-group>
    <xsl:text>};&#10;static const uint32_t ta_ucd_composition_keys[] = {&#10;</xsl:text>
    <xsl:for-each-group select="compositions/compose" group-adjacent="(position() - 1) idiv 8">
      <xsl:value-of select="'    ' || string-join(current-group() ! (
        let $index := index-of($seconds, xs:integer(@second))
        return if (xs:integer(@first) ge 131072 or $index gt 127 or abs(xs:integer(@composite) - xs:integer(@first)) gt 32767)
          then error((), 'A composition does not fit its packing: ' || @composite)
          else string(($index - 1) * 131072 + xs:integer(@first)) || 'u'), ', ') || ',&#10;'"/>
    </xsl:for-each-group>
    <xsl:text>};&#10;static const int16_t ta_ucd_composition_deltas[] = {&#10;</xsl:text>
    <xsl:for-each-group select="compositions/compose" group-adjacent="(position() - 1) idiv 12">
      <xsl:value-of select="'    ' || string-join(current-group() ! string(xs:integer(@composite) - xs:integer(@first)), ', ') || ',&#10;'"/>
    </xsl:for-each-group>
    <xsl:text>};&#10;</xsl:text>
    <xsl:text>#elif defined(TA_UNICODE_PROPERTIES)&#10;</xsl:text>
    <xsl:variable name="sets" select="properties/*"/>
    <xsl:variable name="encoded" select="$sets ! array { local:leb(@bounds) }, $sets ! array { local:leb(@extensions) }"/>
    <xsl:variable name="offsets" select="fold-left($encoded, 0, function($offsets, $set) { ($offsets, $offsets[last()] + count($set?*)) })"/>
    <xsl:text>/* Each property's bounds, as LEB128 differences (ta_ucd_property). */&#10;static const uint8_t ta_ucd_property_bounds[] = {&#10;</xsl:text>
    <xsl:for-each-group select="$encoded ! ?*" group-adjacent="(position() - 1) idiv 20">
      <xsl:value-of select="'    ' || string-join(current-group() ! string(.), ', ') || ',&#10;'"/>
    </xsl:for-each-group>
    <xsl:text>};&#10;static const ta_ucd_property ta_ucd_properties[] = {&#10;</xsl:text>
    <xsl:for-each select="$sets">
      <xsl:variable name="index" select="position()"/>
      <xsl:variable name="names" select="(@name, tokenize(string(@alias)), tokenize(string(@aliases)))"/>
      <xsl:value-of select="'    {&quot;' || string-join(distinct-values($names), '\000') || '\000&quot;, TA_UCD_' || upper-case(local-name()) || ', '
        || $offsets[$index] || ', ' || count(tokenize(string(@bounds))) || ', '
        || $offsets[count($sets) + $index] || ', ' || count(tokenize(string(@extensions))) || '},&#10;'"/>
    </xsl:for-each>
    <xsl:text>};&#10;</xsl:text>
    <xsl:variable name="strings" select="string-properties/strings"/>
    <xsl:variable name="string-bytes" select="$strings ! array { local:leb(@bounds) }, $strings ! array { local:sequences(.) }"/>
    <xsl:variable name="string-offsets" select="fold-left($string-bytes, 0, function($offsets, $set) { ($offsets, $offsets[last()] + count($set?*)) })"/>
    <xsl:text>/* The properties of strings: each one's single code points as bounds, as LEB128 differences, then
 * its sequences, each as the count of code points it shares with the one before, the count that
 * follow and those as LEB128 values (ta_ucd_string_property). */&#10;static const uint8_t ta_ucd_string_bytes[] = {&#10;</xsl:text>
    <xsl:for-each-group select="$string-bytes ! ?*" group-adjacent="(position() - 1) idiv 20">
      <xsl:value-of select="'    ' || string-join(current-group() ! string(.), ', ') || ',&#10;'"/>
    </xsl:for-each-group>
    <xsl:value-of select="'};&#10;/* The most code points of a sequence. */&#10;enum { TA_UCD_SEQUENCE_MAX = ' || max($strings/sequence ! count(tokenize(@points))) || ' };&#10;'"/>
    <xsl:text>static const ta_ucd_string_property ta_ucd_string_properties[] = {&#10;</xsl:text>
    <xsl:for-each select="$strings">
      <xsl:variable name="index" select="position()"/>
      <xsl:value-of select="'    {&quot;' || @name || '&quot;, ' || $string-offsets[$index] || ', ' || count(tokenize(string(@bounds))) || ', '
        || $string-offsets[count($strings) + $index] || ', ' || count(sequence) || '},&#10;'"/>
    </xsl:for-each>
    <xsl:text>};&#10;</xsl:text>
    <xsl:text>#else&#10;</xsl:text>
    <xsl:for-each select="property[@name != 'Space_Separator' and not(@use)]">
      <xsl:call-template name="bounds"><xsl:with-param name="property" select="."/></xsl:call-template>
    </xsl:for-each>
    <xsl:text>#endif&#10;</xsl:text>
  </xsl:template>
</xsl:stylesheet>
