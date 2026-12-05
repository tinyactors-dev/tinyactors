<xsl:stylesheet xmlns:xsl="http://www.w3.org/1999/XSL/Transform" xmlns:xs="http://www.w3.org/2001/XMLSchema" xmlns:ir="urn:tinyscript:ir" version="3.0">
  <!-- The intermediate representation's C (d-ir-generated, d-ir-steps): the node kinds' enum, the
       tables src/ir.c's emitter, printer and representation pass run, the instructions' operand
       and result types, and a builder per node kind and per fragment. -->
  <xsl:output method="text"/>

  <xsl:function name="ir:upper" as="xs:string">
    <xsl:param name="name" as="xs:string"/>
    <xsl:sequence select="upper-case(translate($name, '.-', '__'))"/>
  </xsl:function>

  <!-- A type code: a representation's or an export-abi type's name, or never. -->
  <xsl:function name="ir:type" as="xs:string">
    <xsl:param name="name" as="xs:string"/>
    <xsl:sequence select="if ($name = 'never') then 'TA_IR_NEVER' else 'TA_' || upper-case($name)"/>
  </xsl:function>

  <!-- What a WebAssembly value type is as a type code. -->
  <xsl:function name="ir:wasm" as="xs:string">
    <xsl:param name="name" as="xs:string"/>
    <xsl:sequence select="map { 'i32': 'TA_BOOLEAN', 'i64': 'TA_DYNAMIC', 'f32': 'TA_F32', 'f64': 'TA_NUMBER' }($name)"/>
  </xsl:function>

  <xsl:function name="ir:expects" as="xs:string">
    <xsl:param name="name" as="xs:string"/>
    <xsl:param name="representations" as="element()*"/>
    <xsl:sequence select="if ($name = $representations/@name) then ir:type($name) else 'TA_IR_EXPECT_' || upper-case($name)"/>
  </xsl:function>

  <xsl:function name="ir:parameter-type" as="xs:string">
    <xsl:param name="kind" as="xs:string"/>
    <xsl:sequence select="map { 'node': 'uint32_t', 'type': 'uint8_t', 'i32': 'int32_t', 'local': 'uint32_t', 'count': 'uint32_t' }($kind)"/>
  </xsl:function>

  <!-- An operand's value as a ta_ir_node field initializer. -->
  <xsl:function name="ir:field" as="xs:string">
    <xsl:param name="operand" as="element()"/>
    <xsl:param name="value" as="xs:string"/>
    <xsl:sequence select="
      if ($operand/@field = 'bits') then
        '.bits = ' || (if ($operand/@c = 'int32_t') then '(uint32_t)(int32_t)(' || $value || ')'
                       else if ($operand/@c = 'double') then 'ta_ir_double_bits(' || $value || ')'
                       else '(uint64_t)(' || $value || ')')
      else '.' || $operand/@field || ' = ' || $value"/>
  </xsl:function>

  <!-- A fragment's attribute value as C: a parameter, an instruction, an intrinsic, a type, or a literal. -->
  <xsl:function name="ir:value" as="xs:string">
    <xsl:param name="attribute" as="attribute()"/>
    <xsl:variable name="text" select="string($attribute)"/>
    <xsl:sequence select="
      if (starts-with($text, '$')) then 'parameters.' || substring($text, 2)
      else if (local-name($attribute) = 'opcode') then 'TA_OP_' || ir:upper($text)
      else if (local-name($attribute) = 'intrinsic') then 'TA_INTRINSIC_' || upper-case($text)
      else if (local-name($attribute) = ('type', 'tag')) then ir:type($text)
      else $text"/>
  </xsl:function>

  <xsl:template match="/tinyscript">
    <xsl:variable name="ir" select="ir"/>
    <xsl:variable name="kinds" select="$ir/node"/>
    <xsl:variable name="operands" select="$ir/operand"/>
    <xsl:variable name="representations" select="$ir/representation[@name != 'handle']"/>
    <xsl:text>/* Generated from spec/tinyscript.xml by spec/ir.xsl. */
