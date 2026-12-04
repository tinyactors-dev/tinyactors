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
    <xsl:text>;&#10;}&#10;#elif defined(TA_UNICODE_TEXT)&#10;</xsl:text>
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
    <xsl:text>};&#10;#else&#10;</xsl:text>
    <xsl:for-each select="property[@name != 'Space_Separator' and not(@use)]">
      <xsl:call-template name="bounds"><xsl:with-param name="property" select="."/></xsl:call-template>
    </xsl:for-each>
    <xsl:text>#endif&#10;</xsl:text>
  </xsl:template>
</xsl:stylesheet>
