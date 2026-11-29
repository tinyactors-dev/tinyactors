<?xml version="1.0" encoding="UTF-8"?>
<!-- What check.xsl and report.xsl share: the documents, read from the
     repository's root (`root`, an absolute path, and the files the task
     lists), and the functions that compute what the data says. -->
<xsl:stylesheet version="4.0"
                xmlns:xsl="http://www.w3.org/1999/XSL/Transform"
                xmlns:xs="http://www.w3.org/2001/XMLSchema"
                xmlns:a="https://www.tinyactors.dev/ns/site-anatomy/functions"
                exclude-result-prefixes="xs a"
                expand-text="yes">

  <!-- The repository's root, ending in "/", and the files under it, each
       list separated by spaces: mise/tasks/check and report pass them. -->
  <xsl:param name="root" as="xs:string" required="yes"/>
  <xsl:param name="sites" as="xs:string" required="yes"/>
  <xsl:param name="interviews" as="xs:string" select="''"/>

  <xsl:variable name="vocabulary" select="doc($root || 'site-anatomy/vocabulary.xml')/vocabulary"/>
  <xsl:variable name="ideal" select="doc($root || 'site-anatomy/ideal.xml')/ideal"/>
  <xsl:variable name="all-sites" select="tokenize($sites) ! doc($root || .)/site"/>
  <xsl:variable name="all-interviews" select="tokenize($interviews) ! doc($root || .)/interview"/>

  <!-- The sections of a site's front door a slot looks at. -->
  <xsl:function name="a:sections" as="element(section)*">
    <xsl:param name="site" as="element(site)"/>
    <xsl:param name="where" as="xs:string"/>
    <xsl:variable name="front" select="$site/page[@type = 'front-door']"/>
    <xsl:sequence select="if ($where = 'opening') then $front/section[1]
                          else if ($where = 'after-opening') then $front/section[2]
                          else $front/section"/>
  </xsl:function>

  <!-- Whether a site fills a slot (ideal.xsd's documentation of fill). -->
  <xsl:function name="a:fills" as="xs:boolean">
    <xsl:param name="site" as="element(site)"/>
    <xsl:param name="slot" as="element(slot)"/>
    <xsl:variable name="fill" select="$slot/fill"/>
    <xsl:variable name="where" select="($fill/@where, 'anywhere')[1]"/>
    <xsl:variable name="made" select="a:sections($site, $where)/move/@ref ! string()"/>
    <xsl:variable name="wanted" select="tokenize($fill/@moves)"/>
    <xsl:sequence select="if ($where = 'footer') then exists($site/footer)
                          else if ($fill/@match = 'all') then (every $m in $wanted satisfies $m = $made)
                          else $wanted = $made"/>
  </xsl:function>

  <!-- Whether a site has a page type: a page read, a `has`, or its footer. -->
  <xsl:function name="a:has" as="xs:boolean">
    <xsl:param name="site" as="element(site)"/>
    <xsl:param name="page-type" as="xs:string"/>
    <xsl:sequence select="$site/page/@type = $page-type or $site/has/@page-type = $page-type
                          or ($page-type = 'footer' and exists($site/footer))"/>
  </xsl:function>

  <!-- The status a count of sites gives: all of them, all but one, fewer. -->
  <xsl:function name="a:status" as="xs:string">
    <xsl:param name="count" as="xs:integer"/>
    <xsl:sequence select="if ($count = count($all-sites)) then 'required'
                          else if ($count = count($all-sites) - 1) then 'recommended'
                          else 'optional'"/>
  </xsl:function>

  <!-- What an answer selects in its interview: empty when its interview,
       its ref or its XPath finds nothing. -->
  <xsl:function name="a:answer" as="node()*">
    <xsl:param name="answer" as="element(answer)"/>
    <xsl:variable name="interview" select="$all-interviews[@id = $answer/@interview]"/>
    <xsl:variable name="start" select="if ($answer/@ref) then $interview//*[@id = $answer/@ref] else $interview"/>
    <xsl:choose>
      <xsl:when test="empty($start)"/>
      <xsl:when test="$answer/@select">
        <xsl:evaluate xpath="string($answer/@select)" context-item="$start[1]"/>
      </xsl:when>
      <xsl:otherwise><xsl:sequence select="$start[1]"/></xsl:otherwise>
    </xsl:choose>
  </xsl:function>

  <!-- Where an element is, for a message: its document and its id or name. -->
  <xsl:function name="a:where" as="xs:string">
    <xsl:param name="node" as="node()"/>
    <xsl:variable name="owner" select="$node/ancestor-or-self::*[@id][1]"/>
    <xsl:sequence select="replace(document-uri(root($node)), '^.*?site-anatomy/', '') || (if ($owner) then ' ' || $owner/@id else '')"/>
  </xsl:function>
</xsl:stylesheet>
