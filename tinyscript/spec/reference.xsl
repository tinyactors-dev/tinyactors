<xsl:stylesheet version="3.0" xmlns:xsl="http://www.w3.org/1999/XSL/Transform" xmlns:xs="http://www.w3.org/2001/XMLSchema" exclude-result-prefixes="xs">
  <xsl:output method="text"/>
  <xsl:template match="/tinyscript">
    <xsl:text># Tinyscript reference&#10;</xsl:text>
    <xsl:for-each select="design/section"><xsl:value-of select="'&#10;## ' || @title || '&#10;&#10;' || . || '&#10;'"/></xsl:for-each>
    <xsl:text>&#10;## Architecture cases&#10;&#10;</xsl:text>
    <xsl:for-each select="architecture-cases/case">
      <xsl:value-of select="'- **' || @name || '** (' || @state || '). ' || constraint || ' Scenario to exercise. ' || witness || '&#10;'"/>
    </xsl:for-each>
    <xsl:text>&#10;## WASM coverage&#10;&#10;</xsl:text>
    <xsl:for-each select="wasm-coverage/family">
      <xsl:value-of select="'- **' || @name || '** (' || @state || '). ' || . || '&#10;'"/>
    </xsl:for-each>
    <xsl:text>&#10;## Feature inventory&#10;&#10;</xsl:text>
    <xsl:for-each-group select="features/feature" group-by="@area">
      <xsl:value-of select="'&#10;### ' || current-grouping-key() || '&#10;&#10;'"/>
      <xsl:for-each select="current-group()"><xsl:variable name="tier" select="doc('tiers.xml')/tiers/feature[@key = current()/@area || ':' || current()/@name]"/><xsl:value-of select="'- `' || @name || '` **' || @status || '**' || (if ($tier) then ', ' || $tier/@tier || ' (' || format-number(xs:decimal($tier/@frequency) * 100, '0.0') || ' % of files, ' || $tier/@projects || ' projects)' else '') || '. ' || . || '&#10;'"/></xsl:for-each>
    </xsl:for-each-group>
    <xsl:text>&#10;## Number members&#10;&#10;</xsl:text>
    <xsl:for-each select="number-members/*"><xsl:value-of select="'- `Number.' || (if (self::prototype) then 'prototype.' else '') || @name || '` — ' || (@bits, @implementation, 'planned')[1] || '&#10;'"/></xsl:for-each>
    <xsl:text>&#10;### Math members&#10;&#10;</xsl:text>
    <xsl:for-each select="math-members/*"><xsl:value-of select="'- `Math.' || @name || '` — ' || (@value, @opcode, @implementation)[1] || '&#10;'"/></xsl:for-each>
    <xsl:text>&#10;## Source tree&#10;&#10;</xsl:text>
    <xsl:for-each select="modules/module"><xsl:value-of select="'- `' || @path || '` (' || @layer || '). ' || . || (if (@needs) then ' Depends on ' || string-join(tokenize(@needs,' ') ! ('`' || . || '`'), ', ') || '.' else '') || (if (@uses) then ' Uses ' || @uses || '.' else '') || '&#10;'"/></xsl:for-each>
    <xsl:text>&#10;## Dependencies&#10;&#10;</xsl:text>
    <xsl:for-each select="dependencies/dependency"><xsl:value-of select="'- ' || @name || '. ' || . || '&#10;'"/></xsl:for-each>
    <xsl:text>&#10;## C API&#10;&#10;</xsl:text>
    <xsl:for-each select="doc('api.xml')/*:api/*:operations/*:operation"><xsl:value-of select="'- `' || @name || '`. ' || *:summary || '&#10;'"/></xsl:for-each>
    <xsl:value-of select="'&#10;## Host protocol&#10;&#10;CBOR version ' || host-protocol/@version || '.&#10;&#10;'"/>
    <xsl:for-each select="host-protocol/frame"><xsl:value-of select="'- ' || @kind || ' `' || . || '`&#10;'"/></xsl:for-each>
    <xsl:text>&#10;</xsl:text>
    <xsl:for-each select="host-protocol/rule"><xsl:value-of select="'- ' || . || '&#10;'"/></xsl:for-each>
    <xsl:text>&#10;</xsl:text>
    <xsl:for-each select="host-protocol/method"><xsl:value-of select="'- `' || @name || '` takes `' || @arguments || '` and returns `' || @result || '`. ' || . || '&#10;'"/></xsl:for-each>
    <xsl:text>&#10;## Export ABI source tags&#10;&#10;</xsl:text>
    <xsl:for-each select="export-abi/type"><xsl:value-of select="'- ' || @name || ' (' || @tag || '), ' || @wasm || '. ' || . || '&#10;'"/></xsl:for-each>
    <xsl:text>&#10;## WASM intrinsics&#10;&#10;</xsl:text>
    <xsl:for-each select="wasm-intrinsics/intrinsic"><xsl:value-of select="'- `' || @name || '` (' || @id || '), ' || @type || (if (@method) then ' maps to `' || @method || '`.' else '.') || '&#10;'"/></xsl:for-each>
    <xsl:text>&#10;## Plan&#10;&#10;</xsl:text>
    <xsl:for-each select="plan/goal"><xsl:value-of select="'- ' || . || '&#10;'"/></xsl:for-each>
    <xsl:text>&#10;### Decisions&#10;&#10;</xsl:text>
    <xsl:for-each select="plan/decision"><xsl:value-of select="'- **' || @id || '** (' || @date || '). ' || . || '&#10;'"/></xsl:for-each>
    <xsl:text>&#10;### Gates&#10;&#10;</xsl:text>
    <xsl:for-each select="plan/gate"><xsl:value-of select="'- **' || @id || '** (' || @kind || '). ' || . || '&#10;'"/></xsl:for-each>
    <xsl:value-of select="'&#10;### Corpus&#10;&#10;Census `' || plan/corpus/@census || '`, taken ' || plan/corpus/@taken || '.&#10;&#10;'"/>
    <xsl:for-each select="plan/corpus/project"><xsl:value-of select="'- [' || substring-after(@href, 'github.com/') || '](' || @href || ') at `' || @commit || '` (' || @licence || ', ' || @role || '). ' || . || '&#10;'"/></xsl:for-each>
    <xsl:text>&#10;</xsl:text>
    <xsl:for-each select="plan/corpus/finding"><xsl:value-of select="'- **' || @name || '.** ' || . || '&#10;'"/></xsl:for-each>
    <xsl:for-each select="plan/phase">
      <xsl:value-of select="'&#10;### ' || @id || ': ' || @title || '&#10;'"/>
      <xsl:for-each select="packet">
        <xsl:value-of select="'&#10;#### ' || @id || ' (' || @status || (if (@landed) then ', ' || @landed else '') || '): ' || title || '&#10;&#10;'"/>
        <xsl:if test="@after"><xsl:value-of select="'After ' || string-join(tokenize(@after) ! ('`' || . || '`'), ', ') || '. '"/></xsl:if>
        <xsl:if test="@gates"><xsl:value-of select="'Gates ' || string-join(tokenize(@gates) ! ('`' || . || '`'), ', ') || '. '"/></xsl:if>
        <xsl:if test="@decisions"><xsl:value-of select="'Decisions ' || string-join(tokenize(@decisions) ! ('`' || . || '`'), ', ') || '. '"/></xsl:if>
        <xsl:if test="covers"><xsl:value-of select="'Covers ' || string-join(covers ! ('`' || (@feature, @case)[1] || '`'), ', ') || '.'"/></xsl:if>
        <xsl:value-of select="'&#10;&#10;Now. ' || now || '&#10;&#10;Then. ' || then || '&#10;&#10;Work:&#10;&#10;'"/>
        <xsl:for-each select="work/step"><xsl:value-of select="position() || '. ' || . || '&#10;'"/></xsl:for-each>
        <xsl:text>&#10;Done when:&#10;&#10;</xsl:text>
        <xsl:for-each select="done-when/check"><xsl:value-of select="'- (' || @kind || ') ' || . || '&#10;'"/></xsl:for-each>
      </xsl:for-each>
    </xsl:for-each>
    <xsl:text>&#10;### Candidates&#10;&#10;</xsl:text>
    <xsl:for-each select="plan/candidate"><xsl:value-of select="'- **' || @id || '** (needs ' || string-join(tokenize(@needs) ! ('`' || . || '`'), ', ') || '). ' || . || '&#10;'"/></xsl:for-each>
    <xsl:text>&#10;### Out of scope&#10;&#10;</xsl:text>
    <xsl:for-each select="plan/out-of-scope"><xsl:value-of select="'- ' || . || '&#10;'"/></xsl:for-each>
    <xsl:text>&#10;## References&#10;&#10;</xsl:text>
    <xsl:for-each select="sources/source"><xsl:value-of select="'- [' || @name || '](' || @href || ')&#10;'"/></xsl:for-each>
  </xsl:template>
</xsl:stylesheet>
