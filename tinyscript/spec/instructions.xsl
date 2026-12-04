<xsl:stylesheet version="3.0" xmlns:xsl="http://www.w3.org/1999/XSL/Transform"
                xmlns:xs="http://www.w3.org/2001/XMLSchema" xmlns:wasm="urn:tinyscript:wasm">
  <xsl:function name="wasm:type" as="xs:string">
    <xsl:param name="name" as="xs:string"/>
    <xsl:sequence select="map { 'i32': 'TA_BOOLEAN', 'f64': 'TA_NUMBER', 'void': 'TA_VOID' }($name)"/>
  </xsl:function>
  <xsl:output method="text"/>
  <xsl:template match="/tinyscript">
    <xsl:text>/* Generated from spec/tinyscript.xml. */&#10;enum ta_operand { TA_NONE, TA_INDEX, TA_SIGNED, TA_DOUBLE, TA_BLOCK, TA_MEMORY };&#10;enum ta_opcode {&#10;</xsl:text>
    <xsl:for-each select="instructions/instruction">
      <xsl:value-of select="'    TA_OP_' || upper-case(translate(@name, '.', '_')) || ' = ' || xs:integer(@code) || ',&#10;'" xmlns:xs="http://www.w3.org/2001/XMLSchema"/>
    </xsl:for-each>
    <xsl:text>};&#10;static const struct { const char *name; uint8_t operand; } ta_instructions[256] = {&#10;</xsl:text>
    <xsl:for-each select="instructions/instruction">
      <xsl:value-of select="'    [' || @code || '] = { &quot;' || @name || '&quot;, TA_' || upper-case(@operand) || ' },&#10;'"/>
    </xsl:for-each>
    <xsl:text>};&#10;</xsl:text>
    <xsl:text>enum ta_intrinsic_type {&#10;</xsl:text>
    <xsl:for-each select="wasm-signatures/signature">
      <xsl:value-of select="'    TA_INTRINSIC_' || upper-case(translate(@name, '-', '_')) || ',&#10;'"/>
    </xsl:for-each>
    <xsl:text>};&#10;static const struct { uint8_t arguments[2]; uint8_t count; uint8_t result; } ta_signatures[] = {&#10;</xsl:text>
    <xsl:for-each select="wasm-signatures/signature">
      <xsl:variable name="arguments" select="tokenize(@arguments, ' ')"/>
      <xsl:value-of select="'    { { ' || string-join(($arguments ! wasm:type(.), '0', '0')[position() le 2], ', ') ||
                            ' }, ' || count($arguments) || ', ' || wasm:type(@result) || ' },&#10;'"/>
    </xsl:for-each>
    <xsl:text>};&#10;</xsl:text>
    <xsl:value-of select="'enum { TA_BASE_SIGNATURES = ' || count(wasm-signatures/signature[not(@extension)]) ||
                          ', TA_ALL_SIGNATURES = ' || count(wasm-signatures/signature) ||
                          ', TA_BASE_INTRINSICS = ' || count(wasm-intrinsics/intrinsic[not(@extension)]) ||
                          ', TA_ALL_INTRINSICS = ' || count(wasm-intrinsics/intrinsic) || ' };&#10;'"/>
    <xsl:text>static const struct { const char *name; const char *method; uint8_t type; } ta_intrinsics[] = {&#10;</xsl:text>
    <xsl:for-each select="wasm-intrinsics/intrinsic">
      <xsl:value-of select="'    { &quot;' || @name || '&quot;, &quot;' || @method || '&quot;, TA_INTRINSIC_' || upper-case(translate(@type, '-', '_')) || ' },&#10;'"/>
    </xsl:for-each>
    <xsl:text>};&#10;</xsl:text>
    <xsl:value-of select="'enum { TA_HOST_PROTOCOL_VERSION = ' || host-protocol/@version || ' };&#10;'"/>
    <xsl:text>enum ta_intrinsic {&#10;</xsl:text>
    <xsl:for-each select="wasm-intrinsics/intrinsic">
      <xsl:value-of select="'    TA_INTRINSIC_' || upper-case(@name) || ' = ' || @id || ',&#10;'"/>
    </xsl:for-each>
    <xsl:text>};&#10;</xsl:text>
  </xsl:template>
</xsl:stylesheet>
