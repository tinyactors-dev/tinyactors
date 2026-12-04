<xsl:stylesheet version="3.0" xmlns:xsl="http://www.w3.org/1999/XSL/Transform">
  <xsl:output method="text"/>
  <!-- The compiler selects this loop only for a proven pure numeric reducer.
       Mixed values and holes resume the ordinary callback at the same index. -->
  <xsl:template name="numeric-fold">
    <xsl:variable name="reverse" select="@reverse = 'true'"/>
    <xsl:variable name="step" select="if ($reverse) then 'index--;' else 'index++;'"/>
    <xsl:variable name="within" select="if ($reverse) then 'index &gt;= 0' else 'index &lt; length'"/>
    <xsl:variable name="source" select="string-join((
      'function ' || @name || '(list:Array, callback:any, option:any, provided:boolean):any {',
      'const length = list.length; let index = ' || (if ($reverse) then 'length - 1;' else '0;'),
      'while (' || $within || ') {',
      'if (provided &amp;&amp; typeof option === &quot;number&quot;) {',
      'const span = numberSpan(list, index, ' || (if ($reverse) then 'true' else 'false') || ');',
      'if (span &gt; 0) { let total = Number(option);',
      (if ($reverse) then 'const stop = index-span; while (index &gt; stop) {'
       else 'const end = index+span; const stop = end &lt; length ? end : length; while (index &lt; stop) {'),
      'const element = Number(list[index]); total = numericReducer(total,element,index);', $step, '}',
      'option = total; continue; } }',
      'if (index in list) { const value = list[index];', visit, '}', $step,
      '}', finish, '}'), '&#10;')"/>
    <xsl:value-of select="'static const char ta_numeric_' || @name || '[] = {' || string-join(string-to-codepoints($source) ! string(.), ',') || ',0};&#10;'"/>
  </xsl:template>
  <xsl:template match="/tinyscript">
    <xsl:text>/* Private library source, compiled on demand with the ordinary TypeScript front end. */&#10;</xsl:text>
    <xsl:for-each select="array-visitors/method">
      <xsl:variable name="type" select="map {'array':'Array', 'dynamic':'any', 'number':'number', 'void':'void', 'boolean':'boolean'}(string(@result))"/>
      <xsl:variable name="source" select="string-join((
        'function ' || @name || '(list:Array, callback:any, option:any, provided:boolean):' || $type || ' {',
        'const length = list.length; requireCallable(callback);', initial,
        (if (@reverse = 'true') then 'for (let index=length-1; index&gt;=0; index--) {'
         else 'for (let index=0; index&lt;length; index++) {'),
        (if (@holes = 'visit') then () else 'if (!(index in list)) continue;'),
        'const value = list[index];', visit, '}', finish, '}'), '&#10;')"/>
      <xsl:value-of select="'static const char ta_lib_' || @name || '[] = {' || string-join(string-to-codepoints($source) ! string(.), ',') || ',0};&#10;'"/>
      <xsl:if test="@name = ('reduce', 'reduceRight')"><xsl:call-template name="numeric-fold"/></xsl:if>
    </xsl:for-each>
    <xsl:text>static const struct { const char *name, *source, *numeric; uint8_t result; } ta_array_visitors[] = {&#10;</xsl:text>
    <xsl:for-each select="array-visitors/method"><xsl:value-of select="'    { &quot;' || @name || '&quot;, ta_lib_' || @name || ', ' || (if (@name = ('reduce','reduceRight')) then 'ta_numeric_' || @name else 'NULL') || ', TA_' || upper-case(@result) || ' },&#10;'"/></xsl:for-each>
    <xsl:text>};&#10;enum { TA_ARRAY_VISITORS = sizeof ta_array_visitors / sizeof ta_array_visitors[0] };&#10;</xsl:text>
  </xsl:template>
</xsl:stylesheet>
