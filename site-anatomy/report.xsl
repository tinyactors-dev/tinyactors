<?xml version="1.0" encoding="UTF-8"?>
<!-- What the data says, as Markdown (mise run report): which site fills
     each slot of the front door, each site's front door as its moves in
     order, which site has each page type, and each answer with the words
     of the interview it points to. -->
<xsl:stylesheet version="4.0"
                xmlns:xsl="http://www.w3.org/1999/XSL/Transform"
                xmlns:xs="http://www.w3.org/2001/XMLSchema"
                xmlns:a="https://www.tinyactors.dev/ns/site-anatomy/functions"
                exclude-result-prefixes="xs a"
                expand-text="yes">

  <xsl:include href="lib.xsl"/>
  <xsl:output method="text"/>

  <xsl:variable name="nl" select="'&#10;'"/>

  <xsl:function name="a:row" as="xs:string">
    <xsl:param name="cells" as="xs:string*"/>
    <xsl:sequence select="'| ' || string-join($cells, ' | ') || ' |' || $nl"/>
  </xsl:function>

  <xsl:function name="a:move-name" as="xs:string">
    <xsl:param name="id" as="xs:string"/>
    <xsl:sequence select="string($vocabulary/moves/move[@id = $id]/name)"/>
  </xsl:function>

  <xsl:template name="xsl:initial-template" match="/">
    <xsl:text># Site anatomy: what the data says{$nl}{$nl}</xsl:text>
    <xsl:text>Sites: {string-join($all-sites ! (name || ' (' || @href || ', read ' || @read || ')'), ', ')}.{$nl}{$nl}</xsl:text>

    <xsl:text>## The front door's slots{$nl}{$nl}</xsl:text>
    <xsl:value-of select="a:row(('Slot', 'Status', $all-sites/string(name)))"/>
    <xsl:value-of select="a:row(('---', '---', $all-sites ! '---'))"/>
    <xsl:for-each select="$ideal/front-door/slot">
      <xsl:variable name="slot" select="."/>
      <xsl:value-of select="a:row((string(name), string(@status), $all-sites ! (if (a:fills(., $slot)) then 'yes' else '')))"/>
    </xsl:for-each>

    <xsl:text>{$nl}## Each front door, section by section{$nl}</xsl:text>
    <xsl:for-each select="$all-sites">
      <xsl:text>{$nl}### {name}{$nl}{$nl}</xsl:text>
      <xsl:for-each select="page[@type = 'front-door']/section">
        <xsl:variable name="main" select="move[@main = 'true']/@ref"/>
        <xsl:variable name="others" select="move[not(@main = 'true')]/@ref ! a:move-name(.)"/>
        <xsl:text>{position()}. **{a:move-name($main)}**{if (exists($others)) then ' (+ ' || string-join($others, ', ') || ')' else ''}: "{heading}"{if (form) then ' · ' || string-join(form/@ref, ', ') else ''}{$nl}</xsl:text>
      </xsl:for-each>
    </xsl:for-each>

    <xsl:text>{$nl}## The site map{$nl}{$nl}</xsl:text>
    <xsl:value-of select="a:row(('Area', 'Page type', 'Status', $all-sites/string(name)))"/>
    <xsl:value-of select="a:row(('---', '---', '---', $all-sites ! '---'))"/>
    <xsl:for-each select="$ideal/site-map/entry">
      <xsl:variable name="type" select="$vocabulary/page-types/page-type[@id = current()/@page-type]"/>
      <xsl:value-of select="a:row((string($vocabulary/areas/area[@id = $type/@area]/name), string($type/name), string(@status),
                                    $all-sites ! (if (a:has(., $type/@id)) then 'yes' else '')))"/>
    </xsl:for-each>

    <xsl:text>{$nl}## Answers from interviews{$nl}</xsl:text>
    <xsl:for-each select="($vocabulary, $all-sites, $ideal)//answer">
      <xsl:variable name="part" select="(ancestor::*[name][1]/name, ancestor::*[statement][1]/statement, ancestor::*[@id][1]/@id)[1]"/>
      <xsl:text>{$nl}- **{normalize-space($part)}** ({@status}): {normalize-space(.)}{$nl}</xsl:text>
      <xsl:for-each select="a:answer(.)">
        <xsl:text>  > {normalize-space(.)}{$nl}</xsl:text>
      </xsl:for-each>
    </xsl:for-each>
  </xsl:template>
</xsl:stylesheet>
