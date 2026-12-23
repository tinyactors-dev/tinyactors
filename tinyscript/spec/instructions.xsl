<xsl:stylesheet xmlns:xsl="http://www.w3.org/1999/XSL/Transform" xmlns:xs="http://www.w3.org/2001/XMLSchema" xmlns:wasm="urn:tinyscript:wasm" version="3.0">
  <xsl:function name="wasm:type" as="xs:string">
    <xsl:param name="name" as="xs:string"/>
    <xsl:sequence select="map { 'i32': 'TA_BOOLEAN', 'i64': 'TA_I64', 'f32': 'TA_F32', 'f64': 'TA_NUMBER', 'void': 'TA_VOID' }($name)"/>
  </xsl:function>
  <xsl:function name="wasm:member-name" as="xs:string">
    <xsl:param name="path" as="xs:string"/>
    <xsl:variable name="key" select="substring-after($path, '.')"/>
    <xsl:sequence select="if (starts-with($key, '@@')) then '[Symbol.' || substring($key, 3) || ']' else $key"/>
  </xsl:function>
  <xsl:function name="wasm:static-path" as="xs:string">
    <!-- A static member's path without the _static the web catalog names statics with (URL.parse_static). -->
    <xsl:param name="path" as="xs:string"/>
    <xsl:sequence select="replace($path, '_static$', '')"/>
  </xsl:function>
  <xsl:function name="wasm:opcode" as="xs:string">
    <!-- An opcode's constant: a WebAssembly instruction's TA_OP_ name, or a pseudo-opcode's TA_ name. -->
    <xsl:param name="name" as="xs:string"/>
    <xsl:param name="instructions" as="xs:string*"/>
    <xsl:sequence select="if ($name = $instructions) then 'TA_OP_' || upper-case(translate($name, '.', '_')) else 'TA_' || upper-case($name)"/>
  </xsl:function>
  <xsl:function name="wasm:symbol" as="xs:string">
    <!-- An operator's grammar symbol, spelled as tools/grammar-symbols.xq spells it: a word as the grammar's keyword, division as Div (the token the grammar tells from a regular expression), punctuation as TOKEN_ and a word per character. -->
    <xsl:param name="text" as="xs:string"/>
    <xsl:variable name="words" select="map { '=': 'EQUALS', '+': 'PLUS', '-': 'MINUS', '*': 'ASTERISK', '/': 'SLASH', '%': 'PERCENT', '!': 'EXCLAMATION', '~': 'TILDE', '?': 'QUESTION', '&amp;': 'AMPERSAND', '|': 'BAR', '^': 'CARET', '&lt;': 'LESS', '>': 'GREATER' }"/>
    <xsl:sequence select="if ($text = '/') then 'TA_GRAMMAR_Div' else if (matches($text, '^[a-z]+$')) then 'TA_GRAMMAR_kw_' || $text else 'TA_GRAMMAR_TOKEN_' || string-join(string-to-codepoints($text) ! $words(codepoints-to-string(.)), '_')"/>
  </xsl:function>
  <xsl:output method="text"/>
  <xsl:template match="/tinyscript">
    <xsl:text>/* Generated from spec/tinyscript.xml. */
