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
  <xsl:function name="ir:carrier" as="xs:string">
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
    <xsl:sequence select="map { 'node': 'uint32_t', 'type': 'uint8_t', 'i32': 'int32_t', 'local': 'uint32_t', 'count': 'uint32_t', 'index': 'uint32_t', 'flag': 'bool' }($kind)"/>
  </xsl:function>

  <!-- An operand's value as a ta_ir_node field initializer. -->
  <xsl:function name="ir:field" as="xs:string">
    <xsl:param name="operand" as="element()"/>
    <xsl:param name="value" as="xs:string"/>
    <xsl:sequence select="       if ($operand/@field = 'bits') then         '.bits = ' || (if ($operand/@c = 'int32_t') then '(uint32_t)(int32_t)(' || $value || ')'                        else if ($operand/@c = 'double') then 'ta_ir_double_bits(' || $value || ')'                        else '(uint64_t)(' || $value || ')')       else '.' || $operand/@field || ' = ' || $value"/>
  </xsl:function>

  <xsl:variable name="spec" select="/tinyscript"/>
  <xsl:variable name="fragments" select="/tinyscript/ir/fragment"/>

  <!-- A tree's attribute value as C, in its container (a fragment or a driver): a parameter, a
       declared local, a label's node, an instruction, an intrinsic, a type, or a literal. -->
  <xsl:function name="ir:value" as="xs:string">
    <xsl:param name="attribute" as="attribute()"/>
    <xsl:param name="container" as="element()"/>
    <xsl:variable name="text" select="string($attribute)"/>
    <xsl:variable name="name" select="local-name($attribute)"/>
    <xsl:sequence select="       if (starts-with($text, '$')) then 'parameters.' || substring($text, 2)       else if ($name = 'local' and $container/local[@name = $text]) then 'local_' || $text       else if ($name = 'label') then ir:variable($attribute/../ancestor::*[@label = $text][1], $container)       else if ($name = 'opcode') then 'TA_IR_OP_' || ir:upper($text)       else if ($name = 'intrinsic') then 'TA_INTRINSIC_' || upper-case($text)       else if ($name = ('type', 'variable') or ($name = 'tag' and $attribute/parent::i64_const)) then ir:type($text)       else $text"/>
  </xsl:function>

  <!-- A fragment's argument where a tree uses it, as C, by the parameter's kind. -->
  <xsl:function name="ir:argument" as="xs:string">
    <xsl:param name="attribute" as="attribute()"/>
    <xsl:param name="kind" as="xs:string"/>
    <xsl:param name="container" as="element()"/>
    <xsl:variable name="text" select="string($attribute)"/>
    <xsl:sequence select="       if (starts-with($text, '$')) then 'parameters.' || substring($text, 2)       else if ($kind = 'local' and $container/local[@name = $text]) then 'local_' || $text       else if ($kind = 'type') then ir:type($text)       else $text"/>
  </xsl:function>

  <!-- The type a local of a tree holds: its declaration's, a driver's parameter's, or none. -->
  <xsl:function name="ir:local-type" as="xs:string?">
    <xsl:param name="local" as="xs:string"/>
    <xsl:param name="container" as="element()"/>
    <xsl:variable name="parameters" select="tokenize(string($container/self::driver/@parameters), ' ')"/>
    <xsl:sequence select="       if ($container/local[@name = $local]) then string($container/local[@name = $local]/@type)       else if (not(matches($local, '^[0-9]+$')) or empty($parameters)) then ()       else if (starts-with($parameters[1], '$')) then 'dynamic'       else $parameters[xs:integer($local) + 1]"/>
  </xsl:function>

  <!-- The representation an intrinsic's result is in. -->
  <xsl:function name="ir:intrinsic-type" as="xs:string">
    <xsl:param name="intrinsic" as="xs:string"/>
    <xsl:variable name="signature" select="$spec/wasm-signatures/signature[@name = $spec/wasm-intrinsics/intrinsic[@name = $intrinsic]/@type]"/>
    <xsl:sequence select="map { 'i32': 'boolean', 'i64': 'dynamic', 'f64': 'number', 'void': 'void' }(string($signature/@result))"/>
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
#ifdef TA_IR_WASM_TABLES
static const ta_ir_step ta_ir_steps[] = {
</xsl:text>
    <xsl:for-each select="$kinds">
      <xsl:value-of select="'    /* ' || @name || ' */&#xA;'"/>
      <xsl:for-each select="emit/*">
        <xsl:variable name="argument" select="           if (self::opcode[@name]) then 'TA_OP_' || ir:upper(@name)           else if (@operand) then 'TA_IR_OPERAND_' || upper-case(@operand)           else if (self::byte) then string(@value)           else '0'"/>
        <xsl:value-of select="'    {TA_IR_STEP_' || ir:upper(local-name()) || ', ' || $argument || ', ' || (if (self::opcode[@operand]) then 'true' else 'false') || '},&#xA;'"/>
      </xsl:for-each>
    </xsl:for-each>
    <xsl:text>};
