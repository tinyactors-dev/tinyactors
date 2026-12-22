<xsl:stylesheet xmlns:xsl="http://www.w3.org/1999/XSL/Transform" xmlns:xs="http://www.w3.org/2001/XMLSchema" xmlns:rw="urn:tinyscript:ir-rewrite" version="3.0">
  <!-- Generated local IR rewrite rules (docs/ir.md): compiles /tinyscript/ir/rewrites from
       spec/tinyscript.xml into a bottom-up switch in build/ir-rewrite.inc. -->
  <xsl:output method="text"/>

  <xsl:function name="rw:upper" as="xs:string">
    <xsl:param name="name" as="xs:string"/>
    <xsl:sequence select="upper-case(translate($name, '.-', '__'))"/>
  </xsl:function>

  <xsl:function name="rw:var" as="xs:string">
    <xsl:param name="prefix" as="xs:string"/>
    <xsl:param name="index" as="xs:integer"/>
    <xsl:sequence select="$prefix || '_' || string($index)"/>
  </xsl:function>

  <xsl:template name="emit-match">
    <xsl:param name="pattern" as="element()"/>
    <xsl:param name="nodeVar" as="xs:string"/>
    <xsl:param name="indent" as="xs:string"/>
    <xsl:param name="depth" as="xs:integer"/>
    <xsl:param name="rule" as="element(rewrite)"/>
    <xsl:param name="isRoot" as="xs:boolean"/>

    <xsl:variable name="conds" as="xs:string*">
      <xsl:if test="not($isRoot) and $pattern/@kind">
        <xsl:sequence select="'ir->nodes[' || $nodeVar || '].kind == TA_IR_' || rw:upper($pattern/@kind)"/>
      </xsl:if>
      <xsl:if test="$pattern/@opcode">
        <xsl:sequence select="'ir->nodes[' || $nodeVar || '].opcode == TA_IR_OP_' || rw:upper($pattern/@opcode)"/>
      </xsl:if>
      <xsl:if test="$pattern/@intrinsic">
        <xsl:sequence select="'ir->nodes[' || $nodeVar || '].index == TA_INTRINSIC_' || rw:upper($pattern/@intrinsic)"/>
      </xsl:if>
      <xsl:if test="$pattern/@type">
        <xsl:sequence select="'ir->nodes[' || $nodeVar || '].type == TA_' || rw:upper($pattern/@type)"/>
      </xsl:if>
      <xsl:if test="$pattern/@pure = 'true'">
        <xsl:sequence select="'ta_ir_is_pure(ir, ' || $nodeVar || ')'"/>
      </xsl:if>
    </xsl:variable>

    <xsl:variable name="innerIndent" select="if (exists($conds)) then ($indent || '    ') else $indent"/>
    <xsl:if test="exists($conds)">
      <xsl:value-of select="$indent || 'if (' || string-join($conds, ' &amp;&amp; ') || ') {&#xA;'"/>
    </xsl:if>
    <xsl:if test="$pattern/@bind">
      <xsl:value-of select="$innerIndent || 'uint32_t b_' || $pattern/@bind || ' = ' || $nodeVar || ';&#xA;'"/>
    </xsl:if>

    <xsl:choose>
      <xsl:when test="exists($pattern/child)">
        <xsl:variable name="count" select="count($pattern/child)"/>
        <xsl:for-each select="$pattern/child">
          <xsl:variable name="i" select="position()"/>
          <xsl:variable name="cvar" select="'c' || string($depth) || '_' || string($i)"/>
          <xsl:choose>
            <xsl:when test="$i = 1">
              <xsl:value-of select="$innerIndent || 'uint32_t ' || $cvar || ' = ir->nodes[' || $nodeVar || '].first;&#xA;'"/>
            </xsl:when>
            <xsl:otherwise>
              <xsl:variable name="prev" select="'c' || string($depth) || '_' || string($i - 1)"/>
              <xsl:value-of select="$innerIndent || 'uint32_t ' || $cvar || ' = ' || $prev || ' ? ir->nodes[' || $prev || '].next : 0;&#xA;'"/>
            </xsl:otherwise>
          </xsl:choose>
        </xsl:for-each>
        <xsl:variable name="lastVar" select="'c' || string($depth) || '_' || string($count)"/>
        <xsl:value-of select="$innerIndent || 'if (' || $lastVar || ' != 0 &amp;&amp; ir->nodes[' || $lastVar || '].next == 0) {&#xA;'"/>
        <xsl:call-template name="emit-children">
          <xsl:with-param name="children" select="$pattern/child"/>
          <xsl:with-param name="index" select="1"/>
          <xsl:with-param name="indent" select="$innerIndent || '    '"/>
          <xsl:with-param name="depth" select="$depth"/>
          <xsl:with-param name="rule" select="$rule"/>
        </xsl:call-template>
        <xsl:value-of select="$innerIndent || '}&#xA;'"/>
      </xsl:when>
      <xsl:otherwise>
        <xsl:call-template name="emit-replace">
          <xsl:with-param name="rule" select="$rule"/>
          <xsl:with-param name="indent" select="$innerIndent"/>
        </xsl:call-template>
      </xsl:otherwise>
    </xsl:choose>

    <xsl:if test="exists($conds)">
      <xsl:value-of select="$indent || '}&#xA;'"/>
    </xsl:if>
  </xsl:template>

  <xsl:template name="emit-children">
    <xsl:param name="children" as="element(child)*"/>
    <xsl:param name="index" as="xs:integer"/>
    <xsl:param name="indent" as="xs:string"/>
    <xsl:param name="depth" as="xs:integer"/>
    <xsl:param name="rule" as="element(rewrite)"/>

    <xsl:variable name="child" select="$children[$index]"/>
    <xsl:variable name="cvar" select="'c' || string($depth) || '_' || string($index)"/>
    <xsl:choose>
      <xsl:when test="$index = count($children)">
        <xsl:call-template name="emit-match">
          <xsl:with-param name="pattern" select="$child"/>
          <xsl:with-param name="nodeVar" select="$cvar"/>
          <xsl:with-param name="indent" select="$indent"/>
          <xsl:with-param name="depth" select="$depth + 1"/>
          <xsl:with-param name="rule" select="$rule"/>
          <xsl:with-param name="isRoot" select="false()"/>
        </xsl:call-template>
      </xsl:when>
      <xsl:otherwise>
        <!-- For multi-child patterns, check non-last child's predicates and nested children before moving to next sibling. -->
        <xsl:call-template name="emit-sibling-prefix">
          <xsl:with-param name="pattern" select="$child"/>
          <xsl:with-param name="nodeVar" select="$cvar"/>
          <xsl:with-param name="indent" select="$indent"/>
          <xsl:with-param name="depth" select="$depth * 10 + $index"/>
          <xsl:with-param name="restChildren" select="$children"/>
          <xsl:with-param name="nextIndex" select="$index + 1"/>
          <xsl:with-param name="parentDepth" select="$depth"/>
          <xsl:with-param name="rule" select="$rule"/>
        </xsl:call-template>
      </xsl:otherwise>
    </xsl:choose>
  </xsl:template>

  <xsl:template name="emit-sibling-prefix">
    <xsl:param name="pattern" as="element()"/>
    <xsl:param name="nodeVar" as="xs:string"/>
    <xsl:param name="indent" as="xs:string"/>
    <xsl:param name="depth" as="xs:integer"/>
    <xsl:param name="restChildren" as="element(child)*"/>
    <xsl:param name="nextIndex" as="xs:integer"/>
    <xsl:param name="parentDepth" as="xs:integer"/>
    <xsl:param name="rule" as="element(rewrite)"/>

    <xsl:variable name="conds" as="xs:string*">
      <xsl:if test="$pattern/@kind">
        <xsl:sequence select="'ir->nodes[' || $nodeVar || '].kind == TA_IR_' || rw:upper($pattern/@kind)"/>
      </xsl:if>
      <xsl:if test="$pattern/@opcode">
        <xsl:sequence select="'ir->nodes[' || $nodeVar || '].opcode == TA_IR_OP_' || rw:upper($pattern/@opcode)"/>
      </xsl:if>
      <xsl:if test="$pattern/@intrinsic">
        <xsl:sequence select="'ir->nodes[' || $nodeVar || '].index == TA_INTRINSIC_' || rw:upper($pattern/@intrinsic)"/>
      </xsl:if>
      <xsl:if test="$pattern/@type">
        <xsl:sequence select="'ir->nodes[' || $nodeVar || '].type == TA_' || rw:upper($pattern/@type)"/>
      </xsl:if>
      <xsl:if test="$pattern/@pure = 'true'">
        <xsl:sequence select="'ta_ir_is_pure(ir, ' || $nodeVar || ')'"/>
      </xsl:if>
    </xsl:variable>

    <xsl:variable name="innerIndent" select="if (exists($conds)) then ($indent || '    ') else $indent"/>
    <xsl:if test="exists($conds)">
      <xsl:value-of select="$indent || 'if (' || string-join($conds, ' &amp;&amp; ') || ') {&#xA;'"/>
    </xsl:if>
    <xsl:if test="$pattern/@bind">
      <xsl:value-of select="$innerIndent || 'uint32_t b_' || $pattern/@bind || ' = ' || $nodeVar || ';&#xA;'"/>
    </xsl:if>

    <xsl:choose>
      <xsl:when test="exists($pattern/child)">
        <xsl:variable name="count" select="count($pattern/child)"/>
        <xsl:for-each select="$pattern/child">
          <xsl:variable name="i" select="position()"/>
          <xsl:variable name="cvar" select="'s' || string($depth) || '_' || string($i)"/>
          <xsl:choose>
            <xsl:when test="$i = 1">
              <xsl:value-of select="$innerIndent || 'uint32_t ' || $cvar || ' = ir->nodes[' || $nodeVar || '].first;&#xA;'"/>
            </xsl:when>
            <xsl:otherwise>
              <xsl:variable name="prev" select="'s' || string($depth) || '_' || string($i - 1)"/>
              <xsl:value-of select="$innerIndent || 'uint32_t ' || $cvar || ' = ' || $prev || ' ? ir->nodes[' || $prev || '].next : 0;&#xA;'"/>
            </xsl:otherwise>
          </xsl:choose>
        </xsl:for-each>
        <xsl:variable name="lastVar" select="'s' || string($depth) || '_' || string($count)"/>
        <xsl:value-of select="$innerIndent || 'if (' || $lastVar || ' != 0 &amp;&amp; ir->nodes[' || $lastVar || '].next == 0) {&#xA;'"/>
        <xsl:call-template name="emit-nested-leaf">
          <xsl:with-param name="children" select="$pattern/child"/>
          <xsl:with-param name="index" select="1"/>
          <xsl:with-param name="indent" select="$innerIndent || '    '"/>
          <xsl:with-param name="depth" select="$depth"/>
          <xsl:with-param name="restChildren" select="$restChildren"/>
          <xsl:with-param name="nextIndex" select="$nextIndex"/>
          <xsl:with-param name="parentDepth" select="$parentDepth"/>
          <xsl:with-param name="rule" select="$rule"/>
        </xsl:call-template>
        <xsl:value-of select="$innerIndent || '}&#xA;'"/>
      </xsl:when>
      <xsl:otherwise>
        <xsl:call-template name="emit-children">
          <xsl:with-param name="children" select="$restChildren"/>
          <xsl:with-param name="index" select="$nextIndex"/>
          <xsl:with-param name="indent" select="$innerIndent"/>
          <xsl:with-param name="depth" select="$parentDepth"/>
          <xsl:with-param name="rule" select="$rule"/>
        </xsl:call-template>
      </xsl:otherwise>
    </xsl:choose>

    <xsl:if test="exists($conds)">
      <xsl:value-of select="$indent || '}&#xA;'"/>
    </xsl:if>
  </xsl:template>

  <xsl:template name="emit-nested-leaf">
    <xsl:param name="children" as="element(child)*"/>
    <xsl:param name="index" as="xs:integer"/>
    <xsl:param name="indent" as="xs:string"/>
    <xsl:param name="depth" as="xs:integer"/>
    <xsl:param name="restChildren" as="element(child)*"/>
    <xsl:param name="nextIndex" as="xs:integer"/>
    <xsl:param name="parentDepth" as="xs:integer"/>
    <xsl:param name="rule" as="element(rewrite)"/>

    <xsl:variable name="child" select="$children[$index]"/>
    <xsl:variable name="cvar" select="'s' || string($depth) || '_' || string($index)"/>
    <xsl:variable name="conds" as="xs:string*">
      <xsl:if test="$child/@kind">
        <xsl:sequence select="'ir->nodes[' || $cvar || '].kind == TA_IR_' || rw:upper($child/@kind)"/>
      </xsl:if>
      <xsl:if test="$child/@opcode">
        <xsl:sequence select="'ir->nodes[' || $cvar || '].opcode == TA_IR_OP_' || rw:upper($child/@opcode)"/>
      </xsl:if>
      <xsl:if test="$child/@intrinsic">
        <xsl:sequence select="'ir->nodes[' || $cvar || '].index == TA_INTRINSIC_' || rw:upper($child/@intrinsic)"/>
      </xsl:if>
      <xsl:if test="$child/@type">
        <xsl:sequence select="'ir->nodes[' || $cvar || '].type == TA_' || rw:upper($child/@type)"/>
      </xsl:if>
      <xsl:if test="$child/@pure = 'true'">
        <xsl:sequence select="'ta_ir_is_pure(ir, ' || $cvar || ')'"/>
      </xsl:if>
    </xsl:variable>

    <xsl:variable name="innerIndent" select="if (exists($conds)) then ($indent || '    ') else $indent"/>
    <xsl:if test="exists($conds)">
      <xsl:value-of select="$indent || 'if (' || string-join($conds, ' &amp;&amp; ') || ') {&#xA;'"/>
    </xsl:if>
    <xsl:if test="$child/@bind">
      <xsl:value-of select="$innerIndent || 'uint32_t b_' || $child/@bind || ' = ' || $cvar || ';&#xA;'"/>
    </xsl:if>

    <xsl:choose>
      <xsl:when test="$index &lt; count($children)">
        <xsl:call-template name="emit-nested-leaf">
          <xsl:with-param name="children" select="$children"/>
          <xsl:with-param name="index" select="$index + 1"/>
          <xsl:with-param name="indent" select="$innerIndent"/>
          <xsl:with-param name="depth" select="$depth"/>
          <xsl:with-param name="restChildren" select="$restChildren"/>
          <xsl:with-param name="nextIndex" select="$nextIndex"/>
          <xsl:with-param name="parentDepth" select="$parentDepth"/>
          <xsl:with-param name="rule" select="$rule"/>
        </xsl:call-template>
      </xsl:when>
      <xsl:otherwise>
        <xsl:call-template name="emit-children">
          <xsl:with-param name="children" select="$restChildren"/>
          <xsl:with-param name="index" select="$nextIndex"/>
          <xsl:with-param name="indent" select="$innerIndent"/>
          <xsl:with-param name="depth" select="$parentDepth"/>
          <xsl:with-param name="rule" select="$rule"/>
        </xsl:call-template>
      </xsl:otherwise>
    </xsl:choose>

    <xsl:if test="exists($conds)">
      <xsl:value-of select="$indent || '}&#xA;'"/>
    </xsl:if>
  </xsl:template>

  <xsl:template name="emit-replace">
    <xsl:param name="rule" as="element(rewrite)"/>
    <xsl:param name="indent" as="xs:string"/>
    <xsl:variable name="rep" select="$rule/replace"/>
    <xsl:choose>
      <xsl:when test="$rep/@splice">
        <xsl:value-of select="$indent || 'uint32_t replaced = ta_ir_rewrite_splice(ir, node, b_' || $rep/@splice || ');&#xA;'"/>
        <xsl:value-of select="$indent || 'if (replaced != 0) return replaced;&#xA;'"/>
      </xsl:when>
      <xsl:otherwise>
        <xsl:variable name="args" select="tokenize(normalize-space(string($rep/@args)), ' ')[. != '']"/>
        <xsl:variable name="init" select="string-join(for $a in $args return 'b_' || $a, ', ')"/>
        <xsl:value-of select="$indent || 'ta_ir_match matched = {{' || $init || '}, ' || string(count($args)) || 'u};&#xA;'"/>
        <xsl:value-of select="$indent || 'uint32_t replaced = ' || $rep/@call || '(ir, node, &amp;matched);&#xA;'"/>
        <xsl:value-of select="$indent || 'if (replaced != 0) return replaced;&#xA;'"/>
      </xsl:otherwise>
    </xsl:choose>
  </xsl:template>

  <xsl:template match="/tinyscript">
    <xsl:text>/* Generated from spec/tinyscript.xml by spec/ir-rewrite.xsl. Do not edit. */
