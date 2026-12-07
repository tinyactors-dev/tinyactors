<xsl:stylesheet xmlns:xsl="http://www.w3.org/1999/XSL/Transform" version="3.0">
  <xsl:output method="text"/>
  <xsl:template match="/tinyscript">
    <xsl:text>/* Private library source, compiled on demand with the ordinary TypeScript front end. */
</xsl:text>
    <xsl:value-of select="'static const char ta_species_result[] = {' || string-join(string-to-codepoints(array-visitors/species) ! string(.), ',') || ',0};&#xA;'"/>
    <!-- Members whose loop needs more than one visit per element (flatMap, a comparator sort, Array.from with a
           mapping function, groupBy, toLocaleString) run whole bodies in a wider visitor, which a program links only
           when it names one of them. Its sixth parameter marks the wider signature for the native dispatch. -->
    <!-- The String methods (contiguous modes) share RequireObjectCoercible(this). -->
    <xsl:variable name="strings" select="array-visitors/method[@direct = 'false'][not(@lowered = 'true')][starts-with(@path, 'String.')] ! (count(preceding-sibling::method) + 1)"/>
    <xsl:variable name="receiver" select="if (exists($strings)) then 'if (mode >= ' || min($strings) || ' &amp;&amp; mode &lt;= ' || max($strings) || ' &amp;&amp; (list === null || list === undefined)) throw new TypeError(&quot;String.prototype method called on null or undefined&quot;);' else ()"/>
    <!-- A String method's body is a function of its own, which the visitor calls: each is parsed apart, after
         the visitor, so no parse holds all of them at once. -->
    <xsl:variable name="separate" select="array-visitors/method[@direct = 'false'][not(@lowered = 'true')][starts-with(@path, 'String.') or starts-with(@path, 'Number.') or starts-with(@path, 'Math.') or starts-with(@path, 'JSON.') or @path = ('Array.indexOf', 'Array.lastIndexOf') or (matches(@path, '^(Map|Set)\.') and starts-with(@native, 'PROTO_'))]"/>
    <xsl:variable name="wide" select="string-join(('function visit(list:any,callback:any,option:any,provided:boolean,mode:number,wide:boolean):any {', $receiver, array-visitors/method[@direct = 'false'][not(@lowered = 'true')] ! ('if (mode === ' || (count(preceding-sibling::method)+1) || ') ' || (if (. intersect $separate) then 'return ' || @name || '(list, callback, option);' else '{&#xA;' || string(body) || '&#xA;}')), 'return undefined;', '}'), '&#xA;')"/>
    <xsl:value-of select="'static const char ta_wide_visitors[] = {' || string-join(string-to-codepoints($wide) ! string(.), ',') || ',0};&#xA;'"/>
    <xsl:text>static const struct { const char *name; bool numeric; } ta_array_visitors[] = {
</xsl:text>
    <xsl:for-each select="array-visitors/method[not(@direct = 'false')]"><xsl:value-of select="'    { &quot;' || @name || '&quot;, ' || (if (@name = ('reduce', 'reduceRight')) then 'true' else 'false') || ' },&#xA;'"/></xsl:for-each>
    <xsl:text>};
enum { TA_ARRAY_VISITORS = sizeof ta_array_visitors / sizeof ta_array_visitors[0] };
</xsl:text>
    <!-- The compiler links the wider visitor only into a program that names one of these. A JSON member is
         named by its method (jsonParse), so a program that reads Date.parse or another .parse links none of it. -->
    <xsl:variable name="wide-names" select="distinct-values(array-visitors/method[@direct = 'false'][not(@lowered = 'true')] ! ((if (starts-with(@path, 'JSON.')) then () else substring-after(@path, '.'))[. != ''], string(@name))[1])"/>
    <xsl:value-of select="'static const char *const ta_wide_visitor_names[] = { ' || string-join($wide-names ! ('&quot;' || . || '&quot;'), ', ') || ' };&#xA;enum { TA_WIDE_VISITOR_NAMES = sizeof ta_wide_visitor_names / sizeof ta_wide_visitor_names[0], TA_WIDE_VISITOR_LENGTHS = ' || string-join(distinct-values($wide-names ! string-length(.)) ! ('(1u &lt;&lt; ' || . || ')'), ' | ') || ' };&#xA;'"/>
    <!-- A lowered member is a native function's guest half: a function of its own, which the compiler links
         only into a program whose call can reach it (lower-builtin.c, d-library-bodies). -->
    <xsl:variable name="lowered" select="(array-visitors/method[@lowered = 'true'], $separate)"/>
    <xsl:for-each select="$lowered"><xsl:variable name="source" select="(if (helpers) then string(helpers) || '&#xA;' else '') || 'function ' || @name || '(list:any, callback:any, option:any):any {&#xA;' || string(body) || '&#xA;return undefined;&#xA;}'"/><xsl:value-of select="'static const char ta_lowered_' || @name || '[] = {' || string-join(string-to-codepoints($source) ! string(.), ',') || ',0};&#xA;'"/></xsl:for-each>
    <!-- A lowered member the wider visitor calls by its name is linked with that visitor, as its body where the
         program names a member that reaches it (a name that starts with member: replace reaches @@replace, and
         replaceAll does too) and as its stub elsewhere: a call through a computed key the program never names, which
         the library image's visitor runs (library_visit). search's stub throws: its body makes a regexp, which a
         linked image cannot hold; a lowered body's has no mode of the visitor to pass. -->
    <xsl:for-each select="$lowered[contains($wide, @name || '(')]"><xsl:variable name="member" select="if (contains(@path, '@@')) then substring-after(@path, '@@') else substring-after(@path, '.')"/><xsl:variable name="source" select="'function ' || @name || '(list:any, callback:any, option:any):any {&#xA;' || (if (not(@lowered = 'true') and $member != 'search') then 'return libraryVisit(list, callback, option, ' || (count(preceding-sibling::method) + 1) || ');' else 'throw new TypeError(&quot;' || $member || ': an object argument is converted only in a program that names ' || $member || '&quot;);') || '&#xA;}'"/><xsl:value-of select="'static const char ta_stub_' || @name || '[] = {' || string-join(string-to-codepoints($source) ! string(.), ',') || ',0};&#xA;'"/></xsl:for-each>
    <xsl:value-of select="'static const struct { const char *name, *source, *member, *stub; bool wide; } ta_lowered_visitors[] = {&#xA;' || string-join($lowered ! ('    { &quot;' || @name || '&quot;, ta_lowered_' || @name || ', ' || (if (contains($wide, @name || '(')) then '&quot;' || (if (contains(@path, '@@')) then substring-after(@path, '@@') else if (starts-with(@path, 'JSON.')) then string(@name) else substring-after(@path, '.')) || '&quot;, ta_stub_' || @name || ', true' else 'NULL, NULL, false') || ' },&#xA;'), '') || '};&#xA;enum { ' || string-join($lowered ! ('TA_LOWERED_' || upper-case(@name) || ' = ' || (position() - 1)), ', ') || ', TA_LOWERED_COUNT = ' || count($lowered) || ' };&#xA;'"/>
  </xsl:template>
</xsl:stylesheet>
