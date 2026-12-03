<?xml version="1.0" encoding="UTF-8"?>
<!-- An ADR's work packets as one Markdown page: the summary, the progress,
     the order of the packets as a Mermaid graph, each phase's packets with
     their status, the surfaces by product, the questions, the candidates
     and what is out of scope. `mise run packets:overview` runs it. -->
<xsl:stylesheet version="3.0" xmlns:xsl="http://www.w3.org/1999/XSL/Transform"
                xmlns:xs="http://www.w3.org/2001/XMLSchema"
                xmlns:local="local" exclude-result-prefixes="xs local">
  <xsl:output method="text"/>

  <xsl:variable name="nl" select="'&#10;'"/>

  <!-- Prose as Markdown: code and paths in backticks, a reference as its text. -->
  <xsl:function name="local:md" as="xs:string">
    <xsl:param name="prose" as="node()*"/>
    <xsl:variable name="parts" as="xs:string*">
      <xsl:apply-templates select="$prose/node()" mode="md"/>
    </xsl:variable>
    <xsl:sequence select="normalize-space(string-join($parts))"/>
  </xsl:function>
  <xsl:template match="code | path" mode="md" as="xs:string">
    <xsl:sequence select="'`' || string(.) || '`'"/>
  </xsl:template>
  <xsl:template match="ref" mode="md" as="xs:string">
    <xsl:sequence select="(string(.)[.], string(@to))[1]"/>
  </xsl:template>
  <xsl:template match="text()" mode="md" as="xs:string">
    <xsl:sequence select="string(.)"/>
  </xsl:template>

  <!-- A table cell: no line break, no unescaped pipe. -->
  <xsl:function name="local:cell" as="xs:string">
    <xsl:param name="text" as="xs:string"/>
    <xsl:sequence select="replace(normalize-space($text), '\|', '\\|')"/>
  </xsl:function>

  <xsl:function name="local:row" as="xs:string">
    <xsl:param name="cells" as="xs:string*"/>
    <xsl:sequence select="'| ' || string-join($cells ! local:cell(.), ' | ') || ' |' || $nl"/>
  </xsl:function>

  <xsl:function name="local:mark" as="xs:string">
    <xsl:param name="status" as="xs:string"/>
    <xsl:sequence select="map { 'todo': '☐ todo', 'doing': '◐ doing', 'done': '☑ done' }($status)"/>
  </xsl:function>

  <xsl:template match="/packets">
    <xsl:variable name="all" select="//packet"/>
    <xsl:value-of select="'# ADR ' || @adr || ': ' || @title || ', work packets' || $nl || $nl"/>
    <xsl:value-of select="'*Generated from `docs/adr/' || @adr || '-packets.xml` by `mise run packets:overview`; edit that file, not this page.*' || $nl || $nl"/>
    <xsl:value-of select="'**Status:** ' || @status || ', updated ' || @updated || '. **Progress:** '
      || string-join(for $status in ('done', 'doing', 'todo') return count($all[@status = $status]) || ' ' || $status, ', ')
      || ' of ' || count($all) || ' packets.' || $nl || $nl"/>
    <xsl:for-each select="summary/p">
      <xsl:value-of select="local:md(.) || $nl || $nl"/>
    </xsl:for-each>

    <xsl:value-of select="'## Rules for every packet' || $nl || $nl"/>
    <xsl:for-each select="rules/rule">
      <xsl:value-of select="'- **' || @id || ':** ' || local:md(.) || $nl"/>
    </xsl:for-each>

    <xsl:value-of select="$nl || '## Order' || $nl || $nl || '```mermaid' || $nl || 'flowchart LR' || $nl"/>
    <xsl:for-each select="phases/phase">
      <xsl:value-of select="'  subgraph ' || @id || '[&quot;' || replace(@title, '&quot;', '') || '&quot;]' || $nl"/>
      <xsl:for-each select="packet">
        <xsl:value-of select="'    ' || replace(@id, '-', '_') || '[&quot;' || @id || '&quot;]:::' || @status || $nl"/>
      </xsl:for-each>
      <xsl:value-of select="'  end' || $nl"/>
    </xsl:for-each>
    <xsl:for-each select="phases/phase/packet[@after]">
      <xsl:variable name="to" select="replace(@id, '-', '_')"/>
      <xsl:for-each select="tokenize(@after)">
        <xsl:value-of select="'  ' || replace(., '-', '_') || ' --> ' || $to || $nl"/>
      </xsl:for-each>
    </xsl:for-each>
    <xsl:value-of select="'  classDef done fill:#d4edda' || $nl || '  classDef doing fill:#fff3cd' || $nl || '```' || $nl"/>

    <xsl:for-each select="phases/phase">
      <xsl:value-of select="$nl || '## ' || @title || $nl || $nl || local:md(goal) || $nl || $nl"/>
      <xsl:value-of select="local:row(('Packet', 'Status', 'Title', 'Commit', 'After'))"/>
      <xsl:value-of select="local:row(('---', '---', '---', '---', '---'))"/>
      <xsl:for-each select="packet">
        <xsl:value-of select="local:row((
          @id,
          local:mark(@status) || (if (@landed) then ' (' || @landed || ')' else ''),
          title,
          '`' || @commit || '`',
          string(@after)))"/>
      </xsl:for-each>
      <xsl:value-of select="$nl || '**Gate:** ' || local:md(gate) || $nl"/>
    </xsl:for-each>

    <xsl:value-of select="$nl || '## Surfaces' || $nl"/>
    <xsl:for-each select="surfaces/product">
      <xsl:value-of select="$nl || '### ' || @name || $nl || $nl"/>
      <xsl:value-of select="local:row(('Surface', 'Breaking', 'Packets', 'Item', 'Change'))"/>
      <xsl:value-of select="local:row(('---', '---', '---', '---', '---'))"/>
      <xsl:for-each select="surface">
        <xsl:variable name="id" select="string(@id)"/>
        <xsl:value-of select="local:row((
          @id,
          @breaking,
          string-join(//packet[tokenize(string(@surfaces)) = $id]/@id, ', '),
          local:md(item),
          local:md(change)))"/>
      </xsl:for-each>
    </xsl:for-each>

    <xsl:value-of select="$nl || '## Questions' || $nl || $nl"/>
    <xsl:if test="empty(questions/question)">
      <xsl:value-of select="'None.' || $nl"/>
    </xsl:if>
    <xsl:for-each select="questions/question">
      <xsl:value-of select="'- **' || @id || '** (' || @status || '; blocks ' || @blocks || '): ' || local:md(ask) || $nl"/>
      <xsl:for-each select="option">
        <xsl:value-of select="'  ' || @n || '. ' || (if (@recommended = 'yes') then '*(recommended)* ' else '') || local:md(.) || $nl"/>
      </xsl:for-each>
    </xsl:for-each>

    <xsl:value-of select="$nl || '## Candidates' || $nl || $nl"/>
    <xsl:value-of select="local:row(('Candidate', 'Opportunity', 'Title', 'Needs', 'Serves'))"/>
    <xsl:value-of select="local:row(('---', '---', '---', '---', '---'))"/>
    <xsl:for-each select="candidates/candidate">
      <xsl:value-of select="local:row((@id, @opportunity, title, string(@needs), local:md(serves)))"/>
    </xsl:for-each>

    <xsl:value-of select="$nl || '## Out of scope' || $nl || $nl"/>
    <xsl:for-each select="out-of-scope/item">
      <xsl:value-of select="'- ' || local:md(.) || $nl"/>
    </xsl:for-each>
  </xsl:template>
</xsl:stylesheet>
