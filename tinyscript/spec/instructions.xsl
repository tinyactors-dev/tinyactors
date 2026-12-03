<xsl:stylesheet version="3.0" xmlns:xsl="http://www.w3.org/1999/XSL/Transform">
  <xsl:output method="text"/>
  <xsl:template match="/tinyscript">
    <xsl:text>/* Generated from spec/tinyscript.xml. */&#10;enum ta_operand { TA_NONE, TA_INDEX, TA_SIGNED, TA_DOUBLE, TA_BLOCK };&#10;enum ta_opcode {&#10;</xsl:text>
    <xsl:for-each select="instructions/instruction">
      <xsl:value-of select="'    TA_OP_' || upper-case(translate(@name, '.', '_')) || ' = ' || xs:integer(@code) || ',&#10;'" xmlns:xs="http://www.w3.org/2001/XMLSchema"/>
    </xsl:for-each>
    <xsl:text>};&#10;static const struct { const char *name; uint8_t operand; } ta_instructions[256] = {&#10;</xsl:text>
    <xsl:for-each select="instructions/instruction">
      <xsl:value-of select="'    [' || @code || '] = { &quot;' || @name || '&quot;, TA_' || upper-case(@operand) || ' },&#10;'"/>
    </xsl:for-each>
    <xsl:text>};&#10;</xsl:text>
  </xsl:template>
</xsl:stylesheet>
