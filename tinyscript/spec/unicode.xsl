<xsl:stylesheet version="3.0" xmlns:xsl="http://www.w3.org/1999/XSL/Transform"
                xmlns:xs="http://www.w3.org/2001/XMLSchema">
  <xsl:output method="text"/>
  <xsl:template match="/unicode">
    <xsl:text>/* Unicode </xsl:text><xsl:value-of select="@version"/>
    <xsl:text> lexical properties. Each pair is an inclusive start and exclusive end. */&#10;</xsl:text>
    <xsl:text>#ifdef TA_UNICODE_SPACES&#10;</xsl:text>
    <xsl:text>static bool ta_space_separator(uint32_t p)&#10;{&#10;    return </xsl:text>
    <xsl:for-each select="property[@name='Space_Separator']/bound[position() mod 2 = 1]">
      <xsl:variable name="last" select="xs:integer(following-sibling::bound[1]/@value) - 1"/>
      <xsl:value-of select="if ($last = xs:integer(@value)) then 'p == ' || @value else '(p &gt;= ' || @value || ' &amp;&amp; p &lt;= ' || $last || ')'"/>
      <xsl:if test="position() ne last()"> || </xsl:if>
    </xsl:for-each>
    <xsl:text>;&#10;}&#10;#else&#10;</xsl:text>
    <xsl:for-each select="property[@name != 'Space_Separator']">
      <xsl:text>static const uint32_t ta_ucd_</xsl:text><xsl:value-of select="lower-case(@name)"/>
      <xsl:text>[] = {&#10;</xsl:text>
      <xsl:for-each-group select="bound" group-adjacent="(position() - 1) idiv 10">
        <xsl:value-of select="'    ' || string-join(current-group()/@value, ', ') || ',&#10;'"/>
      </xsl:for-each-group>
      <xsl:text>};&#10;</xsl:text>
    </xsl:for-each>
    <xsl:text>#endif&#10;</xsl:text>
  </xsl:template>
</xsl:stylesheet>