enum ta_ir_kind {
    TA_IR_NONE,
</xsl:text>
    <xsl:for-each select="$kinds">
      <xsl:value-of select="'    TA_IR_' || upper-case(@name) || ',&#xA;'"/>
    </xsl:for-each>
    <xsl:text>    TA_IR_KIND_COUNT
};
enum ta_ir_operand_name {
</xsl:text>
    <xsl:for-each select="$operands">
      <xsl:value-of select="'    TA_IR_OPERAND_' || upper-case(@name) || ',&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
static const ta_ir_operand ta_ir_operands[] = {
</xsl:text>
    <xsl:for-each select="$operands">
      <xsl:value-of select="'    {&quot;' || @name || '&quot;, TA_IR_FIELD_' || upper-case(@field) || '},&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
static const ta_ir_step ta_ir_steps[] = {
</xsl:text>
    <xsl:for-each select="$kinds">
      <xsl:value-of select="'    /* ' || @name || ' */&#xA;'"/>
      <xsl:for-each select="emit/*">
        <xsl:variable name="argument" select="
          if (self::opcode[@name]) then 'TA_OP_' || ir:upper(@name)
          else if (@operand) then 'TA_IR_OPERAND_' || upper-case(@operand)
          else if (self::byte) then string(@value)
          else '0'"/>
        <xsl:value-of select="'    {TA_IR_STEP_' || ir:upper(local-name()) || ', ' || $argument || ', ' || (if (self::opcode[@operand]) then 'true' else 'false') || '},&#xA;'"/>
      </xsl:for-each>
    </xsl:for-each>
    <xsl:text>};
static const ta_ir_rule ta_ir_rules[] = {
</xsl:text>
    <xsl:for-each select="$kinds/child">
      <xsl:value-of select="'    {' || ir:expects(@expects, $representations) || ', ' || (if (@kind) then 'TA_IR_' || upper-case(@kind) else '0') || ', ' || (if (@optional = 'true') then 'true' else 'false') || ', ' || (if (@list = 'true') then 'true' else 'false') || '}, /* ' || ../@name || ' ' || @name || ' */&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
static const ta_ir_kind ta_ir_kinds[TA_IR_KIND_COUNT] = {
</xsl:text>
    <xsl:for-each select="$kinds">
      <xsl:variable name="own" select="tokenize(string(@operands), ' ')"/>
      <xsl:variable name="result" select="
        if (@result = 'given') then 'TA_IR_RESULT_GIVEN' else if (@result = 'parent') then 'TA_IR_RESULT_PARENT'
        else if (@result = 'variable') then 'TA_IR_RESULT_VARIABLE' else 'TA_IR_RESULT_FIXED'"/>
      <xsl:variable name="type" select="
        if (not(@result = ('given', 'parent', 'variable'))) then ir:type(@result)
        else if (@default = 'operand') then 'TA_IR_FROM_OPCODE' else if (@default) then ir:type(@default) else '0'"/>
      <xsl:variable name="open" select="emit/open"/>
      <xsl:value-of select="'    [TA_IR_' || upper-case(@name) || '] = {&quot;' || (@print, @name)[1] || '&quot;, ' || $result || ', ' || $type ||
        ', {' || (if (exists($own)) then string-join($own ! ('TA_IR_OPERAND_' || upper-case(.)), ', ') else '0') || '}, ' || count($own) ||
        ', ' || count(preceding-sibling::node/emit/*) || ', ' || count(emit/*) ||
        ', ' || count(preceding-sibling::node/child) || ', ' || count(child) ||
        ', ' || (if ($open) then 'true' else 'false') || ', ' || count($open/preceding-sibling::child) || '},&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
/* Each instruction without an immediate: the type its operands are, and its result's. */
static const struct { uint8_t input, result; } ta_ir_opcodes[256] = {
</xsl:text>
    <xsl:for-each select="instructions/instruction[@operand = 'none'][matches(@name, '^[if](32|64)\.')]">
      <xsl:variable name="prefix" select="substring-before(@name, '.')"/>
      <xsl:variable name="operation" select="substring-after(@name, '.')"/>
      <xsl:variable name="input" select="if (matches($operation, '_[if](32|64)')) then replace($operation, '^.*_([if](32|64)).*$', '$1') else $prefix"/>
      <xsl:variable name="compares" select="tokenize($operation, '_')[1] = ('eq', 'ne', 'lt', 'gt', 'le', 'ge', 'eqz')"/>
      <xsl:value-of select="'    [TA_OP_' || ir:upper(@name) || '] = {' || ir:wasm($input) || ', ' || (if ($compares) then 'TA_BOOLEAN' else ir:wasm($prefix)) || '},&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
/* A type code's name, for the printer. */
static const char *const ta_ir_type_names[256] = {
</xsl:text>
    <xsl:for-each select="export-abi/type">
      <xsl:value-of select="'    [TA_' || upper-case(@name) || '] = &quot;' || @name || '&quot;,&#xA;'"/>
    </xsl:for-each>
    <xsl:text>    [TA_IR_NEVER] = "never",
};
</xsl:text>
    <xsl:for-each select="$kinds">
      <xsl:variable name="kind" select="."/>
      <xsl:variable name="own" select="$operands[@name = tokenize(string($kind/@operands), ' ')]"/>
      <xsl:variable name="typed" select="@result = 'given'"/>
      <xsl:value-of select="'&#xA;/* ' || normalize-space(about) || ' */&#xA;typedef struct {&#xA;'"/>
      <xsl:for-each select="$own">
        <xsl:value-of select="'    ' || @c || ' ' || @name || ';&#xA;'"/>
      </xsl:for-each>
      <xsl:if test="$typed">
        <xsl:text>    uint8_t type;
</xsl:text>
      </xsl:if>
      <xsl:text>    uint32_t site;
</xsl:text>
      <xsl:for-each select="child">
        <xsl:value-of select="'    ' || (if (@list = 'true') then 'ta_ir_children' else 'uint32_t') || ' ' || @name || ';&#xA;'"/>
      </xsl:for-each>
      <xsl:value-of select="'} ta_ir_' || @name || '_fields;&#xA;static inline uint32_t ta_ir_' || @name || '(ta_ir *ir, ta_ir_' || @name || '_fields fields)&#xA;{&#xA;'"/>
      <xsl:value-of select="'    uint32_t node = ta_ir_add(ir, (ta_ir_node){.kind = TA_IR_' || upper-case(@name) ||
        (if ($typed) then ', .type = fields.type' else '') ||
        string-join($own ! (', ' || ir:field(., 'fields.' || @name))) || ', .site = fields.site});&#xA;'"/>
      <xsl:for-each select="child">
        <xsl:value-of select="'    ta_ir_attach' || (if (@list = 'true') then '_all' else '') || '(ir, node, fields.' || @name || ');&#xA;'"/>
      </xsl:for-each>
      <xsl:text>    return node;
}
</xsl:text>
    </xsl:for-each>
    <xsl:for-each select="$ir/fragment">
      <xsl:variable name="fragment" select="."/>
      <xsl:value-of select="'&#xA;/* ' || normalize-space(about) || ' */&#xA;typedef struct {&#xA;'"/>
      <xsl:for-each select="parameter">
        <xsl:value-of select="'    ' || ir:parameter-type(@kind) || ' ' || @name || ';&#xA;'"/>
      </xsl:for-each>
      <xsl:text>    uint32_t site;
</xsl:text>
      <xsl:value-of select="'} ta_ir_' || @name || '_parameters;&#xA;static inline uint32_t ta_ir_' || @name || '(ta_ir *ir, ta_ir_' || @name || '_parameters parameters)&#xA;{&#xA;'"/>
      <xsl:variable name="root" select="*[not(self::about or self::parameter)]"/>
      <xsl:apply-templates select="$root" mode="fragment">
        <xsl:with-param name="fragment" select="$fragment"/>
        <xsl:with-param name="kinds" select="$kinds"/>
        <xsl:with-param name="operands" select="$operands"/>
        <xsl:with-param name="indent" select="'    '"/>
      </xsl:apply-templates>
      <xsl:value-of select="'    return ' || ir:variable($root, $fragment) || ';&#xA;}&#xA;'"/>
    </xsl:for-each>
  </xsl:template>

  <!-- The C variable of a fragment's element: its place in the fragment, in document order. -->
  <xsl:function name="ir:variable" as="xs:string">
    <xsl:param name="element" as="element()"/>
    <xsl:param name="fragment" as="element()"/>
    <xsl:sequence select="'node' || count(($element/preceding::*, $element/ancestor::*) intersect $fragment//*)"/>
  </xsl:function>

  <!-- A node of a fragment: added, then attached to its parent's variable when it has one, then its children. -->
  <xsl:template match="*" mode="fragment">
    <xsl:param name="fragment"/>
    <xsl:param name="kinds"/>
    <xsl:param name="operands"/>
    <xsl:param name="indent"/>
    <xsl:param name="parent" select="''"/>
    <xsl:variable name="self" select="ir:variable(., $fragment)"/>
    <xsl:variable name="fields" select="
      (for $attribute in @*[not(local-name() = ('type', 'tag', 'payload'))]
       return ir:field($operands[@name = local-name($attribute)], ir:value($attribute))),
      @type ! ('.type = ' || ir:value(.)),
      @tag ! ('.bits = ta_tag_prefix(' || ir:value(.) || ')' || (../@payload ! (' | (uint32_t)(' || ir:value(.) || ')'), '')[1])"/>
    <xsl:value-of select="$indent || 'uint32_t ' || $self || ' = ta_ir_add(ir, (ta_ir_node){.kind = TA_IR_' || upper-case(local-name()) ||
      string-join($fields ! (', ' || .)) || ', .site = parameters.site});&#xA;'"/>
    <xsl:if test="$parent != ''">
      <xsl:value-of select="$indent || 'ta_ir_attach(ir, ' || $parent || ', ' || $self || ');&#xA;'"/>
    </xsl:if>
    <xsl:apply-templates select="*" mode="fragment">
      <xsl:with-param name="fragment" select="$fragment"/>
      <xsl:with-param name="kinds" select="$kinds"/>
      <xsl:with-param name="operands" select="$operands"/>
      <xsl:with-param name="indent" select="$indent"/>
      <xsl:with-param name="parent" select="$self"/>
    </xsl:apply-templates>
  </xsl:template>

  <xsl:template match="use" mode="fragment">
    <xsl:param name="indent"/>
    <xsl:param name="parent"/>
    <xsl:value-of select="$indent || 'ta_ir_attach(ir, ' || $parent || ', parameters.' || @parameter || ');&#xA;'"/>
  </xsl:template>

  <xsl:template match="box" mode="fragment">
    <xsl:param name="fragment"/>
    <xsl:param name="kinds"/>
    <xsl:param name="operands"/>
    <xsl:param name="indent"/>
    <xsl:param name="parent"/>
    <xsl:apply-templates select="*" mode="fragment">
      <xsl:with-param name="fragment" select="$fragment"/>
      <xsl:with-param name="kinds" select="$kinds"/>
      <xsl:with-param name="operands" select="$operands"/>
      <xsl:with-param name="indent" select="$indent"/>
    </xsl:apply-templates>
    <xsl:value-of select="$indent || 'ta_ir_attach(ir, ' || $parent || ', ta_ir_box(ir, ' || ir:variable(*, $fragment) || ', parameters.site));&#xA;'"/>
  </xsl:template>

  <xsl:template match="repeat" mode="fragment">
    <xsl:param name="fragment"/>
    <xsl:param name="kinds"/>
    <xsl:param name="operands"/>
    <xsl:param name="indent"/>
    <xsl:param name="parent"/>
    <xsl:variable name="count" select="if (starts-with(@count, '$')) then 'parameters.' || substring(@count, 2) else string(@count)"/>
    <xsl:value-of select="$indent || 'for (uint32_t repeat = 0; repeat &lt; ' || $count || '; ++repeat) {&#xA;'"/>
    <xsl:apply-templates select="*" mode="fragment">
      <xsl:with-param name="fragment" select="$fragment"/>
      <xsl:with-param name="kinds" select="$kinds"/>
      <xsl:with-param name="operands" select="$operands"/>
      <xsl:with-param name="indent" select="$indent || '    '"/>
      <xsl:with-param name="parent" select="$parent"/>
    </xsl:apply-templates>
    <xsl:value-of select="$indent || '}&#xA;'"/>
  </xsl:template>
</xsl:stylesheet>
