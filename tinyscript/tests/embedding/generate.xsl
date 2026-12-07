<?xml version="1.0" encoding="UTF-8"?>
<!-- Makes the embedding suite's C tables. A group's file (heap.xml) becomes the table its C file
     (heap.c) includes at its end: its tests stay static there, so a test the XML does not list is an
     unused function, which the build refuses. suite.xml becomes the runner's list of groups. -->
<xsl:stylesheet xmlns:xsl="http://www.w3.org/1999/XSL/Transform" version="3.0">
  <xsl:output method="text"/>

  <!-- The group files the Makefile found, by name: suite.xml must list exactly these. -->
  <xsl:param name="groups" select="''"/>

  <xsl:template match="/group">
    <xsl:variable name="file" select="tokenize(base-uri(.), '/')[last()]"/>
    <xsl:if test="$file != @name || '.xml'">
      <xsl:message terminate="yes" select="$file || ' names its group ' || @name || ': a group is named for its file'"/>
    </xsl:if>
    <xsl:value-of select="'/* Generated from tests/embedding/' || $file || ' by tests/embedding/generate.xsl. */&#xA;'"/>
    <xsl:for-each select="test[argument]">
      <xsl:value-of select="'static int ' || @name || '(regions memory)&#xA;{&#xA;    return ' || @function || '(' ||
        string-join(('memory', argument ! ('&quot;' || . || '&quot;')), ', ') || ');&#xA;}&#xA;'"/>
    </xsl:for-each>
    <xsl:value-of select="'static const embedding_test ' || @name || '_tests[] = {&#xA;'"/>
    <xsl:for-each select="test">
      <xsl:variable name="name" select="(@name, @function)[1]"/>
      <xsl:value-of select="'    {&quot;' || $name || '&quot;, ' || $name || '},&#xA;'"/>
    </xsl:for-each>
    <xsl:value-of select="'};&#xA;const embedding_group embedding_' || @name || ' = {&quot;' || @name || '&quot;, ' || @name ||
      '_tests, sizeof ' || @name || '_tests / sizeof ' || @name || '_tests[0]};&#xA;'"/>
  </xsl:template>

  <xsl:template match="/suite">
    <xsl:variable name="found" select="tokenize(normalize-space($groups))"/>
    <xsl:variable name="listed" select="group/@name/string()"/>
    <xsl:for-each select="$found[not(. = $listed)]">
      <xsl:message terminate="yes" select="'tests/embedding/' || . || '.xml is a group suite.xml does not list'"/>
    </xsl:for-each>
    <xsl:for-each select="$listed[not(. = $found)]">
      <xsl:message terminate="yes" select="'suite.xml lists group ' || . || ', which has no tests/embedding/' || . || '.xml'"/>
    </xsl:for-each>
    <xsl:text>/* Generated from tests/embedding/suite.xml by tests/embedding/generate.xsl. */
</xsl:text>
    <xsl:for-each select="$listed">
      <xsl:value-of select="'extern const embedding_group embedding_' || . || ';&#xA;'"/>
    </xsl:for-each>
    <xsl:value-of select="'static const embedding_group *const embedding_groups[] = {&#xA;' ||
      string-join($listed ! ('    &amp;embedding_' || . || ',&#xA;'), '') || '};&#xA;'"/>
  </xsl:template>
</xsl:stylesheet>
