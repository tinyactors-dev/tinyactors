<xsl:stylesheet xmlns:xsl="http://www.w3.org/1999/XSL/Transform" version="3.0">
  <!-- The native table's kernels (build/native-kernels.inc): each native-abi entry's kernel by its id,
       for src/native.c, which defines or declares every kernel before it includes the table. -->
  <xsl:output method="text"/>
  <xsl:template match="/tinyscript">
    <xsl:text>/* Generated from spec/tinyscript.xml. */
static ta_native_kernel *const ta_native_kernels[TA_NATIVE_COUNT] = {
</xsl:text>
    <xsl:for-each select="native-abi/entry[@kernel]">
      <xsl:value-of select="'    [TA_NATIVE_' || @name || '] = ' || @kernel || ',&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
  </xsl:template>
</xsl:stylesheet>
