<?xml version="1.0" encoding="UTF-8"?><xsl:stylesheet xmlns:xsl="http://www.w3.org/1999/XSL/Transform" xmlns:xs="http://www.w3.org/2001/XMLSchema" xmlns:h="http://www.w3.org/1999/xhtml" version="3.0" exclude-result-prefixes="xs h">
  <xsl:output method="text"/>
  <xsl:template match="/tinyscript">
    <xsl:text># Tinyscript reference
</xsl:text>
    <xsl:for-each select="design/section"><xsl:value-of select="'&#xA;## ' || @title || '&#xA;&#xA;' || . || '&#xA;'"/></xsl:for-each>
    <xsl:text>
## Architecture cases

</xsl:text>
    <xsl:for-each select="architecture-cases/case">
      <xsl:value-of select="'- **' || @name || '** (' || @state || '). ' || constraint || ' Scenario to exercise. ' || witness || '&#xA;'"/>
    </xsl:for-each>
    <xsl:text>
## WASM coverage

</xsl:text>
    <xsl:for-each select="wasm-coverage/family">
      <xsl:value-of select="'- **' || @name || '** (' || @state || '). ' || . || '&#xA;'"/>
    </xsl:for-each>
    <xsl:text>
## Feature inventory

</xsl:text>
    <xsl:for-each-group select="features/feature" group-by="@area">
      <xsl:value-of select="'&#xA;### ' || current-grouping-key() || '&#xA;&#xA;'"/>
      <xsl:for-each select="current-group()"><xsl:variable name="tier" select="doc('tiers.xml')/tiers/feature[@key = current()/@area || ':' || current()/@name]"/><xsl:value-of select="'- `' || @name || '` **' || @status || '**' || (if ($tier) then ', ' || $tier/@tier || ' (' || format-number(xs:decimal($tier/@frequency) * 100, '0.0') || ' % of files, ' || $tier/@projects || ' projects)' else '') || '. ' || . || '&#xA;'"/></xsl:for-each>
    </xsl:for-each-group>
    <xsl:text>
## Number members

</xsl:text>
    <xsl:for-each select="number-members/*"><xsl:value-of select="'- `Number.' || (if (self::prototype) then 'prototype.' else '') || @name || '` — ' || (@bits, @implementation, 'planned')[1] || '&#xA;'"/></xsl:for-each>
    <xsl:text>
### Math members

</xsl:text>
    <xsl:for-each select="math-members/*"><xsl:value-of select="'- `Math.' || @name || '` — ' || (@value, @opcode, @implementation)[1] || '&#xA;'"/></xsl:for-each>
    <xsl:text>
## Source tree

</xsl:text>
    <xsl:for-each select="modules/module"><xsl:value-of select="'- `' || @path || '` (' || @layer || '). ' || . || (if (@needs) then ' Depends on ' || string-join(tokenize(@needs,' ') ! ('`' || . || '`'), ', ') || '.' else '') || (if (@uses) then ' Uses ' || @uses || '.' else '') || '&#xA;'"/></xsl:for-each>
    <xsl:text>
## Dependencies

</xsl:text>
    <xsl:for-each select="dependencies/dependency"><xsl:value-of select="'- ' || @name || '. ' || . || '&#xA;'"/></xsl:for-each>
    <xsl:text>
## C API

</xsl:text>
    <xsl:for-each select="doc('api.xml')/*:api/*:operations/*:operation"><xsl:value-of select="'- `' || @name || '`. '"/><xsl:apply-templates select="*:summary/node()" mode="md"/><xsl:value-of select="'&#xA;'"/></xsl:for-each>
    <xsl:variable name="protocol" select="doc(resolve-uri('../' || host-protocol/@specification, static-base-uri()))/*:host-protocol"/>
    <xsl:value-of select="'&#xA;## Host protocol&#xA;&#xA;CBOR, version ' || $protocol/@version || ', specified in `' || host-protocol/@specification || '`. ' || normalize-space($protocol/*:overview/*:summary) || '&#xA;&#xA;'"/>
    <xsl:for-each select="$protocol/*:frames/*:frame"><xsl:value-of select="'- ' || *:name || ': `' || *:syntax || '`&#xA;'"/></xsl:for-each>
    <xsl:text>
</xsl:text>
    <xsl:for-each select="host-protocol/rule"><xsl:value-of select="'- ' || . || '&#xA;'"/></xsl:for-each>
    <xsl:text>
</xsl:text>
    <xsl:for-each select="$protocol/*:methods/*:method"><xsl:value-of select="'- `' || @name || '` takes `' || normalize-space(*:arguments) || '` and returns ' || normalize-space(*:result) || '. '"/><xsl:apply-templates select="*:description/node()" mode="md"/><xsl:value-of select="'&#xA;'"/></xsl:for-each>
    <xsl:text>
## Export ABI source tags

</xsl:text>
    <xsl:for-each select="export-abi/type"><xsl:value-of select="'- ' || @name || ' (' || @tag || '), ' || @wasm || '. ' || . || '&#xA;'"/></xsl:for-each>
    <xsl:text>
