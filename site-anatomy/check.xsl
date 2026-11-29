<?xml version="1.0" encoding="UTF-8"?>
<!-- The checks the schema cannot make, across documents (mise run check):
     every reference names a term of the vocabulary, every answer selects
     something in its interview, and every status in ideal.xml is the one
     the sites' data gives. It prints one line per problem and stops with
     an error when there is one; otherwise one line of what it checked. -->
<xsl:stylesheet version="4.0"
                xmlns:xsl="http://www.w3.org/1999/XSL/Transform"
                xmlns:xs="http://www.w3.org/2001/XMLSchema"
                xmlns:a="https://www.tinyactors.dev/ns/site-anatomy/functions"
                exclude-result-prefixes="xs a"
                expand-text="yes">

  <xsl:include href="lib.xsl"/>
  <xsl:output method="text"/>

  <xsl:template name="xsl:initial-template" match="/">
    <xsl:variable name="moves" select="$vocabulary/moves/move/@id ! string()"/>
    <xsl:variable name="forms" select="$vocabulary/forms/form/@id ! string()"/>
    <xsl:variable name="areas" select="$vocabulary/areas/area/@id ! string()"/>
    <xsl:variable name="page-types" select="$vocabulary/page-types/page-type/@id ! string()"/>
    <xsl:variable name="problems" as="xs:string*">
      <!-- the vocabulary's own lists of moves -->
      <xsl:for-each select="$vocabulary/forms/form">
        <xsl:variable name="form" select="."/>
        <xsl:sequence select="tokenize(@carries)[not(. = $moves)] ! (a:where($form) || ': carries the move ' || . || ', which the vocabulary lacks')"/>
      </xsl:for-each>
      <xsl:for-each select="$vocabulary/page-types/page-type">
        <xsl:variable name="page-type" select="."/>
        <xsl:sequence select="tokenize(moves)[not(. = $moves)] ! (a:where($page-type) || ': orders the move ' || . || ', which the vocabulary lacks')"/>
      </xsl:for-each>
      <!-- the sites' references -->
      <xsl:for-each select="$all-sites">
        <xsl:variable name="site" select="."/>
        <xsl:sequence select=".//move[not(@ref = $moves)] ! (a:where(.) || ': the move ' || @ref || ', which the vocabulary lacks'),
                              .//form[not(@ref = $forms)] ! (a:where(.) || ': the form ' || @ref || ', which the vocabulary lacks'),
                              .//@area[not(. = $areas)] ! (a:where(..) || ': the area ' || . || ', which the vocabulary lacks'),
                              (page/@type, has/@page-type)[not(. = $page-types)] ! (a:where(..) || ': the page type ' || . || ', which the vocabulary lacks')"/>
      </xsl:for-each>
      <!-- the ideal's references and statuses -->
      <xsl:for-each select="$ideal/front-door/slot">
        <xsl:variable name="slot" select="."/>
        <xsl:sequence select="tokenize(fill/@moves)[not(. = $moves)] ! ('ideal.xml ' || $slot/@id || ': fills with the move ' || . || ', which the vocabulary lacks')"/>
        <xsl:variable name="filled" select="$all-sites[a:fills(., $slot)]"/>
        <xsl:variable name="status" select="a:status(count($filled))"/>
        <xsl:if test="$status != @status">
          <xsl:sequence select="'ideal.xml ' || @id || ': says ' || @status || ', but ' || count($filled) || ' of ' || count($all-sites)
                                || ' sites fill it (' || (string-join($filled/@id, ', '), 'none')[. != ''][1] || '): ' || $status"/>
        </xsl:if>
      </xsl:for-each>
      <xsl:for-each select="$ideal/site-map/entry">
        <xsl:variable name="entry" select="."/>
        <xsl:choose>
          <xsl:when test="not(@page-type = $page-types)">
            <xsl:sequence select="'ideal.xml site-map: the page type ' || @page-type || ', which the vocabulary lacks'"/>
          </xsl:when>
          <xsl:otherwise>
            <xsl:variable name="having" select="$all-sites[a:has(., $entry/@page-type)]"/>
            <xsl:if test="a:status(count($having)) != @status">
              <xsl:sequence select="'ideal.xml site-map ' || @page-type || ': says ' || @status || ', but ' || count($having) || ' of '
                                    || count($all-sites) || ' sites have it: ' || a:status(count($having))"/>
            </xsl:if>
          </xsl:otherwise>
        </xsl:choose>
      </xsl:for-each>
      <xsl:sequence select="$page-types[not(. = $ideal/site-map/entry/@page-type)] ! ('ideal.xml site-map: no entry for the page type ' || .)"/>
      <!-- the answers, wherever they are -->
      <xsl:for-each select="($vocabulary, $all-sites, $ideal)//answer">
        <xsl:choose>
          <xsl:when test="not(@interview = $all-interviews/@id)">
            <xsl:sequence select="a:where(.) || ': an answer from the interview ' || @interview || ', which interviews/ lacks'"/>
          </xsl:when>
          <xsl:when test="empty(a:answer(.))">
            <xsl:sequence select="a:where(.) || ': an answer that selects nothing in ' || @interview || ' (ref ' || (@ref, '-')[1] || ', select ' || (@select, '-')[1] || ')'"/>
          </xsl:when>
        </xsl:choose>
      </xsl:for-each>
    </xsl:variable>
    <xsl:if test="exists($problems)">
      <xsl:for-each select="$problems"><xsl:message>site-anatomy: {.}</xsl:message></xsl:for-each>
      <xsl:message terminate="yes">site-anatomy: {count($problems)} problems</xsl:message>
    </xsl:if>
    <xsl:text>site-anatomy: {count($moves)} moves, {count($forms)} forms, {count($page-types)} page types; {count($all-sites)} sites, </xsl:text>
    <xsl:text>{count($all-sites//section)} sections; {count($ideal/front-door/slot)} slots and {count($ideal/site-map/entry)} page types whose status the data gives; </xsl:text>
    <xsl:text>{count(($vocabulary, $all-sites, $ideal)//answer)} answers that resolve in {count($all-interviews)} interviews&#10;</xsl:text>
  </xsl:template>
</xsl:stylesheet>
