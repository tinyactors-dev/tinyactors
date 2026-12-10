<?xml version="1.0" encoding="UTF-8"?><!--
  Site search index (kit/schema/search.xsd), generated in the same XSLT 4.0
  transform that writes the HTML pages, Markdown, and sitemap.xml.
  Zero Ruby/Node indexing code: /search.xml is produced straight from the
  site's canonical XML and validated against /search.xsd in Kit::Checks.
--><xsl:stylesheet xmlns:xsl="http://www.w3.org/1999/XSL/Transform" xmlns:xs="http://www.w3.org/2001/XMLSchema" xmlns:s="https://www.tinyactors.dev/ns/site" xmlns:f="https://www.tinyactors.dev/ns/site/functions" xmlns:sr="https://www.tinyactors.dev/ns/search" version="4.0" exclude-result-prefixes="xs s f sr" expand-text="yes">

  <xsl:variable name="search-scope-order" as="xs:string*" select="('docs', 'guides', 'cli', 'reference', 'compare', 'news')"/>

  <xsl:function name="f:search-scope-id" as="xs:string">
    <xsl:param name="page" as="element(s:page)"/>
    <xsl:variable name="path" select="string($page/@path)"/>
    <xsl:sequence select="       if (starts-with($path, '/reference/')) then 'reference'       else if (starts-with($path, '/guides/')) then 'guides'       else if (starts-with($path, '/cli/')) then 'cli'       else if (starts-with($path, '/compare/')) then 'compare'       else if (starts-with($path, '/news/')) then 'news'       else 'docs'     "/>
  </xsl:function>

  <xsl:function name="f:search-scope-label" as="xs:string">
    <xsl:param name="id" as="xs:string"/>
    <xsl:sequence select="       if ($id = 'reference') then 'Reference'       else if ($id = 'guides') then 'Guides'       else if ($id = 'cli') then 'CLI'       else if ($id = 'compare') then 'Compare'       else if ($id = 'news') then 'News'       else 'Docs'     "/>
  </xsl:function>

  <!-- Strip trailing " · <site name>" from a page's <title> so search rows
       read cleanly as "Embedding", "Ant raytracer", "QuickJS", etc. -->
  <xsl:function name="f:search-title" as="xs:string">
    <xsl:param name="page" as="element(s:page)"/>
    <xsl:variable name="raw" select="normalize-space($page/s:title)"/>
    <xsl:variable name="suffix" select="concat(' · ', normalize-space($site/s:name))"/>
    <xsl:variable name="prefix" select="concat(normalize-space($site/s:name), ' · ')"/>
    <xsl:sequence select="       if (ends-with($raw, $suffix) and string-length($raw) gt string-length($suffix))         then substring($raw, 1, string-length($raw) - string-length($suffix))       else if (starts-with($raw, $prefix) and string-length($raw) gt string-length($prefix))         then substring-after($raw, $prefix)       else $raw     "/>
  </xsl:function>

  <!-- Clean plain text from an element, dropping code/style/script noise when
       long and bounding each section so search.xml stays fast to parse. -->
  <xsl:function name="f:search-clip" as="xs:string">
    <xsl:param name="text" as="xs:string"/>
    <xsl:param name="max" as="xs:integer"/>
    <xsl:variable name="clean" select="normalize-space($text)"/>
    <xsl:sequence select="       if (string-length($clean) le $max) then $clean       else concat(replace(substring($clean, 1, $max), '\s+\S*$', ''), '…')     "/>
  </xsl:function>

  <xsl:function name="f:search-text" as="xs:string">
    <xsl:param name="node" as="element()"/>
    <xsl:variable name="parts" as="xs:string*">
      <xsl:apply-templates select="$node/node()" mode="search-text"/>
    </xsl:variable>
    <xsl:sequence select="f:search-clip(string-join($parts, ' '), 1400)"/>
  </xsl:function>

  <xsl:template match="s:heading | s:actions | s:playground/s:description" mode="search-text"/>
  <xsl:template match="s:code" mode="search-text">
    <xsl:if test="string-length(normalize-space(.)) le 240">
      <xsl:value-of select="concat(' ', normalize-space(.), ' ')"/>
    </xsl:if>
  </xsl:template>
  <xsl:template match="s:fact" mode="search-text"><xsl:value-of select="concat(' ', f:fact(.), ' ')"/></xsl:template>
  <xsl:template match="s:metric" mode="search-text"><xsl:value-of select="concat(' ', f:metric(.), ' ')"/></xsl:template>
  <xsl:template match="text()" mode="search-text">
    <xsl:value-of select="."/>
  </xsl:template>
  <xsl:template match="*" mode="search-text">
    <xsl:text> </xsl:text>
    <xsl:apply-templates select="node()" mode="search-text"/>
    <xsl:text> </xsl:text>
  </xsl:template>

  <!-- Pick up to 3 concrete starter queries automatically from the site's
       own pages (short comparison targets, guide topics, glossary terms). -->
  <xsl:function name="f:search-suggestions" as="xs:string*"><xsl:param name="public" as="element(s:page)*"/><xsl:variable name="guide" as="xs:string?" select="(         $public[starts-with(@path, '/guides/') or starts-with(@path, '/docs/')]           ! normalize-space(tokenize(f:search-title(.), ' · ')[1])       )[string-length(.) ge 4 and string-length(.) le 18 and not(matches(., '^(All |Overview|Guides|Docs|Home|News)', 'i'))][1]"/><xsl:variable name="comp" as="xs:string?" select="(         $public[starts-with(@path, '/compare/')]           ! normalize-space(replace(tokenize(f:search-title(.), ' · ')[1], '^.*?\b(and|vs\.?)\s+', '', 'i'))       )[string-length(.) ge 4 and string-length(.) le 18 and not(matches(., '^(All |Overview|Compare|Home)', 'i'))][1]"/><xsl:variable name="ref" as="xs:string?" select="(         $public[starts-with(@path, '/reference/') and contains(@path, 'typescript')]           ! normalize-space(tokenize(f:search-title(.), ' · ')[1]),         $public//s:glossary/s:term[@id = ('fuel', 'hibernation', 'snapshot', 'realm')]           ! normalize-space((s:name, @id)[1])       )[string-length(.) ge 4 and string-length(.) le 18][1]"/><xsl:sequence select="distinct-values(($guide, $comp, $ref))[. != ''][position() le 3]"/></xsl:function>

  <xsl:template name="search">
    <xsl:variable name="public" as="element(s:page)*" select="$pages[not(@path = '/404') and not(@preview = ('true', '1'))]"/>
    <xsl:variable name="used-scopes" as="xs:string*" select="distinct-values($public ! f:search-scope-id(.))"/>
    <xsl:variable name="ordered-scopes" as="xs:string*" select="($search-scope-order[. = $used-scopes], $used-scopes[not(. = $search-scope-order)])"/>

    <xsl:result-document href="search.xml" method="xml" indent="yes">
      <search xmlns="https://www.tinyactors.dev/ns/search" site="{normalize-space($site/s:name)}">
        <xsl:for-each select="$ordered-scopes">
          <scope id="{.}" label="{f:search-scope-label(.)}"/>
        </xsl:for-each>
        <xsl:for-each select="f:search-suggestions($public)">
          <suggest>{.}</suggest>
        </xsl:for-each>
        <xsl:for-each select="$public">
          <xsl:variable name="page" select="."/>
          <xsl:variable name="summary" select="f:search-clip((if (s:hero/s:lede) then f:search-text(s:hero/s:lede) else '', normalize-space(s:description))[. != ''][1], 320)"/>
          <page path="{@path}" scope="{f:search-scope-id(.)}" title="{f:search-title(.)}">
            <xsl:if test="s:purpose/@kind">
              <xsl:attribute name="kind" select="s:purpose/@kind"/>
            </xsl:if>
            <xsl:if test="$summary != ''">
              <summary>{$summary}</summary>
            </xsl:if>
            <!-- Collect anchorable sections and glossary entries, deduplicating by @id
                 so search.xsd's unique section-id constraint always holds. -->
            <xsl:variable name="entries" as="element(sr:section)*">
              <xsl:for-each select=".//s:section[@id and normalize-space(s:heading) != '']">
                <xsl:variable name="body" select="f:search-text(.)"/>
                <sr:section id="{normalize-space(@id)}" heading="{normalize-space(s:heading)}">
                  <xsl:if test="$body != ''">
                    <sr:text>{$body}</sr:text>
                  </xsl:if>
                </sr:section>
              </xsl:for-each>
              <xsl:for-each select=".//s:glossary/s:term[@id]">
                <xsl:variable name="term-name" select="normalize-space((s:name, @name, @id)[1])"/>
                <xsl:variable name="body" select="f:search-text(.)"/>
                <xsl:if test="$term-name != ''">
                  <sr:section id="{normalize-space(@id)}" heading="{$term-name}">
                    <xsl:if test="$body != ''">
                      <sr:text>{$body}</sr:text>
                    </xsl:if>
                  </sr:section>
                </xsl:if>
              </xsl:for-each>
            </xsl:variable>
            <xsl:for-each-group select="$entries" group-by="@id">
              <section id="{current-grouping-key()}" heading="{current-group()[1]/@heading}">
                <xsl:if test="current-group()[1]/sr:text">
                  <text>{string(current-group()[1]/sr:text)}</text>
                </xsl:if>
              </section>
            </xsl:for-each-group>
          </page>
        </xsl:for-each>
      </search>
    </xsl:result-document>
  </xsl:template>
</xsl:stylesheet>