## WASM intrinsics

</xsl:text>
    <xsl:for-each select="wasm-intrinsics/intrinsic"><xsl:value-of select="'- `' || @name || '` (' || @id || '), ' || @type || (if (@method) then ' maps to `' || @method || '`.' else '.') || '&#xA;'"/></xsl:for-each>
    <xsl:text>
## Plan

</xsl:text>
    <xsl:for-each select="plan/goal"><xsl:value-of select="'- ' || . || '&#xA;'"/></xsl:for-each>
    <xsl:text>
### Decisions

</xsl:text>
    <xsl:for-each select="plan/decision"><xsl:value-of select="'- **' || @id || '** (' || @date || '). ' || . || '&#xA;'"/></xsl:for-each>
    <xsl:text>
### Gates

</xsl:text>
    <xsl:for-each select="plan/gate"><xsl:value-of select="'- **' || @id || '** (' || @kind || '). ' || . || '&#xA;'"/></xsl:for-each>
    <xsl:value-of select="'&#xA;### Corpus&#xA;&#xA;Census `' || plan/corpus/@census || '`, taken ' || plan/corpus/@taken || '.&#xA;&#xA;'"/>
    <xsl:for-each select="plan/corpus/project"><xsl:value-of select="'- [' || substring-after(@href, 'github.com/') || '](' || @href || ') at `' || @commit || '` (' || @licence || ', ' || @role || '). ' || . || '&#xA;'"/></xsl:for-each>
    <xsl:text>
</xsl:text>
    <xsl:for-each select="plan/corpus/finding"><xsl:value-of select="'- **' || @name || '.** ' || . || '&#xA;'"/></xsl:for-each>
    <xsl:for-each select="plan/phase">
      <xsl:value-of select="'&#xA;### ' || @id || ': ' || @title || '&#xA;'"/>
      <xsl:for-each select="packet">
        <xsl:value-of select="'&#xA;#### ' || @id || ' (' || @status || (if (@landed) then ', ' || @landed else '') || '): ' || title || '&#xA;&#xA;'"/>
        <xsl:if test="@after"><xsl:value-of select="'After ' || string-join(tokenize(@after) ! ('`' || . || '`'), ', ') || '. '"/></xsl:if>
        <xsl:if test="@gates"><xsl:value-of select="'Gates ' || string-join(tokenize(@gates) ! ('`' || . || '`'), ', ') || '. '"/></xsl:if>
        <xsl:if test="@decisions"><xsl:value-of select="'Decisions ' || string-join(tokenize(@decisions) ! ('`' || . || '`'), ', ') || '. '"/></xsl:if>
        <xsl:if test="covers"><xsl:value-of select="'Covers ' || string-join(covers ! ('`' || (@feature, @case)[1] || '`'), ', ') || '.'"/></xsl:if>
        <xsl:value-of select="'&#xA;&#xA;Now. ' || now || '&#xA;&#xA;Then. ' || then || '&#xA;&#xA;Work:&#xA;&#xA;'"/>
        <xsl:for-each select="work/step"><xsl:value-of select="position() || '. ' || . || '&#xA;'"/></xsl:for-each>
        <xsl:text>
Done when:

</xsl:text>
        <xsl:for-each select="done-when/check"><xsl:value-of select="'- (' || @kind || ') ' || . || '&#xA;'"/></xsl:for-each>
      </xsl:for-each>
    </xsl:for-each>
    <xsl:text>
### Candidates

</xsl:text>
    <xsl:for-each select="plan/candidate"><xsl:value-of select="'- **' || @id || '** (needs ' || string-join(tokenize(@needs) ! ('`' || . || '`'), ', ') || '). ' || . || '&#xA;'"/></xsl:for-each>
    <xsl:text>
### Out of scope

</xsl:text>
    <xsl:for-each select="plan/out-of-scope"><xsl:value-of select="'- ' || . || '&#xA;'"/></xsl:for-each>
    <xsl:text>
## References

</xsl:text>
    <xsl:for-each select="sources/source"><xsl:value-of select="'- [' || @name || '](' || @href || ')&#xA;'"/></xsl:for-each>
  </xsl:template>
  <!-- Inline XHTML (spec/xhtml.xsd) as Markdown. -->
  <xsl:template match="h:code" mode="md"><xsl:value-of select="'`' || . || '`'"/></xsl:template>
  <xsl:template match="h:em" mode="md"><xsl:text>*</xsl:text><xsl:apply-templates mode="md"/><xsl:text>*</xsl:text></xsl:template>
  <xsl:template match="h:strong" mode="md"><xsl:text>**</xsl:text><xsl:apply-templates mode="md"/><xsl:text>**</xsl:text></xsl:template>
  <xsl:template match="h:a" mode="md"><xsl:text>[</xsl:text><xsl:apply-templates mode="md"/><xsl:value-of select="'](' || @href || ')'"/></xsl:template>
  <xsl:template match="text()" mode="md"><xsl:value-of select="replace(., '\s+', ' ')"/></xsl:template>
</xsl:stylesheet>