#include "grammar-symbols.h"
enum ta_operand { TA_NONE, TA_INDEX, TA_SIGNED, TA_SIGNED64, TA_SINGLE, TA_DOUBLE, TA_BLOCK, TA_MEMORY, TA_INDIRECT, TA_HANDLERS, TA_LABELS };
enum ta_opcode {
</xsl:text>
    <xsl:for-each select="instructions/instruction">
      <xsl:value-of select="'    TA_OP_' || upper-case(translate(@name, '.', '_')) || ' = ' || xs:integer(@code) || ',&#xA;'"/>
    </xsl:for-each>
    <xsl:for-each select="instructions/pseudo-instruction">
      <xsl:value-of select="'    TA_' || upper-case(@name) || ' = ' || xs:integer(@code) || ',&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
static const struct { const char *name; uint8_t operand, scalar_arity; } ta_instructions[256] = {
</xsl:text>
    <xsl:for-each select="instructions/instruction">
      <xsl:value-of select="'    [' || @code || '] = { &quot;' || @name || '&quot;, TA_' || upper-case(@operand) || ', ' || (if (@operand = 'memory' and contains(@name, '.load')) then 1 else (@arity, 0)[1]) || ' },&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
    <xsl:text>static const struct { uint8_t lane, align; bool sign_extend; } ta_memory_ops[] = {
</xsl:text>
    <xsl:for-each select="instructions/instruction[@operand='memory']">
      <xsl:value-of select="'    [' || @code || ' - TA_OP_I32_LOAD] = {' || wasm:type(string(@lane)) || ', ' || @align || ', ' || ends-with(@name,'_s') || '},&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
    <xsl:text>static const struct { const char *name; uint64_t bits; } ta_number_constants[] = {
</xsl:text>
    <xsl:for-each select="number-members/constant"><xsl:value-of select="'    { &quot;' || @name || '&quot;, UINT64_C(0x' || @bits || ') },&#xA;'"/></xsl:for-each>
    <xsl:text>};
enum ta_number_predicate {
</xsl:text>
    <xsl:for-each select="number-members/method[@implementation='predicate']"><xsl:value-of select="'    TA_NUMBER_' || upper-case(@name) || ',&#xA;'"/></xsl:for-each>
    <xsl:text>};
static const char *const ta_number_predicates[] = {
</xsl:text>
    <xsl:for-each select="number-members/method[@implementation='predicate']"><xsl:value-of select="'    [TA_NUMBER_' || upper-case(@name) || '] = &quot;' || @name || '&quot;,&#xA;'"/></xsl:for-each>
    <xsl:text>};
</xsl:text>
    <xsl:text>static const struct { const char *name; double value; uint8_t length; uint8_t units[16]; } ta_math_constants[] = {
</xsl:text>
    <xsl:for-each select="math-members/constant"><xsl:value-of select="'    { &quot;' || @name || '&quot;, ' || @value || ', ' || (2 * string-length(@name)) || ', {' || string-join(string-to-codepoints(@name) ! (string(.) || ', 0'), ', ') || '} },&#xA;'"/></xsl:for-each>
    <xsl:text>};
enum ta_math_kind { TA_MATH_UNARY, TA_MATH_FOLD, TA_MATH_WORD, TA_MATH_HOST };
static const struct { const char *name; uint8_t kind; uint8_t opcode; } ta_math_methods[] = {
</xsl:text>
    <xsl:for-each select="math-members/method[@implementation=('unary','fold','word','host')]"><xsl:value-of select="'    { &quot;' || @name || '&quot;, TA_MATH_' || upper-case(@implementation) || ', ' || (if (@opcode) then 'TA_OP_' || upper-case(translate(@opcode, '.', '_')) else '0') || ' },&#xA;'"/></xsl:for-each>
    <xsl:text>};
</xsl:text>
    <xsl:text>static const struct { uint8_t length; uint8_t units[18]; } ta_name_atoms[TA_NAME_COUNT] = {
</xsl:text>
    <xsl:for-each select="type-names/atom">
      <xsl:value-of select="'    [TA_NAME_' || upper-case(@name) || '] = {' || (2 * string-length(@name)) || ', {' || string-join(string-to-codepoints(@name) ! (string(.) || ', 0'), ', ') || '}},&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
static const uint8_t ta_type_atoms[256] = {
</xsl:text>
    <xsl:for-each select="type-names/atom[@kinds]">
      <xsl:variable name="atom" select="upper-case(@name)"/>
      <xsl:for-each select="tokenize(@kinds, ' ')"><xsl:value-of select="'    [TA_' || upper-case(.) || '] = TA_NAME_' || $atom || ' + 1,&#xA;'"/></xsl:for-each>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
    <xsl:text>static const struct { const char *name; uint8_t type; } ta_global_names[] = {
</xsl:text>
    <xsl:for-each select="features/feature[@global-type and @status != 'planned' and not(@native-length or @realm-namespace)]">
      <xsl:value-of select="'    { &quot;' || @name || '&quot;, TA_NAME_' || upper-case(@global-type) || ' },&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
    <xsl:text>static const char *const ta_planned_globals[] = {
</xsl:text>
    <xsl:for-each select="features/feature[@global-type and @status = 'planned']">
      <xsl:value-of select="'    &quot;' || @name || '&quot;,&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
    <xsl:text>enum ta_error_kind { TA_ERROR_NONE,
</xsl:text>
    <xsl:for-each select="features/feature[@error-kind]">
      <xsl:value-of select="'    TA_ERROR_' || upper-case(@name) || ' = ' || @error-kind || ',&#xA;'"/>
    </xsl:for-each>
    <xsl:text>    TA_ERROR_COUNT = </xsl:text><xsl:value-of select="count(features/feature[@error-kind]) + 1"/><xsl:text> };
static const struct { const char *name; uint8_t length; uint8_t units[</xsl:text>
    <xsl:value-of select="2 * max(features/feature[@error-kind]/@name ! string-length(.))"/>
    <xsl:text>]; } ta_error_names[TA_ERROR_COUNT] = {
</xsl:text>
    <xsl:for-each select="features/feature[@error-kind]">
      <xsl:value-of select="'    [' || @error-kind || '] = { &quot;' || @name || '&quot;, ' || (2 * string-length(@name)) || ', {' || string-join(string-to-codepoints(@name) ! (string(.) || ', 0'), ', ') || '}},&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
    <xsl:text>enum ta_native_id { TA_NATIVE_INVALID = 0,
</xsl:text>
    <xsl:variable name="callable-methods" select="(wasm-intrinsics/intrinsic[@function-length][starts-with(@member, 'String.')], wasm-intrinsics/intrinsic[@function-length][not(starts-with(@member, 'String.') or starts-with(@member, 'Array.'))], wasm-intrinsics/intrinsic[@function-length][starts-with(@member, 'Array.')], native-methods/method)"/>
    <xsl:variable name="global-functions" select="features/feature[@native-length]"/>
    <xsl:variable name="static-functions" select="member-coverage/member[@static-length]"/>
    <xsl:variable name="prototype-functions" select="member-coverage/member[@prototype-length]"/>
    <xsl:for-each select="native-abi/entry">
      <xsl:value-of select="'    TA_NATIVE_' || @name || ' = ' || @id || ',&#xA;'"/>
    </xsl:for-each>
    <xsl:variable name="accessors" select="member-coverage/member/(@getter-name | @setter-name)"/>
    <xsl:text>    TA_NATIVE_COUNT };
/* A native: its name, as text and as UTF-16 units, its arity, its intrinsic, its result kind and its
 * owner. Only native.c reads the table: another file calls ta_native_method_at, so the table, static
 * in this header, is in native.o alone. */
typedef struct { const char *name; uint8_t length; uint8_t units[</xsl:text>
    <xsl:value-of select="2 * max(($accessors ! string-length(.), object-prototype/method/@name ! string-length(.), $callable-methods/@member ! string-length(wasm:member-name(.)), $global-functions/@name ! string-length(.), ($static-functions, $prototype-functions)/@path ! string-length(wasm:member-name(.)), native-methods/intrinsic-object/@function-name ! string-length(.)))"/>
    <xsl:text>]; uint8_t arity; uint16_t intrinsic; uint8_t result; uint16_t owner; } ta_native_method;
const ta_native_method *ta_native_method_at(uint32_t id); /* native.c */
static const ta_native_method ta_native_methods[TA_NATIVE_COUNT] = {
</xsl:text>
    <xsl:for-each select="object-prototype/method">
      <xsl:value-of select="'    [' || @id || '] = { &quot;' || @name || '&quot;, ' || (2 * string-length(@name)) || ', {' || string-join(string-to-codepoints(@name) ! (string(.) || ', 0'), ', ') || '}, ' || (if (@name=('hasOwnProperty','isPrototypeOf','propertyIsEnumerable')) then '1' else '0') || ', 0, 0, TA_RECORD },&#xA;'"/>
    </xsl:for-each>
    <xsl:for-each select="$callable-methods">
      <xsl:variable name="name" select="wasm:member-name(@member)"/>
      <xsl:value-of select="'    [TA_NATIVE_' || upper-case(@name) || '] = { &quot;' || $name || '&quot;, ' || (2 * string-length($name)) || ', {' || string-join(string-to-codepoints($name) ! (string(.) || ', 0'), ', ') || '}, ' || @function-length || ', ' || (if (@id) then @id else 0) || ', TA_' || upper-case(@result-kind) || ', TA_' || upper-case(replace(substring-before(@member, '.'), '^Weak', 'Weak_')) || ' },&#xA;'"/>
    </xsl:for-each>
    <xsl:for-each select="$global-functions">
      <xsl:value-of select="'    [TA_NATIVE_GLOBAL_' || upper-case(@name) || '] = { &quot;' || @name || '&quot;, ' || (2 * string-length(@name)) || ', {' || string-join(string-to-codepoints(@name) ! (string(.) || ', 0'), ', ') || '}, ' || @native-length || ', 0, 0, 0 },&#xA;'"/>
    </xsl:for-each>
    <xsl:for-each select="$static-functions">
      <xsl:variable name="name" select="substring-after(wasm:static-path(@path), '.')"/>
      <xsl:value-of select="'    [TA_NATIVE_STATIC_' || upper-case(translate(wasm:static-path(@path), '.@', '_')) || '] = { &quot;' || $name || '&quot;, ' || (2 * string-length($name)) || ', {' || string-join(string-to-codepoints($name) ! (string(.) || ', 0'), ', ') || '}, ' || @static-length || ', 0, 0, 0 },&#xA;'"/>
    </xsl:for-each>
    <xsl:for-each select="$prototype-functions">
      <xsl:variable name="name" select="wasm:member-name(@path)"/>
      <xsl:value-of select="'    [TA_NATIVE_PROTO_' || upper-case(translate(@path, '.@', '_')) || '] = { &quot;' || $name || '&quot;, ' || (2 * string-length($name)) || ', {' || string-join(string-to-codepoints($name) ! (string(.) || ', 0'), ', ') || '}, ' || @prototype-length || ', 0, 0, TA_' || (if (starts-with(@path, 'Object.')) then 'RECORD' else upper-case(substring-before(@path, '.'))) || ' },&#xA;'"/>
    </xsl:for-each>
    <xsl:for-each select="native-methods/iterator">
      <xsl:value-of select="'    [TA_NATIVE_' || upper-case(@source) || '_ITERATOR_NEXT] = { &quot;next&quot;, 8, {110,0,101,0,120,0,116,0}, 0, 0, TA_DYNAMIC, TA_ITERATOR },&#xA;'"/>
    </xsl:for-each>
    <xsl:for-each select="$accessors">
      <xsl:variable name="get" select="local-name(.)='getter-name'"/>
      <xsl:value-of select="'    [TA_NATIVE_' || (if ($get) then 'GET_' else 'SET_') || upper-case(translate(../@path, '.@', '_')) || '] = { &quot;' || . || '&quot;, ' || (2 * string-length(.)) || ', {' || string-join(string-to-codepoints(.) ! (string(.) || ', 0'), ', ') || '}, ' || (if ($get) then '0' else '1') || ', 0, 0, 0 },&#xA;'"/>
    </xsl:for-each>
    <xsl:text>    [TA_NATIVE_PROTO_FUNCTION_PROTOTYPE] = { "", 0, {0}, 0, 0, 0, TA_FUNCTION },
</xsl:text>
    <xsl:for-each select="native-methods/intrinsic-object"><xsl:variable name="name" select="string(@function-name)"/><xsl:variable name="units" select="if (string-length($name) gt 0) then string-join(string-to-codepoints($name) ! (string(.) || ', 0'), ', ') else '0'"/><xsl:variable name="result" select="if (@result-kind) then 'TA_' || upper-case(@result-kind) else '0'"/><xsl:variable name="owner" select="if (@owner) then 'TA_' || upper-case(@owner) else '0'"/><xsl:value-of select="'    [TA_NATIVE_' || @name || '] = { &quot;' || $name || '&quot;, ' || (2 * string-length($name)) || ', {' || $units || '}, ' || @length || ', 0, ' || $result || ', ' || $owner || ' },&#xA;'"/></xsl:for-each><xsl:text>    [TA_NATIVE_ERROR_TOSTRING] = { "toString", 16, {'t',0,'o',0,'S',0,'t',0,'r',0,'i',0,'n',0,'g',0}, 0, 0, 0, TA_RECORD },
    [TA_NATIVE_CONSOLE_LOG] = { "log", 6, {'l',0,'o',0,'g',0}, 0, 0, 0, 0 },
    [TA_NATIVE_CONSOLE_WARN] = { "warn", 8, {'w',0,'a',0,'r',0,'n',0}, 0, 0, 0, 0 },
    [TA_NATIVE_CONSOLE_ERROR] = { "error", 10, {'e',0,'r',0,'r',0,'o',0,'r',0}, 0, 0, 0, 0 },
};
</xsl:text>
    <!-- The methods of each owner after Object.prototype's, by id, so a member lookup reads only its owner's. -->
    <xsl:variable name="abi" select="native-abi/entry"/>
    <xsl:variable name="owned" as="xs:string*">
      <xsl:for-each select="$callable-methods">
        <xsl:variable name="suffix" select="upper-case(@name)"/>
        <xsl:sequence select="'TA_' || upper-case(replace(substring-before(@member, '.'), '^Weak', 'Weak_')) || ' ' || $abi[@name = $suffix]/@id"/>
      </xsl:for-each>
      <xsl:for-each select="$prototype-functions">
        <xsl:variable name="suffix" select="'PROTO_' || upper-case(translate(@path, '.@', '_'))"/>
        <xsl:sequence select="'TA_' || (if (starts-with(@path, 'Object.')) then 'RECORD' else upper-case(substring-before(@path, '.'))) || ' ' || $abi[@name = $suffix]/@id"/>
      </xsl:for-each>
      <xsl:for-each select="native-methods/iterator">
        <xsl:variable name="suffix" select="upper-case(@source) || '_ITERATOR_NEXT'"/>
        <xsl:sequence select="'TA_ITERATOR ' || $abi[@name = $suffix]/@id"/>
      </xsl:for-each>
      <xsl:sequence select="'TA_FUNCTION ' || $abi[@name = 'PROTO_FUNCTION_PROTOTYPE']/@id"/>
    </xsl:variable>
    <xsl:variable name="owners" select="sort(distinct-values($owned ! substring-before(., ' ')))"/>
    <xsl:text>static const uint16_t ta_native_by_owner[] = {
</xsl:text>
    <xsl:for-each select="$owners">
      <xsl:variable name="owner" select="."/>
      <xsl:value-of select="'    ' || string-join(sort($owned[substring-before(., ' ') = $owner] ! xs:integer(substring-after(., ' '))) ! string(.), ', ') || ',&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
static const struct { uint16_t owner, first, count; } ta_native_owners[] = {
</xsl:text>
    <xsl:for-each select="$owners">
      <xsl:variable name="owner" select="."/>
      <xsl:value-of select="'    { ' || $owner || ', ' || count($owned[substring-before(., ' ') lt $owner]) || ', ' || count($owned[substring-before(., ' ') = $owner]) || ' },&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
    <!-- A member that is another member's function object (Annex B's String.trimLeft is trimStart): its owner, its name and the other's native. --><xsl:text>static const struct { uint8_t owner; const char *name; uint16_t id; } ta_native_aliases[] = {
</xsl:text><xsl:for-each select="member-coverage/member[@same-as]"><xsl:variable name="target" select="string(@same-as)"/><xsl:variable name="native" select="($callable-methods[@member = $target] ! ('TA_NATIVE_' || upper-case(@name)), $prototype-functions[@path = $target] ! ('TA_NATIVE_PROTO_' || upper-case(translate(@path, '.@', '_'))))[1]"/><xsl:if test="empty($native)"><xsl:message terminate="yes">same-as names no native member: <xsl:value-of select="$target"/></xsl:message></xsl:if><xsl:value-of select="'    { TA_' || upper-case(substring-before(@path, '.')) || ', &quot;' || substring-after(@path, '.') || '&quot;, ' || $native || ' },&#xA;'"/></xsl:for-each><xsl:text>};
</xsl:text><xsl:text>static const uint8_t ta_visitor_modes[TA_NATIVE_COUNT] = {
</xsl:text>
    <xsl:for-each select="array-visitors/method[not(@lowered = 'true')]">
      <xsl:variable name="mode" select="count(preceding-sibling::method) + 1"/>
      <xsl:value-of select="'    [TA_NATIVE_' || (@native, 'PROTO_ARRAY_' || upper-case(@name))[1] || '] = ' || (if (@direct = 'false') then $mode + 128 else $mode) || ',&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
    <!-- The array callback methods by name, for the prescan's argument width (binding.c), and the names of the members
         whose bytecode (builtins/array.ts, arrWide) calls back with up to four arguments (ta_note_wide_names). --><xsl:text>static const struct { const char *name; bool numeric; } ta_array_visitors[] = {
</xsl:text><xsl:for-each select="array-visitors/method[not(@direct = 'false')]"><xsl:value-of select="'    { &quot;' || @name || '&quot;, ' || (if (@name = ('reduce', 'reduceRight')) then 'true' else 'false') || ' },&#xA;'"/></xsl:for-each><xsl:text>};
enum { TA_ARRAY_VISITORS = sizeof ta_array_visitors / sizeof ta_array_visitors[0] };
</xsl:text><xsl:variable name="wide-names" select="distinct-values(array-visitors/method[@direct = 'false'] ! ((substring-after(@path, '.'))[. != ''], string(@name))[1])"/><xsl:value-of select="'static const char *const ta_wide_visitor_names[] = { ' || string-join($wide-names ! ('&quot;' || . || '&quot;'), ', ') || ' };&#xA;enum { TA_WIDE_VISITOR_NAMES = sizeof ta_wide_visitor_names / sizeof ta_wide_visitor_names[0], TA_WIDE_VISITOR_LENGTHS = ' || string-join(distinct-values($wide-names ! string-length(.)) ! ('(1u &lt;&lt; ' || . || ')'), ' | ') || ' };&#xA;'"/><xsl:text>static const uint16_t ta_iterator_next_ids[] = {
</xsl:text>
    <xsl:for-each select="native-methods/iterator">
      <xsl:value-of select="'    [TA_' || upper-case(@source) || '] = TA_NATIVE_' || upper-case(@source) || '_ITERATOR_NEXT,&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
    <xsl:text>static const bool ta_native_restartable[TA_NATIVE_COUNT] = { false,
</xsl:text><xsl:for-each select="native-abi/entry[@restartable = 'true']"><xsl:value-of select="'    [TA_NATIVE_' || @name || '] = true,&#xA;'"/></xsl:for-each><xsl:text>};
</xsl:text>
    <xsl:text>enum { TA_NATIVE_PROXY_REFUSE = 0, TA_NATIVE_PROXY_KEEP, TA_NATIVE_PROXY_ITERATOR, TA_NATIVE_PROXY_OWN };
static const uint8_t ta_native_proxy_policy[TA_NATIVE_COUNT] = { 0,
</xsl:text><xsl:for-each select="native-abi/entry[@proxy]"><xsl:value-of select="'    [TA_NATIVE_' || @name || '] = TA_NATIVE_PROXY_' || upper-case(@proxy) || ',&#xA;'"/></xsl:for-each><xsl:text>};
</xsl:text><xsl:text>static const bool ta_initial_binding[TA_NATIVE_COUNT] = {
</xsl:text>
    <!-- A constructor is a global binding only when its feature names a global-type: %TypedArray% is a constructor and no global. -->
    <xsl:for-each select="$global-functions[@global-type]"><xsl:value-of select="'    [TA_NATIVE_GLOBAL_' || upper-case(@name) || '] = true,&#xA;'"/></xsl:for-each>
    <xsl:text>};
</xsl:text>
    <xsl:text>static const uint16_t ta_initial_globals[] = { 0</xsl:text>
    <xsl:for-each select="$global-functions[@global-type]"><xsl:value-of select="', TA_NATIVE_GLOBAL_' || upper-case(@name)"/></xsl:for-each>
    <xsl:text> };
_Static_assert(TA_NATIVE_COUNT &lt;= 65536, "native function name references");
</xsl:text>
    <xsl:variable name="constructors" select="$global-functions[@prototype-kind]"/>
    <xsl:text>enum ta_constructor_slot { TA_CTOR_NONE, </xsl:text>
    <xsl:for-each select="$constructors"><xsl:value-of select="'TA_CTOR_' || upper-case(@name) || ', '"/></xsl:for-each>
    <xsl:text>TA_CTOR_COUNT };
static const uint8_t ta_constructor_slots[TA_NATIVE_COUNT] = {
</xsl:text>
    <xsl:for-each select="$constructors">
      <xsl:value-of select="'    [TA_NATIVE_GLOBAL_' || upper-case(@name) || '] = TA_CTOR_' || upper-case(@name) || ',&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
static const struct { uint16_t id; uint8_t kind, error; bool constructible; } ta_constructors[TA_CTOR_COUNT] = {
</xsl:text>
    <xsl:for-each select="$constructors">
      <xsl:value-of select="'    [TA_CTOR_' || upper-case(@name) || '] = {TA_NATIVE_GLOBAL_' || upper-case(@name) || ', TA_' || upper-case(@prototype-kind) || ', ' || (@error-kind, 0)[1] || ', ' || @constructible || '},&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
    <xsl:text>static const uint16_t ta_error_constructors[TA_ERROR_COUNT] = {
</xsl:text>
    <xsl:for-each select="$constructors[@error-kind]">
      <xsl:value-of select="'    [TA_ERROR_' || upper-case(@name) || '] = TA_NATIVE_GLOBAL_' || upper-case(@name) || ',&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
    <xsl:text>static const struct { const char *path, *owner, *member; uint16_t id; bool direct_lowering; } ta_static_functions[] = {
    { "", "", "", 0, false },
</xsl:text>
    <xsl:for-each select="$static-functions">
      <xsl:value-of select="'    { &quot;' || wasm:static-path(@path) || '&quot;, &quot;' || substring-before(wasm:static-path(@path), '.') || '&quot;, &quot;' || substring-after(wasm:static-path(@path), '.') || '&quot;, TA_NATIVE_STATIC_' || upper-case(translate(wasm:static-path(@path), '.', '_')) || ', ' || (if (wasm:static-path(@path) = (/tinyscript/number-members/method[@implementation='predicate']/('Number.' || @name), /tinyscript/math-members/method[@opcode or @implementation='host']/('Math.' || @name))) then 'true' else 'false') || ' },&#xA;'"/>
    </xsl:for-each>
    <xsl:for-each select="number-members/method[@implementation='global-alias']">
      <xsl:value-of select="'    { &quot;Number.' || @name || '&quot;, &quot;Number&quot;, &quot;' || @name || '&quot;, TA_NATIVE_GLOBAL_' || upper-case(@name) || ', false },&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
    <xsl:text>static const uint16_t ta_math_functions[] = {</xsl:text>
    <xsl:for-each select="math-members/method[@implementation!='planned']">
      <xsl:value-of select="'TA_NATIVE_STATIC_MATH_' || upper-case(@name) || ', '"/>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
    <xsl:text>static const uint8_t ta_math_function_opcodes[TA_NATIVE_COUNT] = {
</xsl:text>
    <xsl:for-each select="math-members/method[@implementation=('unary','fold')]">
      <xsl:value-of select="'    [TA_NATIVE_STATIC_MATH_' || upper-case(@name) || '] = TA_OP_' || upper-case(translate(@opcode, '.', '_')) || ',&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
    <xsl:text>enum ta_well_known_id {
</xsl:text>
    <xsl:for-each select="well-known-symbols/symbol">
      <xsl:value-of select="'    TA_WELL_KNOWN_' || upper-case(@name) || ' = -' || @id || ',&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
    <xsl:text>static const struct { const char *member; uint8_t length; uint8_t units[</xsl:text>
    <xsl:value-of select="2 * (7 + max(well-known-symbols/symbol/@name ! string-length(.)))"/>
    <xsl:text>]; } ta_well_known_symbols[] = {
</xsl:text>
    <xsl:for-each select="well-known-symbols/symbol">
      <xsl:variable name="description" select="'Symbol.' || @name"/>
      <xsl:value-of select="'    [' || @id || '] = { &quot;' || @name || '&quot;, ' || (2 * string-length($description)) || ', {' || string-join(string-to-codepoints($description) ! (string(.) || ', 0'), ', ') || '}},&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
enum { TA_SYMBOL_COUNT = sizeof ta_well_known_symbols / sizeof ta_well_known_symbols[0] };
</xsl:text>
    <xsl:text>static const uint8_t ta_export_carriers[256] = {
</xsl:text>
    <xsl:for-each select="export-abi/type">
      <xsl:value-of select="'    [' || @tag || '] = ' || wasm:type(string(@wasm)) || ',&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
    <xsl:for-each select="export-abi/type">
      <xsl:value-of select="'_Static_assert(TA_' || upper-case(@name) || ' == ' || @tag || ', &quot;export ABI tag&quot;);&#xA;'"/>
    </xsl:for-each>
    <xsl:text>enum ta_intrinsic_type {
</xsl:text>
    <xsl:for-each select="wasm-signatures/signature">
      <xsl:value-of select="'    TA_INTRINSIC_' || upper-case(translate(@name, '-', '_')) || ',&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
static const struct { uint8_t arguments[</xsl:text><xsl:value-of select="max(wasm-signatures/signature/@arguments ! count(tokenize(., ' ')))"/><xsl:text>]; uint8_t count, result; bool frame, repeat_last; } ta_signatures[] = {
</xsl:text>
    <xsl:for-each select="wasm-signatures/signature">
      <xsl:variable name="arguments" select="tokenize(@arguments, ' ')"/>
      <xsl:value-of select="'    { { ' || (if (exists($arguments)) then string-join($arguments ! wasm:type(.), ', ') else '0') ||                             ' }, ' || count($arguments) || ', ' || wasm:type(@result) || ', ' || (if (@frame = 'true') then 'true' else 'false') || ', ' || (if (@repeat-last = 'true') then 'true' else 'false') || ' },&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
    <xsl:value-of select="'enum { TA_BASE_SIGNATURES = ' || count(wasm-signatures/signature[not(@extension)]) ||                           ', TA_ALL_SIGNATURES = ' || count(wasm-signatures/signature) ||                           ', TA_BASE_INTRINSICS = ' || count(wasm-intrinsics/intrinsic[not(@extension)]) ||                           ', TA_ALL_INTRINSICS = ' || (max(wasm-intrinsics/intrinsic/@id ! xs:integer(.)) + 1) || ' };&#xA;'"/>
    <xsl:text>static const struct { const char *name; const char *method; uint8_t type, native; bool preserves_intrinsics; uint8_t coerce_mask, coerce_hint[3]; } ta_intrinsics[] = {
</xsl:text>
    <xsl:for-each select="wasm-intrinsics/intrinsic"><xsl:for-each select="(xs:integer((preceding-sibling::intrinsic[1]/@id, -1)[1]) + 1) to (xs:integer(@id) - 1)"><xsl:text>    { "", "", 0, 0, false, 0, {0} }, /* An id no packet's block has used yet (d-id-blocks). */
</xsl:text></xsl:for-each>
      <xsl:value-of select="'    { &quot;' || @name || '&quot;, &quot;' || @method || '&quot;, TA_INTRINSIC_' || upper-case(translate(@type, '-', '_')) || ', ' || (if (@function-length) then 'TA_NATIVE_' || upper-case(@name) else '0') || ', ' || (if (@preserves-intrinsics='true' and not(@coerce-hint)) then 'true' else 'false') || ', ' || (if (@coerce-hint) then @coerce-mask || ', {' || string-join(for $i in 1 to 3 return (let $mask := xs:integer(@coerce-mask), $hints := tokenize(@coerce-hint), $bit := (1, 2, 4)[$i] return if ($mask idiv $bit mod 2 = 1) then 'TA_HINT_' || upper-case(if (count($hints) = 1) then $hints else $hints[count((1, 2, 4)[position() lt $i][$mask idiv . mod 2 = 1]) + 1]) else '0'), ', ') || '}' else '0, {0}') || ' },&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
    <xsl:text>enum ta_intrinsic {
</xsl:text>
    <xsl:for-each select="wasm-intrinsics/intrinsic">
      <xsl:value-of select="'    TA_INTRINSIC_' || upper-case(@name) || ' = ' || @id || ',&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
/* The privileged intrinsics (d-bc-builtins): only the built-ins' bytecode imports them, a body of a
 * built-in's source (builtins/NAME.ts) calls one by its name, a user module's import of one is
 * refused at prepare, and the wasm-host runtime exports none. */
</xsl:text>
    <xsl:variable name="privileged" select="wasm-intrinsics/intrinsic[@privileged = 'true']"/>
    <xsl:value-of select="'enum { TA_PRIVILEGED_INTRINSICS = ' || count($privileged) || ' };&#xA;'"/>
    <xsl:text>static const uint16_t ta_privileged_intrinsics[TA_PRIVILEGED_INTRINSICS + 1] = {
</xsl:text>
    <xsl:for-each select="$privileged">
      <xsl:value-of select="'    TA_INTRINSIC_' || upper-case(@name) || ',&#xA;'"/>
    </xsl:for-each>
    <xsl:text>    UINT16_MAX,
};
</xsl:text>
    <xsl:text>static const uint16_t ta_static_intrinsics[TA_NATIVE_COUNT] = {
</xsl:text>
    <xsl:for-each select="$static-functions[@static-intrinsic]">
      <xsl:value-of select="'    [TA_NATIVE_STATIC_' || upper-case(translate(wasm:static-path(@path), '.', '_')) || '] = TA_INTRINSIC_' || upper-case(@static-intrinsic) || ',&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
    <xsl:text>static const struct { const char *name; uint8_t owner; uint16_t intrinsic; uint8_t result; } ta_builtin_members[] = {
</xsl:text>
    <xsl:for-each select="wasm-intrinsics/intrinsic[@member]">
      <xsl:variable name="owner" select="upper-case(replace(substring-before(@member, '.'), '^Weak', 'Weak_'))"/>
      <xsl:value-of select="'    { &quot;' || substring-after(@member, '.') || '&quot;, TA_' || $owner || ', TA_INTRINSIC_' || upper-case(@name) || ', TA_' || upper-case(@result-kind) || ' },&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
    <xsl:variable name="instruction-names" select="instructions/instruction/@name ! string(.)"/>
    <xsl:text>static const bool ta_inline_instructions[256] = {
</xsl:text>
    <xsl:for-each select="instructions/instruction[@inline = 'true']">
      <xsl:value-of select="'    [' || wasm:opcode(@name, $instruction-names) || '] = true,&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
/* The lowering from the tree finds a binary operator by its grammar symbol (instanceof has a lowering of its own). */
static const struct { const char *text; uint8_t opcode; uint16_t symbol; } ta_binary_operators[] = {
</xsl:text>
    <xsl:for-each select="operators/binary[@text != 'instanceof']">
      <xsl:value-of select="'    { &quot;' || replace(@text, '\?', '\\?') || '&quot;, ' || wasm:opcode(@opcode, $instruction-names) || ', ' || wasm:symbol(@text) || ' },&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
static const struct { const char *text; uint8_t opcode; uint16_t symbol; } ta_assignment_operators[] = {
</xsl:text>
    <xsl:for-each select="operators/assignment[not(@opcode)], operators/binary[@compound = 'true'], operators/assignment[@opcode]">
      <xsl:value-of select="'    { &quot;' || replace(@text, '\?', '\\?') || (if (self::binary) then '=' else '') || '&quot;, ' || (if (@opcode) then wasm:opcode(@opcode, $instruction-names) else '0') || ', ' || wasm:symbol(@text || (if (self::binary) then '=' else '')) || ' },&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
static const struct { uint8_t result, compare; uint32_t intrinsic; } ta_bigint_operations[256] = {
</xsl:text>
    <xsl:for-each select="operators/(binary | unary)[@bigint or @bigint-compare]">
      <xsl:value-of select="'    [' || wasm:opcode(@opcode, $instruction-names) || '] = { ' || (if (@bigint) then 'TA_BIGINT, 0, TA_INTRINSIC_' || upper-case(@bigint) else 'TA_BOOLEAN, ' || wasm:opcode(@bigint-compare, $instruction-names) || ', TA_INTRINSIC_BIGINT_COMPARE') || ' },&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
static const struct { const char *owner, *member; uint32_t intrinsic; uint8_t arity, result; } ta_static_calls[] = {
</xsl:text>
    <xsl:for-each select="member-coverage/member[@static-intrinsic]">
      <xsl:value-of select="'    { &quot;' || substring-before(wasm:static-path(@path), '.') || '&quot;, &quot;' || substring-after(wasm:static-path(@path), '.') || '&quot;, TA_INTRINSIC_' || upper-case(@static-intrinsic) || ', ' || @static-length || ', TA_' || upper-case((@static-result, 'dynamic')[1]) || ' },&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
  </xsl:template>
</xsl:stylesheet>
