<?xml version="1.0"?>
<!--
  The W3C SCXML IRP's conf: notation, translated for the "node" datamodel
  of tinyactors-napi (Node.js and Bun, and @tinyactors/wasm, which
  registers its runtime datamodel as "node" too): the runtime's own
  ECMAScript, so every expression, location and script is W3C's
  confEcma.xsl's, imported whole; only the datamodel attribute differs.
  Ours, not W3C's.
-->
<xsl:stylesheet
    xmlns:xsl="http://www.w3.org/1999/XSL/Transform"
    xmlns:conf="http://www.w3.org/2005/scxml-conformance"
    version="2.0">

<xsl:import href="irp/confEcma.xsl"/>

<!-- datamodel -->
<xsl:template match="//@conf:datamodel">
	<xsl:attribute name="datamodel">node</xsl:attribute>
</xsl:template>

</xsl:stylesheet>
