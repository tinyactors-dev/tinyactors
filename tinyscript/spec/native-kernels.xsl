<xsl:stylesheet xmlns:xsl="http://www.w3.org/1999/XSL/Transform" version="3.0">
  <!-- The native table (build/native-kernels.inc): each native-abi entry's row by its id, for
       src/native.c, which defines or declares every kernel before it includes the table. A row is
       the native's kernel, and for a native that can meet guest code the built-in that defines it
       (its export in builtins/NAME.ts, named as tools/builtins-bc.xq names it) and how the call's
       operands become that built-in's arguments. -->
  <xsl:output method="text"/>
  <xsl:template match="/tinyscript">
    <xsl:text>/* Generated from spec/tinyscript.xml. */
static const ta_native_row ta_native_rows[TA_NATIVE_COUNT] = {
</xsl:text>
    <xsl:for-each select="native-abi/entry[@kernel or @builtin]">
      <xsl:value-of select="'    [TA_NATIVE_' || @name || '] = { ' || (@kernel, 'NULL')[1] || ', ' ||
        (if (@builtin) then '1 + TA_BUILTIN_BC_' || upper-case(replace(@builtin, '([a-z0-9])([A-Z])', '$1_$2')) else '0') ||
        ', TA_PASSES_' || upper-case((@passes, 'arguments')[1]) || ' },&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
  </xsl:template>
</xsl:stylesheet>