</xsl:text>
    <xsl:text>enum { TA_IR_REWRITE_RULE_COUNT = </xsl:text>
    <xsl:value-of select="count(ir/rewrites/rewrite)"/>
    <xsl:text> };

</xsl:text>
    <xsl:text>static uint32_t ta_ir_rewrite_node(ta_ir *ir, uint32_t node)
{
</xsl:text>
    <xsl:text>    switch (ir-&gt;nodes[node].kind) {
</xsl:text>
    <xsl:for-each-group select="ir/rewrites/rewrite" group-by="match/@kind">
      <xsl:text>    case TA_IR_</xsl:text>
      <xsl:value-of select="rw:upper(current-grouping-key())"/>
      <xsl:text>:
</xsl:text>
      <xsl:for-each select="current-group()">
        <xsl:text>        /* </xsl:text>
        <xsl:value-of select="@name"/>
        <xsl:text> */
</xsl:text>
        <xsl:text>        {
</xsl:text>
        <xsl:call-template name="emit-match">
          <xsl:with-param name="pattern" select="match"/>
          <xsl:with-param name="nodeVar" select="'node'"/>
          <xsl:with-param name="indent" select="'            '"/>
          <xsl:with-param name="depth" select="0"/>
          <xsl:with-param name="rule" select="."/>
          <xsl:with-param name="isRoot" select="true()"/>
        </xsl:call-template>
        <xsl:text>        }
</xsl:text>
      </xsl:for-each>
      <xsl:text>        return 0;
</xsl:text>
    </xsl:for-each-group>
    <xsl:text>    default: return 0;
</xsl:text>
    <xsl:text>    }
}
</xsl:text>
  </xsl:template>
</xsl:stylesheet>