static const struct { uint8_t first_step, step_count; } ta_ir_wasm_kinds[TA_IR_KIND_COUNT] = {

</xsl:text>
    <xsl:for-each select="$kinds"><xsl:value-of select="'    [TA_IR_' || upper-case(@name) || '] = {' || count(preceding-sibling::node/emit/*) || ', ' || count(emit/*) || '},' || codepoints-to-string(10)"/></xsl:for-each><xsl:text>};
#endif
static const ta_ir_rule ta_ir_rules[] = {
</xsl:text><xsl:for-each select="$kinds/child">
      <xsl:value-of select="'    {' || ir:expects(@expects, $representations) || ', ' || (if (@kind) then 'TA_IR_' || upper-case(@kind) else '0') || ', ' || (if (@optional = 'true') then 'true' else 'false') || ', ' || (if (@list = 'true') then 'true' else 'false') || '}, /* ' || ../@name || ' ' || @name || ' */&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
static const ta_ir_kind ta_ir_kinds[TA_IR_KIND_COUNT] = {
</xsl:text>
    <xsl:for-each select="$kinds">
      <xsl:variable name="own" select="tokenize(string(@operands), ' ')"/>
      <xsl:variable name="result" select="         if (@result = 'given') then 'TA_IR_RESULT_GIVEN' else if (@result = 'parent') then 'TA_IR_RESULT_PARENT'         else if (@result = 'variable') then 'TA_IR_RESULT_VARIABLE' else 'TA_IR_RESULT_FIXED'"/>
      <xsl:variable name="type" select="         if (not(@result = ('given', 'parent', 'variable'))) then ir:type(@result)         else if (@default = 'operand') then 'TA_IR_FROM_OPCODE' else if (@default) then ir:type(@default) else '0'"/>
      <xsl:variable name="open" select="self::node[@name = ('block', 'loop', 'if', 'try_table')]"/>
      <xsl:value-of select="'    [TA_IR_' || upper-case(@name) || '] = {&quot;' || (@print, @name)[1] || '&quot;, ' || $result || ', ' || $type ||         ', {' || (if (exists($own)) then string-join($own ! ('TA_IR_OPERAND_' || upper-case(.)), ', ') else '0') || '}, ' || count($own) ||                  ', ' || count(preceding-sibling::node/child) || ', ' || count(child) ||         ', ' || (if ($open) then 'true' else 'false') || ', ' || (if (@name = 'if') then 1 else 0) || '},&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
/* Machine operations have their own identities, not instruction encodings. */
enum ta_ir_operation {
    TA_IR_OP_NONE,
</xsl:text><xsl:for-each select="instructions/instruction[(@operand = 'none' or @operand = 'memory') and matches(@name, '^[if](32|64)\.')]"><xsl:value-of select="'    TA_IR_OP_' || ir:upper(@name) || ',&#xA;'"/></xsl:for-each><xsl:text>    TA_IR_OP_COUNT
};
/* Semantic types and diagnostic names; neither backend's codes are shared state. */
static const struct { uint8_t input, result; const char *name; } ta_ir_opcodes[256] = {
</xsl:text>
    <xsl:for-each select="instructions/instruction[@operand = 'none'][matches(@name, '^[if](32|64)\.')]">
      <xsl:variable name="prefix" select="substring-before(@name, '.')"/>
      <xsl:variable name="operation" select="substring-after(@name, '.')"/>
      <xsl:variable name="input" select="if (matches($operation, '_[if](32|64)')) then replace($operation, '^.*_([if](32|64)).*$', '$1') else $prefix"/>
      <xsl:variable name="compares" select="tokenize($operation, '_')[1] = ('eq', 'ne', 'lt', 'gt', 'le', 'ge', 'eqz')"/>
      <xsl:value-of select="'    [TA_IR_OP_' || ir:upper(@name) || '] = {' || ir:carrier($input) || ', ' || (if ($compares) then 'TA_BOOLEAN' else ir:carrier($prefix)) || ', &quot;' || @name || '&quot;},&#xA;'"/>
    </xsl:for-each>
    <xsl:for-each select="instructions/instruction[@operand = 'memory']"><xsl:value-of select="'    [TA_IR_OP_' || ir:upper(@name) || '] = {TA_BOOLEAN, ' || (if (contains(@name, 'store')) then 'TA_VOID' else ir:carrier(substring-before(@name, '.'))) || ', &quot;' || @name || '&quot;},&#xA;'"/></xsl:for-each><xsl:text>};
#if defined(TA_IR_BACKEND_CODES) || defined(TA_IR_LEGACY_OPERATORS)
/* Encoding and legacy intrinsic selectors are explicit boundary translations. */
static const uint8_t ta_ir_scalar_codes[256] = {
</xsl:text><xsl:for-each select="instructions/instruction[(@operand = 'none' or @operand = 'memory') and matches(@name, '^[if](32|64)\.')]"><xsl:value-of select="'    [TA_IR_OP_' || ir:upper(@name) || '] = ' || @code || ',&#xA;'"/></xsl:for-each><xsl:text>};
static inline uint8_t ta_ir_runtime_operation(uint8_t operation)
{
    return operation &lt; TA_IR_OP_COUNT ? ta_ir_scalar_codes[operation] : operation;
}
#endif
#ifdef TA_IR_LEGACY_OPERATORS
static const uint8_t ta_ir_runtime_operations[256] = {
</xsl:text><xsl:for-each select="instructions/instruction[(@operand = 'none' or @operand = 'memory') and matches(@name, '^[if](32|64)\.')]"><xsl:value-of select="'    [' || @code || '] = TA_IR_OP_' || ir:upper(@name) || ',&#xA;'"/></xsl:for-each><xsl:text>};
static inline uint8_t ta_ir_source_operation(uint8_t operation)
{
    return ta_ir_runtime_operations[operation] ? ta_ir_runtime_operations[operation] : operation;
}
#endif
</xsl:text><xsl:text>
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
      <xsl:value-of select="'    uint32_t node = ta_ir_add(ir, (ta_ir_node){.kind = TA_IR_' || upper-case(@name) ||         (if ($typed) then ', .type = fields.type' else '') ||         string-join($own ! (', ' || ir:field(., 'fields.' || @name))) || ', .site = fields.site});&#xA;'"/>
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
      <xsl:apply-templates select="$root" mode="tree">
        <xsl:with-param name="container" select="$fragment"/>
        <xsl:with-param name="indent" select="'    '"/>
      </xsl:apply-templates>
      <xsl:value-of select="'    return ' || ir:variable($root, $fragment) || ';&#xA;}&#xA;'"/>
    </xsl:for-each>
    <xsl:apply-templates select="$ir/driver"/>
  </xsl:template>

  <!-- A driver (d-ir-generated): its body's builder, which takes the driver's locals in the
       function the body is for, builds its tree, places conversions and emits it; and its
       builder, which adds the function as a generic entry of the driver's parameters and result,
       writes its body and its end. -->
  <xsl:template match="driver">
    <xsl:variable name="driver" select="."/>
    <xsl:variable name="name" select="replace(@name, '-', '_')"/>
    <xsl:variable name="types" select="tokenize(string(@parameters), ' ')"/>
    <xsl:variable name="tree" select="*[not(self::about or self::parameter or self::local)]"/>
    <xsl:variable name="typed" select="if (parameter) then ', ta_driver_' || $name || '_parameters parameters' else ''"/>
    <xsl:variable name="passed" select="if (parameter) then ', parameters' else ''"/>
    <xsl:value-of select="'&#xA;/* ' || normalize-space(about) || ' */&#xA;'"/>
    <xsl:if test="parameter">
      <xsl:text>typedef struct {
</xsl:text>
      <xsl:for-each select="parameter">
        <xsl:value-of select="'    ' || ir:parameter-type(@kind) || ' ' || @name || ';&#xA;'"/>
      </xsl:for-each>
      <xsl:value-of select="'} ta_driver_' || $name || '_parameters;&#xA;'"/>
    </xsl:if>
    <xsl:value-of select="'static inline bool ta_driver_' || $name || '_body(ta_body *body' || $typed || ')&#xA;{&#xA;'"/>
    <xsl:for-each select="local">
      <xsl:value-of select="'    uint32_t local_' || @name || ' = ta_frame_local(body->program->scratch, body->function, ' || ir:type(@type) || ');&#xA;'"/>
    </xsl:for-each>
    <xsl:if test="local">
      <xsl:value-of select="'    if (local_' || local[last()]/@name || ' == UINT32_MAX) return false;&#xA;'"/>
    </xsl:if>
    <xsl:value-of select="'    ta_ir tree;&#xA;    ta_ir *ir = &amp;tree;&#xA;    ta_ir_begin(ir, body->program->scratch);&#xA;    ir->program = body->program;&#xA;    ir->result = ' || ir:type(@result) || ';&#xA;'"/>
    <xsl:value-of select="'    uint32_t node0 = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = ' || ir:type(@result) || '});&#xA;'"/>
    <xsl:apply-templates select="$tree" mode="tree">
      <xsl:with-param name="container" select="$driver"/>
      <xsl:with-param name="indent" select="'    '"/>
      <xsl:with-param name="parent" select="'node0'"/>
    </xsl:apply-templates>
    <xsl:text>    bool emitted = ta_ir_prepare(ir, &amp;node0, true) &amp;&amp; ta_ir_emit_code(ir, body, node0);
    ta_ir_end(ir);
    return emitted;
}
</xsl:text>
    <xsl:value-of select="'static inline bool ta_driver_' || $name || '(ta_program *program' || $typed || ')&#xA;{&#xA;'"/>
    <xsl:value-of select="'    ta_function *function = ta_generic_entry(program, ' ||       (if (starts-with($types[1], '$')) then 'parameters.' || substring($types[1], 2) else string(count($types))) || ');&#xA;'"/>
    <xsl:text>    if (function == NULL) return false;
</xsl:text>
    <xsl:if test="not(starts-with($types[1], '$'))">
      <xsl:for-each select="$types">
        <xsl:value-of select="'    function->parameter_types[' || (position() - 1) || '] = ' || ir:type(.) || ';&#xA;'"/>
      </xsl:for-each>
    </xsl:if>
    <xsl:value-of select="'    function->result_type = ' || ir:type(@result) || ';&#xA;'"/>
    <xsl:value-of select="'    ta_body body = {.function = function, .program = program, .writer = {&amp;program->code, false}};&#xA;    bool emitted = ta_driver_' || $name || '_body(&amp;body' || $passed || ');&#xA;'"/>
    <xsl:text>    emitted = emitted &amp;&amp; ta_body_finish(&amp;body);
    return emitted &amp;&amp; !body.writer.failed;
}
</xsl:text>
  </xsl:template>

  <!-- The C variable of a tree's element: its place in its container, in document order. -->
  <xsl:function name="ir:variable" as="xs:string">
    <xsl:param name="element" as="element()"/>
    <xsl:param name="container" as="element()"/>
    <xsl:sequence select="'node' || count(($element/preceding::*, $element/ancestor::*) intersect $container//*)"/>
  </xsl:function>

  <xsl:function name="ir:attach" as="xs:string">
    <xsl:param name="indent" as="xs:string"/>
    <xsl:param name="parent" as="xs:string"/>
    <xsl:param name="child" as="xs:string"/>
    <xsl:sequence select="if ($parent = '') then '' else $indent || 'ta_ir_attach(ir, ' || $parent || ', ' || $child || ');&#xA;'"/>
  </xsl:function>

  <!-- An element of a tree: a node kind's node, added, attached to its parent's variable when it
       has one, then its children; or a fragment's tree, its parameters from the attributes and,
       for node parameters, from the children in order. A local's type, when not written, is the
       local's; an intrinsic call's is its signature's result. -->
  <xsl:template match="*" mode="tree">
    <xsl:param name="container"/>
    <xsl:param name="indent"/>
    <xsl:param name="parent" select="''"/>
    <xsl:variable name="self" select="ir:variable(., $container)"/>
    <xsl:variable name="site" select="if ($container/self::fragment) then 'parameters.site' else '0'"/>
    <xsl:variable name="fragment" select="$fragments[@name = local-name(current())]"/>
    <xsl:choose>
      <xsl:when test="$fragment">
        <xsl:variable name="nodes" select="*"/>
        <xsl:apply-templates select="$nodes" mode="tree">
          <xsl:with-param name="container" select="$container"/>
          <xsl:with-param name="indent" select="$indent"/>
        </xsl:apply-templates>
        <xsl:variable name="element" select="."/>
        <xsl:variable name="fields" select="           for $parameter in $fragment/parameter           return '.' || $parameter/@name || ' = ' || (             if ($parameter/@kind = 'node') then ir:variable($nodes[count($parameter/preceding-sibling::parameter[@kind = 'node']) + 1], $container)             else ir:argument($element/@*[local-name() = $parameter/@name], $parameter/@kind, $container))"/>
        <xsl:value-of select="$indent || 'uint32_t ' || $self || ' = ta_ir_' || $fragment/@name || '(ir, (ta_ir_' || $fragment/@name || '_parameters){' ||           string-join(($fields, '.site = ' || $site), ', ') || '});&#xA;'"/>
        <xsl:value-of select="ir:attach($indent, $parent, $self)"/>
      </xsl:when>
      <xsl:otherwise>
        <xsl:variable name="kind" select="$spec/ir/node[@name = local-name(current())]"/>
        <xsl:variable name="own" select="tokenize(string($kind/@operands), ' ')"/>
        <xsl:variable name="operands" select="$spec/ir/operand"/>
        <xsl:variable name="local-type" select="if (@local) then ir:local-type(string(@local), $container) else ()"/>
        <xsl:variable name="type" select="           if (@type) then ir:value(@type, $container)           else if (self::local_get and exists($local-type)) then ir:type($local-type)           else if (self::call_intrinsic) then ir:type(ir:intrinsic-type(string(@intrinsic)))           else ()"/>
        <xsl:variable name="fields" select="           (for $attribute in @*[local-name() = $own][not(local-name() = ('tag', 'payload') and current()/self::i64_const)]            return ir:field($operands[@name = local-name($attribute)], ir:value($attribute, $container))),           (if ('variable' = $own and not(@variable) and exists($local-type)) then '.variable = ' || ir:type($local-type) else ()),           $type ! ('.type = ' || .),           self::i64_const/@tag ! ('.bits = ta_tag_prefix(' || ir:value(., $container) || ')' || (../@payload ! (' | (uint32_t)(' || ir:value(., $container) || ')'), '')[1])"/>
        <xsl:value-of select="$indent || 'uint32_t ' || $self || ' = ta_ir_add(ir, (ta_ir_node){.kind = TA_IR_' || upper-case(local-name()) ||           string-join($fields ! (', ' || .)) || ', .site = ' || $site || '});&#xA;'"/>
        <xsl:value-of select="ir:attach($indent, $parent, $self)"/>
        <xsl:apply-templates select="*" mode="tree">
          <xsl:with-param name="container" select="$container"/>
          <xsl:with-param name="indent" select="$indent"/>
          <xsl:with-param name="parent" select="$self"/>
        </xsl:apply-templates>
      </xsl:otherwise>
    </xsl:choose>
  </xsl:template>

  <xsl:template match="use" mode="tree">
    <xsl:param name="indent"/>
    <xsl:param name="parent"/>
    <xsl:value-of select="ir:attach($indent, $parent, 'parameters.' || @parameter)"/>
  </xsl:template>

  <xsl:template match="box" mode="tree">
    <xsl:param name="container"/>
    <xsl:param name="indent"/>
    <xsl:param name="parent"/>
    <xsl:apply-templates select="*" mode="tree">
      <xsl:with-param name="container" select="$container"/>
      <xsl:with-param name="indent" select="$indent"/>
    </xsl:apply-templates>
    <xsl:value-of select="ir:attach($indent, $parent, 'ta_ir_box(ir, ' || ir:variable(*, $container) || ', ' ||       (if ($container/self::fragment) then 'parameters.site' else '0') || ')')"/>
  </xsl:template>

  <!-- Its children, count times. -->
  <xsl:template match="repeat" mode="tree">
    <xsl:param name="container"/>
    <xsl:param name="indent"/>
    <xsl:param name="parent"/>
    <xsl:variable name="count" select="if (starts-with(@count, '$')) then 'parameters.' || substring(@count, 2) else string(@count)"/>
    <xsl:value-of select="$indent || 'for (uint32_t repeat = 0; repeat &lt; ' || $count || '; ++repeat) {&#xA;'"/>
    <xsl:apply-templates select="*" mode="tree">
      <xsl:with-param name="container" select="$container"/>
      <xsl:with-param name="indent" select="$indent || '    '"/>
      <xsl:with-param name="parent" select="$parent"/>
    </xsl:apply-templates>
    <xsl:value-of select="$indent || '}&#xA;'"/>
  </xsl:template>

  <!-- Its children when a flag parameter is set (when) or clear (unless). -->
  <xsl:template match="when | unless" mode="tree">
    <xsl:param name="container"/>
    <xsl:param name="indent"/>
    <xsl:param name="parent"/>
    <xsl:value-of select="$indent || 'if (' || (if (self::unless) then '!' else '') || 'parameters.' || @parameter || ') {&#xA;'"/>
    <xsl:apply-templates select="*" mode="tree">
      <xsl:with-param name="container" select="$container"/>
      <xsl:with-param name="indent" select="$indent || '    '"/>
      <xsl:with-param name="parent" select="$parent"/>
    </xsl:apply-templates>
    <xsl:value-of select="$indent || '}&#xA;'"/>
  </xsl:template>

  <!-- A run of count locals read in order from the first, each of the type. -->
  <xsl:template match="local_run" mode="tree">
    <xsl:param name="container"/>
    <xsl:param name="indent"/>
    <xsl:param name="parent"/>
    <xsl:variable name="count" select="if (starts-with(@count, '$')) then 'parameters.' || substring(@count, 2) else string(@count)"/>
    <xsl:variable name="self" select="ir:variable(., $container)"/>
    <xsl:value-of select="$indent || 'for (uint32_t run = 0; run &lt; ' || $count || '; ++run) {&#xA;' ||       $indent || '    uint32_t ' || $self || ' = ta_ir_add(ir, (ta_ir_node){.kind = TA_IR_LOCAL_GET, .index = ' || ir:value(@first, $container) ||       ' + run, .type = ' || ir:type(@type) || ', .site = ' || (if ($container/self::fragment) then 'parameters.site' else '0') || '});&#xA;' ||       ir:attach($indent || '    ', $parent, $self) || $indent || '}&#xA;'"/>
  </xsl:template>
</xsl:stylesheet>
