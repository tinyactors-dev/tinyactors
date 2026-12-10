<?xml version="1.0" encoding="UTF-8"?><!--
  The site, from its content (content/site.xml and the pages it lists) to
  HTML in the design system (style/site.css over the design system's
  styles.css). Run on content/site.xml with a result directory:

    sxml transform -\-result-directory=build/site render/site.xsl content/site.xml

  It writes one HTML file per page (a path "/x/" as x/index.html, "/404" as
  404.html), sitemap.xml, and the site for agents (render/markdown.xsl):
  each page as Markdown beside its HTML, llms.txt and llms-full.txt; and
  each audience as /audiences/<id>.xml with their index. It stops with a
  message when a link names a page or a section that does not exist, two
  pages share an id or a path, or a purpose or a section names an audience
  or a need site.xml does not define: what the schema cannot see across
  documents.

  Everything about how a page looks is here and in style/; nothing about it
  is in the content.
--><xsl:stylesheet xmlns:fa="https://www.tinyactors.dev/ns/facts" xmlns:xsl="http://www.w3.org/1999/XSL/Transform" xmlns:xs="http://www.w3.org/2001/XMLSchema" xmlns:s="https://www.tinyactors.dev/ns/site" xmlns:b="https://www.tinyactors.dev/ns/bars" xmlns:l="https://www.tinyactors.dev/ns/layout" xmlns:bd="https://www.tinyactors.dev/ns/board" xmlns:f="https://www.tinyactors.dev/ns/site/functions" xmlns:map="http://www.w3.org/2005/xpath-functions/map" version="4.0" expand-text="yes" exclude-result-prefixes="xs s f map b l bd fa">
  <xsl:include href="markdown.xsl"/>
  <xsl:include href="search.xsl"/>
  <xsl:output method="html" html-version="5" indent="no"/>
  <!-- The documents the build gives the stylesheet beside the content (the
       dates, the captures of a command and of packages) have their schema,
       kit/schema/build.xsd: each is read through it, so one that breaks it
       stops the build with the rule it broke, and its values are typed. -->
  <xsl:import-schema schema-location="../schema/build.xsd"/>
  <xsl:import-schema namespace="https://www.tinyactors.dev/ns/site" schema-location="../schema/site.xsd"/>
  <!-- A page a site's stylesheet made, valid against the content's schema,
       or the build stops with the rule it broke. Returned untyped, as a
       page read from its file is, so its attributes compare as text. -->
  <xsl:function name="f:valid-page" as="element(s:page)">
    <xsl:param name="page" as="element(s:page)"/>
    <xsl:variable name="document" as="document-node()">
      <xsl:document validation="strict">
        <xsl:sequence select="$page"/>
      </xsl:document>
    </xsl:variable>
    <xsl:variable name="untyped" as="document-node()">
      <xsl:document validation="strip">
        <xsl:sequence select="$document/s:page"/>
      </xsl:document>
    </xsl:variable>
    <xsl:sequence select="$untyped/s:page"/>
  </xsl:function>
  <xsl:function name="f:validated" as="document-node()">
    <xsl:param name="uri" as="xs:string"/>
    <xsl:copy-of select="doc($uri)" validation="strict"/>
  </xsl:function>
  <!-- The vendored packages by the names a reader's code imports them by
       (site.xml, <build>'s <vendor>): the pages' import map. -->
  <xsl:variable name="importmap" as="xs:string" select="'{&quot;imports&quot;: {' || string-join($site/s:build/s:vendor/s:package/s:import ! ('&quot;' || @name || '&quot;: &quot;/vendor/' || ../@id || '/' || @path || '&quot;'), ', ') || '}}'"/>
  <!-- A hash of the stylesheet's and the scripts' sources (mise/website.rb). -->
  <xsl:param name="version" as="xs:string" select="'dev'"/>
  <!-- The CLI section's capture (mise/cli.rb): the released tinyactors
       command's help and its examples' runs, build/cli/cli.xml. Only a
       site whose content lists the commands (<commands>) needs it. -->
  <xsl:param name="cli" as="xs:string" select="''"/>
  <!-- The API references (mise/api.rb): each package's declarations and
       doc comments, build/api/api.xml. Only a site whose content has an
       <api> needs it. -->
  <xsl:param name="api" as="xs:string" select="''"/>
  <xsl:variable name="site" select="/s:site"/>
  <xsl:variable name="origin" select="string($site/@origin)"/>
  <!-- The site's other origin, which redirects to $origin: a namespace's
       URI may name it (site.xsd, site/@alias). -->
  <xsl:variable name="origins" select="$origin, $site/@alias/string()"/>
  <!-- Another directory of posts, a URI ending in "/", whose posts join
       the site's: the test's example post (test/news/), never a published
       one. -->
  <xsl:param name="posts" as="xs:string" select="''"/>
  <xsl:variable name="content-pages" as="element(s:page)*" select="$site/s:pages/s:page ! doc(resolve-uri(@src, base-uri($site)))/s:page,                         ($site/s:pages/s:posts ! resolve-uri(@src, base-uri($site)), $posts[. != ''])                           ! sort(uri-collection(. || '?select=*.xml')) ! doc(.)/s:page"/>
  <xsl:variable name="commands" as="element(s:commands)?" select="($content-pages//s:commands)[1]"/>
  <xsl:variable name="cli-doc" as="element(cli)?" select="if (exists($commands) and $cli != '') then f:validated($cli)/cli else ()"/>
  <xsl:variable name="api-doc" as="element(apis)?" select="if ($api != '') then f:validated($api)/apis else ()"/>
  <!-- When each page's content last changed (mise/website.rb, dates!):
       <dates site="date"><page path="/x/" date="date"/></dates>. -->
  <xsl:param name="dates" as="xs:string" select="''"/>
  <xsl:variable name="dates-doc" as="element(dates)?" select="if ($dates != '') then f:validated($dates)/dates else ()"/>
  <xsl:variable name="pages" as="element(s:page)*" select="$content-pages, f:command-pages(), f:namespace-pages(), $site-pages"/>
  <!-- The pages a site's own stylesheet makes from data of its own
       (f:site-pages), each valid against the content's schema, as a page
       written by hand is (mise run validate). -->
  <xsl:variable name="site-pages" as="element(s:page)*" select="f:site-pages() ! f:valid-page(.)"/>
  <xsl:variable name="docs-preview-base" as="xs:string" select="''"/>
  <!-- ===================================================== the site -->
  <xsl:template match="/">
    <xsl:call-template name="check"/>
    <xsl:for-each select="$pages">
      <xsl:result-document href="{f:file(@path)}" method="html" html-version="5">
        <xsl:apply-templates select="."/>
      </xsl:result-document>
    </xsl:for-each>
    <xsl:for-each select="$site/s:pages/s:page[@preview-path]">
      <xsl:variable name="preview-path" select="string(@preview-path)"/>
      <xsl:variable name="page" select="doc(resolve-uri(@src, base-uri($site)))/s:page"/>
      <xsl:result-document href="{f:file($preview-path)}" method="html" html-version="5">
        <xsl:apply-templates select="$page">
          <xsl:with-param name="preview-path" select="$preview-path"/>
        </xsl:apply-templates>
      </xsl:result-document>
      <xsl:result-document href="{f:md-file($preview-path)}" method="text">
        <xsl:sequence select="f:page-md($page)"/>
      </xsl:result-document>
    </xsl:for-each>
    <xsl:if test="$docs-preview-base != ''">
      <xsl:for-each select="$pages[@id = f:docs-page-ids()]">
        <xsl:variable name="preview-path" select="f:docs-preview-path(., $docs-preview-base)"/>
        <xsl:result-document href="{f:file($preview-path)}" method="html" html-version="5">
          <xsl:apply-templates select=".">
            <xsl:with-param name="preview-path" select="$preview-path"/>
            <xsl:with-param name="docs-base" select="$docs-preview-base" tunnel="yes"/>
          </xsl:apply-templates>
        </xsl:result-document>
        <xsl:result-document href="{f:md-file($preview-path)}" method="text">
          <xsl:sequence select="f:page-md(.)"/>
        </xsl:result-document>
      </xsl:for-each>
    </xsl:if>
    <xsl:result-document href="sitemap.xml" method="xml" indent="yes">
      <urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">
        <xsl:for-each select="$pages[not(@path = '/404') and not(@preview = ('true', '1'))]">
          <url>
            <loc>{$origin}{@path}</loc>
            <xsl:for-each select="f:lastmod(.)">
              <lastmod>{.}</lastmod>
            </xsl:for-each>
          </url>
        </xsl:for-each>
      </urlset>
    </xsl:result-document>
    <xsl:call-template name="markdown"/>
    <xsl:call-template name="audiences"/>
    <xsl:call-template name="voices"/>
    <xsl:call-template name="search"/>
    <xsl:call-template name="feed"/>
    <xsl:call-template name="news-feed"/>
  </xsl:template>
  <!-- What the schema cannot check: names across documents. -->
  <xsl:template name="check">
    <xsl:if test="count($content-pages//s:commands) gt 1">
      <xsl:message terminate="yes">site: two pages list the command's commands (&lt;commands&gt;); one does, and its command pages are under its path</xsl:message>
    </xsl:if>
    <xsl:if test="exists($commands) and empty($cli-doc)">
      <xsl:message terminate="yes">site: {f:where($commands)}: lists the command's commands, and the build gave no capture of the command (the parameter cli: mise/cli.rb)</xsl:message>
    </xsl:if>
    <xsl:if test="$commands/s:job">
      <xsl:for-each select="$cli-doc/command/@name[not(. = $commands/s:job/tokenize(normalize-space(@commands), ' '))]">
        <xsl:message terminate="yes">site: {f:where($commands)}: the command "{.}" is in no &lt;job&gt;: name the job it does</xsl:message>
      </xsl:for-each>
      <xsl:for-each select="$commands/s:job/tokenize(normalize-space(@commands), ' ')[not(. = $cli-doc/command/@name)]">
        <xsl:message terminate="yes">site: {f:where($commands)}: a &lt;job&gt; names the command "{.}", which the tinyactors {$cli-doc/@version} the site documents does not have</xsl:message>
      </xsl:for-each>
    </xsl:if>
    <xsl:for-each select="$commands/(s:related, s:artifact)[not(@command = $cli-doc/command/@name)]">
      <xsl:message terminate="yes">site: {f:where(.)}: the command "{@command}", which the tinyactors {$cli-doc/@version} the site documents does not have</xsl:message>
    </xsl:for-each>
    <xsl:for-each select="$content-pages//s:api[not(@package = $site/s:packages/s:package)]">
      <xsl:message terminate="yes">site: {f:where(.)}: an API reference of "{@package}", which site.xml's packages do not list</xsl:message>
    </xsl:for-each>
    <xsl:for-each select="$content-pages//s:api[not(@package = $api-doc/api/@package)]">
      <xsl:message terminate="yes">site: {f:where(.)}: an API reference of "{@package}", and the build gave no capture of its declarations (the parameter api: mise/api.rb)</xsl:message>
    </xsl:for-each>
    <xsl:for-each select="$content-pages//s:api[empty(s:others)][$api-doc/api[@package = current()/@package]/part/group[@id = 'others']]">
      <xsl:message terminate="yes">site: {f:where(.)}: {@package} has names its own groups leave out: give them a heading (&lt;others&gt;)</xsl:message>
    </xsl:for-each>
    <xsl:for-each select="$site/s:namespaces/s:namespace[empty(f:namespace-path(@uri))]">
      <xsl:message terminate="yes">site: the namespace "{@uri}" is not of the site's origin, {string-join($origins, ' or ')}, so the site cannot serve its page</xsl:message>
    </xsl:for-each>
    <xsl:for-each-group select="$pages" group-by="@id">
      <xsl:if test="count(current-group()) gt 1">
        <xsl:message terminate="yes">site: two pages have the id "{current-grouping-key()}"</xsl:message>
      </xsl:if>
    </xsl:for-each-group>
    <xsl:for-each-group select="$pages" group-by="@path">
      <xsl:if test="count(current-group()) gt 1">
        <xsl:message terminate="yes">site: two pages have the path "{current-grouping-key()}"</xsl:message>
      </xsl:if>
    </xsl:for-each-group>
    <xsl:for-each select="($site, $pages)//(s:link, s:action, s:source, s:stat, s:feature)[@to]">
      <xsl:variable name="target" select="$pages[@id = current()/@to]"/>
      <xsl:if test="empty($target)">
        <xsl:message terminate="yes">site: {f:where(.)}: a link to the page "{@to}", which the site does not list</xsl:message>
      </xsl:if>
      <!-- a section, a glossary's term, or a group the commands page makes (a job, the shared options) -->
      <xsl:if test="@section and empty($target/s:section[@id = current()/@section]) and empty($target//s:glossary/s:term[@id = current()/@section])                     and not($target//s:commands and current()/@section = ($commands/s:job/@id, 'program-options', 'commands'))">
        <xsl:message terminate="yes">site: {f:where(.)}: a link to the section "{@section}", which the page "{@to}" does not have</xsl:message>
      </xsl:if>
    </xsl:for-each>
    <xsl:for-each select="($site, $pages)//s:fact"><xsl:variable name="resolved" select="f:fact-resolved(.)"/></xsl:for-each>
    <xsl:variable name="news" select="$pages[.//s:news]"/>
    <xsl:if test="count($news) gt 1 or count($pages//s:news) gt 1">
      <xsl:message terminate="yes">site: two blocks list the news (&lt;news&gt;); one page, the news, does</xsl:message>
    </xsl:if>
    <xsl:for-each select="f:posts()">
      <xsl:if test="empty($news)">
        <xsl:message terminate="yes">site: {f:where(.)}: a post (a hero with &lt;published&gt;), and no page lists the news (&lt;news&gt;)</xsl:message>
      </xsl:if>
      <xsl:if test="not(starts-with(@path, $news/@path)) or @path = $news/@path">
        <xsl:message terminate="yes">site: {f:where(.)}: a post served at {@path}, outside the news's path {$news/@path}</xsl:message>
      </xsl:if>
    </xsl:for-each>
    <xsl:variable name="audiences" select="$site/s:audiences/s:audience"/>
    <xsl:for-each select="$pages/s:purpose">
      <xsl:variable name="purpose" select="."/>
      <xsl:for-each select="tokenize(@for)[not(. = $audiences/@id)]">
        <xsl:message terminate="yes">site: {f:where($purpose)}: the audience "{.}", which site.xml does not define</xsl:message>
      </xsl:for-each>
    </xsl:for-each>
    <xsl:for-each select="$pages//(s:purpose, s:section)[@answers]">
      <xsl:variable name="at" select="."/>
      <xsl:for-each select="tokenize(@answers)[not(. = f:needs($audiences))]">
        <xsl:message terminate="yes">site: {f:where($at)}: the need "{.}", which site.xml's audiences do not define</xsl:message>
      </xsl:for-each>
    </xsl:for-each>
  </xsl:template>
  <!-- ===================================================== a page -->
  <xsl:template match="s:page">
    <xsl:param name="preview-path" as="xs:string" select="''"/>
    <xsl:param name="docs-base" as="xs:string" select="''" tunnel="yes"/>
    <html lang="en">
      <head>
        <meta charset="utf-8"/>
        <meta name="viewport" content="width=device-width, initial-scale=1"/>
        <title>{normalize-space(s:title)}</title>
        <meta name="description" content="{normalize-space(s:description)}"/>
        <xsl:if test="$preview-path != '' or @preview = ('true', '1')">
          <meta name="robots" content="noindex"/>
        </xsl:if>
        <xsl:if test="not(@path = '/404')">
          <link rel="canonical" href="{$origin}{@path}"/>
          <link rel="alternate" type="text/markdown" href="{f:md-path(($preview-path[. != ''], @path)[1])}"/>
        </xsl:if>
        <xsl:for-each select="f:feed-page(.)">
          <link rel="alternate" type="application/atom+xml" href="{f:feed-path(.)}" title="{normalize-space(s:title)}"/>
        </xsl:for-each>
        <meta property="og:type" content="{if (s:hero/s:published) then 'article' else 'website'}"/>
        <meta property="og:site_name" content="{$site/s:name}"/>
        <meta property="og:title" content="{normalize-space(s:title)}"/>
        <meta property="og:description" content="{normalize-space(s:description)}"/>
        <meta property="og:url" content="{$origin}{@path}"/>
        <xsl:for-each select="s:hero/s:published">
          <meta property="article:published_time" content="{.}"/>
        </xsl:for-each>
        <!-- A post's share image (<share>): its own alt, or that of the
             image block of the post that shows it. -->
        <xsl:for-each select="s:share">
          <xsl:variable name="alt" select="normalize-space((@alt[normalize-space()], ../descendant::s:image[@src = current()/@src]/@alt)[1])"/>
          <meta property="og:image" content="{$origin}{f:image-path(@src)}"/>
          <meta property="og:image:alt" content="{$alt}"/>
          <meta name="twitter:card" content="summary_large_image"/>
          <meta name="twitter:image" content="{$origin}{f:image-path(@src)}"/>
          <meta name="twitter:image:alt" content="{$alt}"/>
        </xsl:for-each>
        <meta name="color-scheme" content="light dark"/>
        <!-- What the page is for, and whom (README.md, "Audiences and page kinds"). -->
        <xsl:for-each select="s:purpose">
          <meta name="page-kind" content="{@kind}"/>
          <xsl:for-each select="tokenize(@for)">
            <link rel="audience" href="/audiences/{.}.xml"/>
          </xsl:for-each>
          <link rel="voice" href="/voices/{f:voice(@kind)/@id}.xml"/>
        </xsl:for-each>
        <link rel="icon" href="/assets/brand/favicon.svg" type="image/svg+xml"/>
        <link rel="icon" href="/assets/brand/favicon.ico" sizes="any"/>
        <link rel="apple-touch-icon" href="/assets/brand/apple-touch-icon.png"/>
        <xsl:apply-templates select="." mode="head-before-styles"/>
        <link rel="stylesheet" href="/assets/site.css?v={$version}"/>
        <script type="module" src="/assets/components/search.mjs?v={$version}"/>
        <script type="module" src="/assets/components/source-popover.mjs?v={$version}"/>
        <xsl:if test="exists($pages[.//s:glossary])">
          <script type="module" src="/assets/components/glossary.mjs?v={$version}" data-glossary="{$pages[.//s:glossary][1]/@path}"/>
        </xsl:if>
        <xsl:if test="f:is-docs-page(.) or $docs-base != ''">
          <script type="module" src="/assets/components/docs-toc.mjs?v={$version}"/>
        </xsl:if>
        <xsl:apply-templates select="." mode="head-after-styles"/>
        <xsl:if test="$site/s:build/s:vendor">
          <script type="importmap">{$importmap}</script>
        </xsl:if>
        <xsl:if test=".//s:install[count(s:command) gt 1] or .//s:changelog or .//s:program">
          <script type="module" src="/assets/components/tabs.mjs?v={$version}"/>
        </xsl:if>
        <xsl:if test=".//s:code[@language = 'scxml' and @src]">
          <link rel="stylesheet" href="/vendor/scxmljs/dist/themes/tinyactors.css"/>
          <script type="module" src="/assets/components/chart.mjs?v={$version}"/>
        </xsl:if>
        <xsl:if test=".//s:code[not(@language = 'text')] or .//s:commands or .//s:api">
          <script type="module" src="/assets/components/highlight.mjs?v={$version}"/>
        </xsl:if>
        <xsl:if test=".//s:code[parent::s:section or parent::s:example or parent::s:program or parent::s:in or parent::s:more] or .//s:live or .//s:install or .//s:api or .//s:prompt">
          <script type="module" src="/assets/components/copy.mjs?v={$version}"/>
        </xsl:if>
        <xsl:if test=".//s:figure[starts-with(@src, '../images/news/')]">
          <script type="module" src="/assets/components/drawing.mjs?v={$version}"/>
        </xsl:if>
        <xsl:if test=".//s:demo">
          <script type="module" src="/assets/components/demo.mjs?v={$version}"/>
        </xsl:if>
        <xsl:if test=".//s:code[@role = 'output'][@language = $output-formats]">
          <script type="module" src="/assets/components/output.mjs?v={$version}"/>
        </xsl:if>
        <xsl:if test=".//s:latest-post">
          <script type="module" src="/assets/components/when.mjs?v={$version}"/>
        </xsl:if>
        <xsl:if test=".//s:board">
          <script type="module" src="/assets/components/board.mjs?v={$version}"/>
        </xsl:if>
        <xsl:if test=".//s:playground">
          <script type="module" src="/assets/components/playground.mjs?v={$version}"/>
        </xsl:if>
        <xsl:if test=".//s:live">
          <!-- tinyactors's WebAssembly, fetched while the page loads: the live examples need it before their first run. -->
          <link rel="preload" href="/vendor/tinyactors-wasm/tinyactors.wasm" as="fetch" type="application/wasm" crossorigin="anonymous"/>
          <script type="module" src="/assets/components/live.mjs?v={$version}"/>
        </xsl:if>
        <!-- The design system's dark theme is [data-theme="dark"]; follow the reader's setting. -->
        <script>if (matchMedia('(prefers-color-scheme: dark)').matches) document.documentElement.dataset.theme = 'dark';</script>
        <!-- The copywriter's widget, on a device that turned it on at /copywriter/ (site.xml, <build>'s <copywriter>). -->
        <xsl:if test="$site/s:build/s:copywriter">
          <script type="module" xsl:expand-text="no">try{if(localStorage.getItem('tinyactors-copywriter')==='on')import('/copywriter/embed.js')}catch(e){}</script>
        </xsl:if>
      </head>
      <!-- A page that is one application fills the window: its body has the class style/site.css lays out as an app page. -->
      <body>
        <xsl:if test="s:app">
          <xsl:attribute name="class">page--app</xsl:attribute>
        </xsl:if>
        <!-- A post's mood image (<mood>): drawn behind the page, the post printed on paper above it. -->
        <xsl:if test="s:mood">
          <xsl:attribute name="class">page--mood</xsl:attribute>
        </xsl:if>
        <a class="skip" href="#main">Skip to content</a>
        <xsl:for-each select="s:mood">
          <div class="mood" aria-hidden="true">
            <img src="{f:image-path(@src)}" alt="" decoding="async" fetchpriority="low"/>
          </div>
        </xsl:for-each>
        <xsl:call-template name="header">
          <xsl:with-param name="current" select="."/>
        </xsl:call-template>
        <main id="main">
          <xsl:apply-templates select="." mode="main-content"/>
        </main>
        <xsl:call-template name="footer"/>
        <xsl:apply-templates select="." mode="body-end"/>
      </body>
    </html>
  </xsl:template>
  <xsl:template match="s:page" mode="main-content">
    <xsl:param name="docs-base" as="xs:string" select="''" tunnel="yes"/>
    <xsl:choose>
      <xsl:when test="s:command-nav">
        <xsl:apply-templates select="s:hero"/>
        <div class="wrap command-layout">
          <xsl:apply-templates select="s:command-nav" mode="sidebar"/>
          <div class="command-layout__body">
            <xsl:apply-templates select="s:section"/>
            <xsl:apply-templates select="s:command-nav" mode="steps"/>
          </div>
        </div>
      </xsl:when>
      <xsl:when test="f:is-docs-page(.) or $docs-base != ''">
        <xsl:call-template name="docs-layout"/>
      </xsl:when>
      <xsl:otherwise>
        <xsl:apply-templates select="s:hero, s:section, s:reference, s:app"/>
      </xsl:otherwise>
    </xsl:choose>
  </xsl:template>
  <xsl:template match="s:page" mode="docs-rail"/>

  <xsl:template name="docs-layout">
    <xsl:param name="docs-base" as="xs:string" select="''" tunnel="yes"/>
    <xsl:variable name="current" select="."/>
    <xsl:variable name="current-path" select="if ($docs-base != '' and @id = f:docs-page-ids()) then f:docs-preview-path(., $docs-base) else string(@path)"/>
    <xsl:variable name="groups" select="f:docs-nav-groups()"/>
    <xsl:variable name="active-link" select="($groups//s:link[@to = $current/@id])[1]"/>
    <xsl:variable name="crumb-groups" select="$active-link/ancestor::s:group"/>
    <xsl:variable name="pager-group" select="($active-link/parent::s:group, $groups[1])[1]"/>
    <xsl:variable name="pager-links" select="$pager-group/s:link[@to]"/>
    <xsl:variable name="pager-pos" select="index-of($pager-links/@to, string($current/@id))[1]"/>
    <xsl:variable name="prev-link" select="if (exists($pager-pos) and $pager-pos gt 1) then $pager-links[$pager-pos - 1] else ()"/>
    <xsl:variable name="next-link" select="if (exists($pager-pos) and $pager-pos lt count($pager-links)) then $pager-links[$pager-pos + 1] else ()"/>
    <xsl:variable name="toc" select="f:page-toc($current)"/>
    <xsl:variable name="rail" as="node()*"><xsl:apply-templates select="$current" mode="docs-rail"/></xsl:variable>
    <xsl:variable name="has-rail" select="exists($rail)"/>
    <xsl:variable name="is-wide" select="exists(s:reference[empty(s:glossary)] | .//s:board | .//s:playground | s:app)"/>
    <div class="docs-local-bar">
      <div class="docs-local-bar__inner">
        <details class="docs-mobile-disclosure docs-mobile-disclosure--menu">
          <summary class="docs-mobile-disclosure__trigger">
            <svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" width="15" height="15" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
              <line x1="4" x2="20" y1="6" y2="6"/>
              <line x1="4" x2="20" y1="12" y2="12"/>
              <line x1="4" x2="14" y1="18" y2="18"/>
            </svg>
            <span>Docs</span>
          </summary>
          <div class="docs-mobile-disclosure__panel">
            <xsl:call-template name="docs-sidebar-nav">
              <xsl:with-param name="current" select="$current"/>
              <xsl:with-param name="groups" select="$groups"/>
            </xsl:call-template>
          </div>
        </details>
        <xsl:if test="exists($toc)">
          <details class="docs-mobile-disclosure docs-mobile-disclosure--toc">
            <summary class="docs-mobile-disclosure__trigger">
              <span>On this page</span>
              <svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" width="14" height="14" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
                <path d="m6 9 6 6 6-6"/>
              </svg>
            </summary>
            <div class="docs-mobile-disclosure__panel">
              <nav class="docs-toc__nav" aria-label="On this page">
                <xsl:call-template name="docs-toc-list">
                  <xsl:with-param name="items" select="$toc"/>
                </xsl:call-template>
              </nav>
            </div>
          </details>
        </xsl:if>
      </div>
    </div>
    <div class="docs-shell{if ($has-rail) then ' docs-shell--split' else if (empty($toc)) then ' docs-shell--no-toc' else ''}">
      <aside class="docs-sidebar" aria-label="Documentation">
        <div class="docs-sidebar__inner">
          <xsl:call-template name="docs-sidebar-nav">
            <xsl:with-param name="current" select="$current"/>
            <xsl:with-param name="groups" select="$groups"/>
          </xsl:call-template>
        </div>
      </aside>
      <article class="docs-article{if ($is-wide) then ' docs-article--wide' else ''}" aria-labelledby="title">
        <div class="docs-article__inner">
          <xsl:if test="exists($crumb-groups)">
            <nav class="docs-crumbs" aria-label="Breadcrumb">
              <xsl:for-each select="$crumb-groups">
                <xsl:if test="position() gt 1">
                  <span class="docs-crumbs__sep" aria-hidden="true">/</span>
                </xsl:if>
                <xsl:choose>
                  <xsl:when test="exists(s:link[1])">
                    <a href="{f:href(s:link[1], $docs-base)}">
                      <xsl:value-of select="normalize-space(@label)"/>
                    </a>
                  </xsl:when>
                  <xsl:otherwise>
                    <span>
                      <xsl:value-of select="normalize-space(@label)"/>
                    </span>
                  </xsl:otherwise>
                </xsl:choose>
              </xsl:for-each>
              <span class="docs-crumbs__sep" aria-hidden="true">/</span>
              <span class="docs-crumbs__current" aria-current="page">
                <xsl:value-of select="if (exists($active-link)) then normalize-space($active-link) else normalize-space(s:title)"/>
              </span>
            </nav>
          </xsl:if>
          <xsl:if test="exists(s:hero) and empty(s:reference)">
            <header class="docs-header">
              <h1 id="title" class="docs-header__title">
                <xsl:apply-templates select="s:hero/s:headline/node()"/>
              </h1>
              <xsl:if test="exists(s:hero/s:lede)">
                <p class="docs-header__lede">
                  <xsl:apply-templates select="s:hero/s:lede/node()"/>
                </p>
              </xsl:if>
            </header>
          </xsl:if>
          <div class="docs-content"><xsl:choose><xsl:when test="$has-rail"><div class="docs-split"><div class="docs-split__main"><xsl:apply-templates select="s:reference, s:section, s:app"/></div><aside class="docs-split__rail" aria-label="Quick reference"><xsl:sequence select="$rail"/></aside></div></xsl:when><xsl:otherwise><xsl:apply-templates select="s:reference, s:section, s:app"/></xsl:otherwise></xsl:choose></div>
          <footer class="docs-article__foot">
            <div class="docs-article__meta">
              <a class="docs-meta-link" href="{f:md-path($current-path)}">View as Markdown</a>
            </div>
            <xsl:if test="exists($prev-link) or exists($next-link)">
              <nav class="docs-pager" aria-label="Page navigation">
                <div class="docs-pager__slot">
                  <xsl:if test="exists($prev-link)">
                    <a class="docs-pager__link docs-pager__link--prev" href="{f:href($prev-link, $docs-base)}">
                      <span class="docs-pager__dir">← Previous</span>
                      <span class="docs-pager__title">
                        <xsl:value-of select="normalize-space($prev-link)"/>
                      </span>
                    </a>
                  </xsl:if>
                </div>
                <div class="docs-pager__slot docs-pager__slot--next">
                  <xsl:if test="exists($next-link)">
                    <a class="docs-pager__link docs-pager__link--next" href="{f:href($next-link, $docs-base)}">
                      <span class="docs-pager__dir">Next →</span>
                      <span class="docs-pager__title">
                        <xsl:value-of select="normalize-space($next-link)"/>
                      </span>
                    </a>
                  </xsl:if>
                </div>
              </nav>
            </xsl:if>
          </footer>
        </div>
      </article>
      <xsl:if test="exists($toc) and not($has-rail)">
        <aside class="docs-toc" aria-label="On this page">
          <div class="docs-toc__inner">
            <p class="docs-toc__title">On this page</p>
            <nav class="docs-toc__nav" aria-label="Table of contents">
              <xsl:call-template name="docs-toc-list">
                <xsl:with-param name="items" select="$toc"/>
              </xsl:call-template>
            </nav>
            <div class="docs-toc__util">
              <a href="{f:md-path($current-path)}">View as Markdown</a>
              <a href="#main">Back to top ↑</a>
            </div>
          </div>
        </aside>
      </xsl:if>
    </div>
  </xsl:template>
  <xsl:template name="docs-toc-list">
    <xsl:param name="items" as="map(*)*"/>
    <ul class="docs-toc__list" role="list">
      <xsl:for-each select="$items">
        <xsl:variable name="entry" select="."/>
        <li>
          <a class="docs-toc__link" href="#{$entry?id}">
            <xsl:value-of select="$entry?label"/>
          </a>
          <xsl:for-each select="$entry?children">
            <a class="docs-toc__link docs-toc__link--sub" href="#{.?id}">
              <xsl:value-of select=".?label"/>
            </a>
          </xsl:for-each>
        </li>
      </xsl:for-each>
    </ul>
  </xsl:template>
  <xsl:template name="docs-sidebar-nav">
    <xsl:param name="current" as="element(s:page)"/>
    <xsl:param name="groups" as="element(s:group)*"/>
    <xsl:param name="docs-base" as="xs:string" select="''" tunnel="yes"/>
    <nav class="docs-nav" aria-label="Documentation sections">
      <xsl:for-each select="$groups">
        <xsl:variable name="is-first" select="position() = 1"/>
        <xsl:variable name="has-active" select="exists(.//s:link[@to = $current/@id])"/>
        <xsl:choose>
          <xsl:when test="$is-first">
            <div class="docs-nav__group">
              <p class="docs-nav__heading">
                <xsl:value-of select="normalize-space(@label)"/>
              </p>
              <xsl:call-template name="docs-sidebar-items">
                <xsl:with-param name="items" select="*"/>
                <xsl:with-param name="current" select="$current"/>
              </xsl:call-template>
            </div>
          </xsl:when>
          <xsl:otherwise>
            <details class="docs-nav__details">
              <xsl:if test="$has-active">
                <xsl:attribute name="open">open</xsl:attribute>
              </xsl:if>
              <summary class="docs-nav__summary">
                <xsl:value-of select="normalize-space(@label)"/>
              </summary>
              <xsl:call-template name="docs-sidebar-items">
                <xsl:with-param name="items" select="*"/>
                <xsl:with-param name="current" select="$current"/>
              </xsl:call-template>
            </details>
          </xsl:otherwise>
        </xsl:choose>
      </xsl:for-each>
    </nav>
  </xsl:template>
  <xsl:template name="docs-sidebar-items">
    <xsl:param name="items" as="element()*"/>
    <xsl:param name="current" as="element(s:page)"/>
    <xsl:param name="docs-base" as="xs:string" select="''" tunnel="yes"/>
    <xsl:if test="exists($items[self::s:link])">
      <ul class="docs-nav__list" role="list">
        <xsl:for-each select="$items[self::s:link]">
          <xsl:variable name="active" select="@to = $current/@id"/>
          <li>
            <a class="docs-nav__link{if ($active) then ' docs-nav__link--active' else ''}" href="{f:href(., $docs-base)}">
              <xsl:if test="$active">
                <xsl:attribute name="aria-current">page</xsl:attribute>
              </xsl:if>
              <xsl:apply-templates select="." mode="text"/>
            </a>
          </li>
        </xsl:for-each>
      </ul>
    </xsl:if>
    <xsl:for-each select="$items[self::s:group]">
      <xsl:variable name="sub-active" select="exists(.//s:link[@to = $current/@id])"/>
      <details class="docs-nav__details docs-nav__details--nested">
        <xsl:if test="$sub-active or @label = 'Reference'">
          <xsl:attribute name="open">open</xsl:attribute>
        </xsl:if>
        <summary class="docs-nav__summary">
          <xsl:value-of select="normalize-space(@label)"/>
        </summary>
        <xsl:call-template name="docs-sidebar-items">
          <xsl:with-param name="items" select="*"/>
          <xsl:with-param name="current" select="$current"/>
        </xsl:call-template>
      </details>
    </xsl:for-each>
  </xsl:template>
  <!-- ===================================================== a site's hooks

       A site's own stylesheet imports this one and overrides these to add
       what only it has (tinyactors.dev's render/site.xsl: the home page's
       motion, its hero's exhibit, the presence ants). By default they add
       nothing. -->
  <!-- In a page's head, before and after the site's stylesheet. -->
  <xsl:template match="s:page" mode="head-before-styles head-after-styles"/>
  <!-- At the end of a page's body, after its footer. -->
  <xsl:template match="s:page" mode="body-end"/>
  <!-- Pages a site makes from data of its own (tinyscript.tinyactors.dev's
       reference, from tinyscript's specification), in its own stylesheet;
       the kit validates each against the content's schema. -->
  <xsl:function name="f:site-pages" as="element(s:page)*">
    <xsl:sequence select="()"/>
  </xsl:function>
  <!-- The action of a hero that the hero shows as an exhibit of its own,
       not among its actions, and how it shows it (mode hero-exhibit). -->
  <xsl:function name="f:hero-exhibit" as="element(s:action)*">
    <xsl:param name="hero" as="element(s:hero)"/>
    <xsl:sequence select="()"/>
  </xsl:function>
  <!-- Whether the site's menus include Home and each page's document table
       of contents; a site's own stylesheet overrides this to true(). -->
  <xsl:function name="f:menu-toc" as="xs:boolean">
    <xsl:sequence select="false()"/>
  </xsl:function>
  <xsl:template name="header">
    <xsl:param name="current" as="element(s:page)"/>
    <header class="site-header">
      <div class="wrap site-header__row">
        <a class="wordmark" href="/" aria-label="{$site/s:name}, home">
          <picture>
            <source srcset="/assets/brand/logo-mark-dark.svg" media="(prefers-color-scheme: dark)"/>
            <img src="/assets/brand/logo-mark.svg" alt="" width="28" height="28"/>
          </picture>
          <span>{$site/s:name}</span>
        </a>
        <ta-search class="site-search" src="/search.xml" placeholder="Search {$site/s:name}…"/>
        <nav class="site-nav" aria-label="Site">
          <xsl:call-template name="nav-links">
            <xsl:with-param name="current" select="$current"/>
            <xsl:with-param name="menu" select="false()"/>
          </xsl:call-template>
        </nav>
        <!-- On a phone the links do not fit beside the wordmark: they open
             from a menu, so the sticky header stays one row. The floating
             button opens the same links, but floats where a reader may
             not look for them. -->
        <button class="site-menu" type="button" popovertarget="site-menu">Menu</button>
        <nav class="site-menu__links" id="site-menu" popover="" aria-label="Site">
          <xsl:call-template name="nav-links">
            <xsl:with-param name="current" select="$current"/>
            <xsl:with-param name="toc" select="f:menu-toc()"/>
          </xsl:call-template>
        </nav>
      </div>
    </header>
  </xsl:template>
  <!-- The navigation. The header's row (menu false) shows a group as one
       link, its label to its first page; a menu shows groups recursively as
       disclosures open on the active branch, and when toc is true also
       includes Home and each page's document table of contents. -->
  <xsl:template name="nav-links">
    <xsl:param name="current" as="element(s:page)"/>
    <xsl:param name="menu" as="xs:boolean" select="true()"/>
    <xsl:param name="toc" as="xs:boolean" select="false()"/>
    <xsl:if test="$menu and $toc">
      <xsl:variable name="home" select="$pages[@path = '/'][1]"/>
      <xsl:if test="exists($home)">
        <xsl:call-template name="nav-page-entry">
          <xsl:with-param name="page" select="$home"/>
          <xsl:with-param name="href" select="'/'"/>
          <xsl:with-param name="label" select="'Home'"/>
          <xsl:with-param name="current" select="$current"/>
          <xsl:with-param name="toc" select="true()"/>
        </xsl:call-template>
      </xsl:if>
    </xsl:if>
    <xsl:call-template name="nav-items">
      <xsl:with-param name="items" select="$site/s:nav/*"/>
      <xsl:with-param name="current" select="$current"/>
      <xsl:with-param name="menu" select="$menu"/>
      <xsl:with-param name="toc" select="$toc"/>
    </xsl:call-template>
  </xsl:template>
  <xsl:template name="nav-items">
    <xsl:param name="items" as="element()*"/>
    <xsl:param name="current" as="element(s:page)"/>
    <xsl:param name="menu" as="xs:boolean" select="true()"/>
    <xsl:param name="toc" as="xs:boolean" select="false()"/>
    <xsl:param name="docs-base" as="xs:string" select="''" tunnel="yes"/>
    <xsl:for-each select="$items">
      <xsl:choose>
        <xsl:when test="self::s:link">
          <xsl:call-template name="nav-link">
            <xsl:with-param name="current" select="$current"/>
            <xsl:with-param name="toc" select="$menu and $toc"/>
          </xsl:call-template>
        </xsl:when>
        <xsl:when test="not($menu)">
          <a href="{f:href(s:link[1], $docs-base)}">
            <xsl:if test="f:in-group(., $current)">
              <xsl:attribute name="aria-current">page</xsl:attribute>
            </xsl:if>
            {normalize-space(@label)}
          </a>
        </xsl:when>
        <xsl:otherwise>
          <details class="nav-group">
            <xsl:if test="f:in-group(., $current)">
              <xsl:attribute name="open" select="'open'"/>
            </xsl:if>
            <summary>
              <a class="nav-group__label" href="{f:href(s:link[1], $docs-base)}">
              <xsl:if test="f:in-group(., $current)"><xsl:attribute name="aria-current" select="'page'"/></xsl:if>{normalize-space(@label)}</a>
            </summary>
            <div class="nav-group__links">
              <xsl:call-template name="nav-items">
                <xsl:with-param name="items" select="*"/>
                <xsl:with-param name="current" select="$current"/>
                <xsl:with-param name="menu" select="true()"/>
                <xsl:with-param name="toc" select="$toc"/>
              </xsl:call-template>
            </div>
          </details>
        </xsl:otherwise>
      </xsl:choose>
    </xsl:for-each>
  </xsl:template>
  <!-- A page is in a group of the navigation when the group (or any nested
       group inside it) links to it, or when its path is under a group's
       first page's path (a command's page under /cli/, a guide under /guides/). -->
  <xsl:function name="f:in-group" as="xs:boolean">
    <xsl:param name="group" as="element(s:group)"/>
    <xsl:param name="current" as="element(s:page)"/>
    <xsl:variable name="indices" select="($group, $group//s:group) ! string(f:href(s:link[1]))"/>
    <xsl:sequence select="$group//s:link/@to = $current/@id                           or (some $index in $indices satisfies $index != '/' and starts-with(string($current/@path), $index))"/>
  </xsl:function>
  <!-- Document table of contents for a page: each section heading (with
       board phase sub-headings when the section holds a board) or glossary
       terms on a glossary reference page. -->
  <xsl:function name="f:page-toc" as="map(*)*">
    <xsl:param name="page" as="element(s:page)"/>
    <xsl:for-each select="$page/s:section[@id][s:heading]">
      <xsl:variable name="board-groups" as="map(*)*">
        <xsl:for-each select="s:board">
          <xsl:for-each select="f:bar-data(.)/bd:group">
            <xsl:sequence select="map { 'id': 'board-' || string(@id), 'label': string(@id) || ' ' || normalize-space(@title), 'children': () }"/>
          </xsl:for-each>
        </xsl:for-each>
      </xsl:variable>
      <xsl:variable name="heading-text" as="xs:string*"><xsl:apply-templates select="s:heading/node()" mode="text"/></xsl:variable>
      <xsl:sequence select="map { 'id': string(@id), 'label': normalize-space(string-join($heading-text, '')), 'children': $board-groups }"/>
    </xsl:for-each>
    <xsl:for-each select="$page/s:reference/s:glossary/s:term[@id]">
      <xsl:sequence select="map { 'id': string(@id), 'label': normalize-space(s:name), 'children': () }"/>
    </xsl:for-each>
  </xsl:function>
  <xsl:template name="nav-link">
    <xsl:param name="current" as="element(s:page)"/>
    <xsl:param name="toc" as="xs:boolean" select="false()"/>
    <xsl:param name="docs-base" as="xs:string" select="''" tunnel="yes"/>
    <xsl:variable name="target" select="if (@to) then $pages[@id = current()/@to][1] else ()"/>
    <xsl:variable name="posts" select="if ($toc and exists($target) and exists($target//s:news)) then f:posts() else ()"/>
    <xsl:choose>
      <xsl:when test="exists($posts)">
        <details class="nav-group">
          <xsl:if test="$target/@id = $current/@id or $posts/@id = $current/@id">
            <xsl:attribute name="open" select="'open'"/>
          </xsl:if>
          <summary>
            <a class="nav-group__label" href="{f:href(., $docs-base)}">
              <xsl:if test="$target/@id = $current/@id or $posts/@id = $current/@id">
                <xsl:attribute name="aria-current" select="'page'"/>
              </xsl:if>
              <xsl:apply-templates select="." mode="text"/>
            </a>
          </summary>
          <div class="nav-group__links">
            <xsl:for-each select="$posts">
              <xsl:call-template name="nav-page-entry">
                <xsl:with-param name="page" select="."/>
                <xsl:with-param name="href" select="string(@path)"/>
                <xsl:with-param name="label" select="normalize-space(s:hero/s:headline)"/>
                <xsl:with-param name="current" select="$current"/>
                <xsl:with-param name="toc" select="true()"/>
              </xsl:call-template>
            </xsl:for-each>
          </div>
        </details>
      </xsl:when>
      <xsl:when test="$toc and exists($target)">
        <xsl:variable name="label">
          <xsl:apply-templates select="." mode="text"/>
        </xsl:variable>
        <xsl:call-template name="nav-page-entry">
          <xsl:with-param name="page" select="$target"/>
          <xsl:with-param name="href" select="f:href(., $docs-base)"/>
          <xsl:with-param name="label" select="normalize-space(string($label))"/>
          <xsl:with-param name="current" select="$current"/>
          <xsl:with-param name="toc" select="true()"/>
        </xsl:call-template>
      </xsl:when>
      <xsl:otherwise>
        <a href="{f:href(., $docs-base)}">
          <xsl:if test="@to = $current/@id">
            <xsl:attribute name="aria-current">page</xsl:attribute>
          </xsl:if>
          <xsl:apply-templates select="." mode="text"/>
        </a>
      </xsl:otherwise>
    </xsl:choose>
  </xsl:template>
  <xsl:template name="nav-page-entry">
    <xsl:param name="page" as="element(s:page)"/>
    <xsl:param name="href" as="xs:string"/>
    <xsl:param name="label" as="xs:string"/>
    <xsl:param name="current" as="element(s:page)"/>
    <xsl:param name="toc" as="xs:boolean" select="true()"/>
    <xsl:variable name="entries" select="if ($toc) then f:page-toc($page) else ()"/>
    <xsl:variable name="is-current" select="$page/@id = $current/@id"/>
    <xsl:choose>
      <xsl:when test="exists($entries)">
        <details class="nav-group nav-group--page">
          <xsl:if test="$is-current">
            <xsl:attribute name="open" select="'open'"/>
          </xsl:if>
          <summary>
            <a class="nav-group__label" href="{$href}">
            <xsl:if test="$is-current"><xsl:attribute name="aria-current" select="'page'"/></xsl:if>{$label}</a>
          </summary>
          <div class="nav-toc">
            <xsl:variable name="prefix" select="if ($is-current) then '#' else $page/@path || '#'"/>
            <xsl:for-each select="$entries">
              <xsl:variable name="children" select="?children"/>
              <a class="nav-toc__link" href="{$prefix}{?id}">{?label}</a>
              <xsl:if test="exists($children)">
                <div class="nav-toc__children">
                  <xsl:for-each select="$children">
                    <a class="nav-toc__link nav-toc__link--sub" href="{$prefix}{?id}">{?label}</a>
                  </xsl:for-each>
                </div>
              </xsl:if>
            </xsl:for-each>
          </div>
        </details>
      </xsl:when>
      <xsl:otherwise>
        <a href="{$href}">
          <xsl:if test="$is-current">
            <xsl:attribute name="aria-current">page</xsl:attribute>
          </xsl:if>
          {$label}
        </a>
      </xsl:otherwise>
    </xsl:choose>
  </xsl:template>
  <xsl:template name="footer">
    <footer class="site-footer">
      <div class="wrap site-footer__row">
        <div class="site-footer__note">
          <picture>
            <source srcset="/assets/brand/logo-mark-dark.svg" media="(prefers-color-scheme: dark)"/>
            <img src="/assets/brand/logo-mark.svg" alt="" width="20" height="20"/>
          </picture>
          <p>
            <xsl:apply-templates select="$site/s:footer/s:note/node()"/>
          </p>
        </div>
        <nav class="site-footer__links" aria-label="Elsewhere">
          <xsl:for-each select="$site/s:footer/s:links/s:link">
            <a href="{f:href(.)}">
              <xsl:apply-templates select="." mode="text"/>
            </a>
          </xsl:for-each>
        </nav>
      </div>
    </footer>
  </xsl:template>
  <!-- ===================================================== the hero -->
  <!-- The hero is the page's one drafting sheet: a frame with registration
       marks on the construction grid. -->
  <xsl:template match="s:hero">
    <section class="hero{if (s:playground) then ' hero--scene' else ''}" aria-labelledby="title">
      <div class="wrap">
        <div class="ta-sheet ta-sheet--grid hero__sheet">
          <div class="ta-sheet__frame">
            <xsl:for-each select="'tl', 'tr', 'bl', 'br'">
              <span class="ta-sheet__reg ta-sheet__reg--{.}" aria-hidden="true">
                <i/>
              </span>
            </xsl:for-each>
            <div class="ta-sheet__body hero__body">
              <h1 id="title" class="hero__headline">
                <xsl:apply-templates select="s:headline/node()"/>
              </h1>
              <p class="hero__lede">
                <xsl:apply-templates select="s:lede/node()"/>
              </p>
              <xsl:variable name="exhibit" select="f:hero-exhibit(.)"/>
              <xsl:apply-templates select="s:stats, s:progress, s:author, s:install, s:actions, s:playground">
                <xsl:with-param name="exclude" select="$exhibit"/>
              </xsl:apply-templates>
              <xsl:apply-templates select="$exhibit" mode="hero-exhibit"/>
            </div>
          </div>
        </div>
      </div>
    </section>
    <xsl:apply-templates select="s:latest-post"/>
  </xsl:template>
  <!-- An application page: the tool's name for screen readers, then the
       application, full-bleed below the site's header. -->
  <xsl:template match="s:app">
    <section class="app" aria-labelledby="title">
      <h1 id="title" class="app__name">
        <xsl:apply-templates select="s:name/node()"/>
      </h1>
      <xsl:apply-templates select="s:playground"/>
    </section>
  </xsl:template>
  <!-- A reference page: its name, the facts the reader came for, then
       the blocks, with no hero to scroll past. -->
  <xsl:template match="s:reference">
    <section class="reference" aria-labelledby="title">
      <div class="wrap">
        <header class="reference__head">
          <h1 id="title" class="reference__headline">
            <xsl:apply-templates select="s:headline/node()"/>
          </h1>
          <xsl:apply-templates select="s:versions"/>
        </header>
        <div class="section__body">
          <xsl:apply-templates select="* except (s:headline, s:versions)"/>
        </div>
      </div>
    </section>
  </xsl:template>
  <!-- Each package's newest version, linking to its release below. -->
  <xsl:template match="s:versions">
    <ul class="versions">
      <xsl:for-each select="$site/s:packages/s:package">
        <xsl:variable name="release" select="f:releases(.)[1]"/>
        <li>
          <a href="#{@id}-{translate($release?version, '.', '-')}">
            <xsl:sequence select="f:platform(.)"/>
            <code>{.} {$release?version}</code>
          </a>
        </li>
      </xsl:for-each>
    </ul>
  </xsl:template>
  <!-- Who wrote the page: the portrait beside the name, which links to
       where to find them. The portrait's alt is empty: the name is next
       to it. -->
  <xsl:template match="s:author">
    <p class="hero__author">
      <img src="{f:image-path(@src)}" alt="" width="48" height="48"/>
      <a href="{@href}">{normalize-space(.)}</a>
      <xsl:apply-templates select="../s:published"/>
    </p>
  </xsl:template>
  <!-- A post's date, beside its author's name. -->
  <xsl:template match="s:published">
    <time class="hero__date" datetime="{.}">{f:date(.)}</time>
  </xsl:template>
  <!-- The news, newest first: each post and each release, its kind's
       word beside its date. A post links its page by its headline and
       names its author; a release links its section on the changelog
       page and quotes its summary's first paragraph. -->
  <xsl:template match="s:news">
    <xsl:variable name="news" select="."/>
    <ol class="news">
      <xsl:for-each select="f:news()">
        <li class="news__item news__item--{?kind}">
          <xsl:choose>
            <xsl:when test="?kind = 'post'">
              <xsl:variable name="post" select="?page"/>
              <h2 class="news__title">
                <a href="{$post/@path}">
                  <xsl:apply-templates select="$post/s:hero/s:headline/node()"/>
                </a>
              </h2>
              <p class="news__meta"><span class="news__kind">{normalize-space($news/s:post)}</span> <time datetime="{?date}">{f:date(?date)}</time> · {normalize-space($post/s:hero/s:author)}</p>
              <p class="news__summary">{normalize-space($post/s:description)}</p>
            </xsl:when>
            <xsl:otherwise>
              <h2 class="news__title">
                <a href="{?href}">{?title}</a>
              </h2>
              <p class="news__meta">
                <span class="news__kind">{normalize-space($news/s:release)}</span>
                <time datetime="{?date}">{f:date(?date)}</time>
              </p>
              <xsl:if test="?summary">
                <p class="news__summary">
                  <xsl:sequence select="f:inline(?summary)"/>
                </p>
              </xsl:if>
            </xsl:otherwise>
          </xsl:choose>
        </li>
      </xsl:for-each>
    </ol>
  </xsl:template>
  <!-- The newest post, in one line across the page: one link of its
       picture and the headline, which the whole row is (the link's
       overlay covers it), then its date at the right, a toggle between
       the date as a person says it and the date itself (<ta-when>,
       components/when.mjs; without scripts, the date itself), above the
       overlay so a click on it toggles and does not follow the link. The picture is the
       post's share image as a small card with the author's portrait on
       its corner, or the portrait alone for a post without one; neither
       has an alt, since the headline is beside them. -->
  <xsl:template match="s:latest-post">
    <xsl:variable name="post" select="f:posts()[1]"/>
    <xsl:if test="empty($post)">
      <xsl:message terminate="yes">site: {f:where(.)}: a &lt;latest-post&gt;, and the site has no post</xsl:message>
    </xsl:if>
    <xsl:variable name="date" select="string($post/s:hero/s:published)"/>
    <aside class="latest" aria-label="{normalize-space($post/s:hero/s:headline)}">
      <div class="wrap latest__row">
        <a class="latest__link" href="{$post/@path}">
          <xsl:choose>
            <xsl:when test="$post/s:share">
              <span class="latest__picture">
                <img class="latest__share" src="{f:image-path($post/s:share/@src)}" alt="" width="96" height="50" decoding="async"/>
                <img class="latest__avatar latest__avatar--bubble" src="{f:image-path($post/s:hero/s:author/@src)}" alt="" width="28" height="28"/>
              </span>
            </xsl:when>
            <xsl:otherwise>
              <img class="latest__avatar" src="{f:image-path($post/s:hero/s:author/@src)}" alt="" width="40" height="40"/>
            </xsl:otherwise>
          </xsl:choose>
          <span class="latest__title">
            <xsl:apply-templates select="$post/s:hero/s:headline/node()"/>
          </span>
        </a>
        <ta-when class="latest__when">
          <button type="button" aria-pressed="true" disabled="">
            <span class="latest__relative"/>
            <time class="latest__date" datetime="{$date}">{$date}</time>
          </button>
        </ta-when>
      </div>
    </aside>
  </xsl:template>
  <!-- A post's picture, with what it shows as its alt, and its caption
       under it. -->
  <xsl:template match="s:image">
    <figure class="image">
      <img src="{f:image-path(@src)}" alt="{normalize-space(@alt)}" loading="lazy" decoding="async"/>
      <xsl:for-each select="s:caption">
        <figcaption class="image__caption">
          <xsl:apply-templates/>
        </figcaption>
      </xsl:for-each>
    </figure>
  </xsl:template>
  <!-- ===================================================== audiences -->
  <!-- Each audience of site.xml as /audiences/<id>.xml, and their index,
       in the format of schema/audience.xsd (copied beside them by the
       build): what a page's <link rel="audience"> names. -->
  <xsl:template name="audiences">
    <xsl:for-each select="$site/s:audiences/s:audience">
      <xsl:result-document href="audiences/{@id}.xml" method="xml" indent="yes">
        <audience xmlns="https://www.tinyactors.dev/ns/audience" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" id="{@id}" xsi:schemaLocation="https://www.tinyactors.dev/ns/audience audience.xsd">
          <xsl:for-each select="s:name, s:description, s:knows, s:want, s:task, s:objection">
            <xsl:element name="{local-name()}" namespace="https://www.tinyactors.dev/ns/audience">
              <xsl:copy-of select="@id"/>
              <xsl:value-of select="normalize-space(.)"/>
            </xsl:element>
          </xsl:for-each>
        </audience>
      </xsl:result-document>
    </xsl:for-each>
    <xsl:result-document href="audiences/index.xml" method="xml" indent="yes">
      <audiences xmlns="https://www.tinyactors.dev/ns/audience" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" xsi:schemaLocation="https://www.tinyactors.dev/ns/audience audience.xsd">
        <xsl:for-each select="$site/s:audiences/s:audience">
          <item id="{@id}" href="{@id}.xml">{normalize-space(s:name)}</item>
        </xsl:for-each>
      </audiences>
    </xsl:result-document>
  </xsl:template>
  <!-- ===================================================== voices -->
  <!-- Each voice of site.xml as /voices/<id>.xml, its rules whole (an
       extended voice's first, those of the same id replaced), and their
       index, in the format of schema/voice.xsd (copied beside them by the
       build): what a page's <link rel="voice"> names. -->
  <xsl:template name="voices">
    <xsl:for-each select="$site/s:voices/s:voice">
      <xsl:result-document href="voices/{@id}.xml" method="xml" indent="yes">
        <voice xmlns="https://www.tinyactors.dev/ns/voice" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" id="{@id}" kinds="{normalize-space(@kinds)}" xsi:schemaLocation="https://www.tinyactors.dev/ns/voice voice.xsd">
          <name>{normalize-space(s:name)}</name>
          <description>{normalize-space(s:description)}</description>
          <xsl:for-each select="f:voice-rules(.)">
            <rule id="{@id}">{normalize-space(.)}</rule>
          </xsl:for-each>
        </voice>
      </xsl:result-document>
    </xsl:for-each>
    <xsl:result-document href="voices/index.xml" method="xml" indent="yes">
      <voices xmlns="https://www.tinyactors.dev/ns/voice" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" xsi:schemaLocation="https://www.tinyactors.dev/ns/voice voice.xsd">
        <xsl:for-each select="$site/s:voices/s:voice">
          <item id="{@id}" href="{@id}.xml" kinds="{normalize-space(@kinds)}">{normalize-space(s:name)}</item>
        </xsl:for-each>
      </voices>
    </xsl:result-document>
  </xsl:template>
  <!-- A voice's rules in order: those of the voice it extends, each
       replaced by its own of the same id, then its others. -->
  <xsl:function name="f:voice-rules" as="element(s:rule)*">
    <xsl:param name="voice" as="element(s:voice)"/>
    <xsl:variable name="base" select="$site/s:voices/s:voice[@id = $voice/@extends]"/>
    <xsl:variable name="inherited" select="if ($base) then f:voice-rules($base) else ()"/>
    <xsl:sequence select="$inherited ! (let $r := . return ($voice/s:rule[@id = $r/@id], $r)[1]),                           $voice/s:rule[not(@id = $inherited/@id)]"/>
  </xsl:function>
  <!-- The voice a kind of page is written in. -->
  <xsl:function name="f:voice" as="element(s:voice)">
    <xsl:param name="kind" as="xs:string"/>
    <xsl:sequence select="$site/s:voices/s:voice[not(@role = 'alternate')][tokenize(@kinds) = $kind]"/>
  </xsl:function>
  <!-- ===================================================== sections -->
  <!-- The numbers behind the hero's claim: each value large, its label
       under it, linking to where it was measured. -->
  <xsl:template match="s:stats">
    <xsl:param name="docs-base" as="xs:string" select="''" tunnel="yes"/>
    <dl class="stats">
      <xsl:for-each select="s:stat">
        <div class="stats__item">
          <dt class="stats__value">
            <xsl:apply-templates select="s:value/node()"/>
          </dt>
          <dd class="stats__label">
            <a href="{f:href(., $docs-base)}">{normalize-space(s:label)}</a>
          </dd>
        </div>
      </xsl:for-each>
    </dl>
  </xsl:template>
  <!-- Claims of equal weight, side by side as cards: the name links to
       the proof, and the whole card follows it. -->
  <xsl:template match="s:features">
    <xsl:param name="docs-base" as="xs:string" select="''" tunnel="yes"/>
    <ul class="features features--{count(s:feature)}" role="list">
      <xsl:for-each select="s:feature">
        <li class="feature">
          <h3 class="feature__name">
            <a class="feature__link" href="{f:href(., $docs-base)}">
              <xsl:apply-templates select="s:name/node()"/>
            </a>
          </h3>
          <p class="feature__text">
            <xsl:apply-templates select="s:text/node()"/>
          </p>
        </li>
      </xsl:for-each>
    </ul>
  </xsl:template>
  <!-- A <progress> or <comparison>'s data: its XML file (data/*.xml,
       valid against kit/schema/bars.xsd), and the rows `rows` names, in
       that order, else all of them. -->
  <xsl:function name="f:bar-data" as="element()">
    <xsl:param name="bars" as="element()"/>
    <xsl:sequence select="doc(resolve-uri($bars/@src, base-uri($bars)))/*"/>
  </xsl:function>
  <xsl:function name="f:bar-rows" as="element(b:row)*">
    <xsl:param name="bars" as="element()"/>
    <xsl:variable name="all" select="f:bar-data($bars)/b:row"/>
    <xsl:variable name="ids" select="tokenize($bars/@rows)"/>
    <xsl:for-each select="$ids[not(. = $all/@id)]">
      <xsl:message terminate="yes">site: {f:where($bars)}: no row "{.}" in {$bars/@src}</xsl:message>
    </xsl:for-each>
    <xsl:sequence select="if (exists($ids)) then $ids ! (let $id := . return $all[@id = $id]) else $all"/>
  </xsl:function>
  <xsl:function name="f:share" as="xs:double">
    <xsl:param name="row" as="element(b:row)"/>
    <xsl:sequence select="xs:double($row/@done) div xs:double($row/@of)"/>
  </xsl:function>
  <xsl:function name="f:percent" as="xs:string">
    <xsl:param name="ratio" as="xs:double"/>
    <xsl:sequence select="format-number(100 * $ratio, '0.0') || '%'"/>
  </xsl:function>
  <!-- How the first competitor of a comparison row compares with the second,
       shared between <comparison> and inline <metric as="delta">. -->
  <xsl:function name="f:comparison-verdict" as="xs:string">
    <xsl:param name="data" as="element(b:comparison)"/>
    <xsl:param name="row" as="element(b:row)"/>
    <xsl:variable name="values" select="$row/b:value ! xs:double(.)"/>
    <xsl:variable name="lower" select="$data/@better = 'lower'"/>
    <xsl:variable name="change" select="1 - $values[1] div $values[2]"/>
    <xsl:variable name="times" select="$values[2] div $values[1]"/>
    <xsl:sequence select="if ($data/@measure = 'time')                           then (if ($times ge 1) then format-number($times, '0.0') || '× faster'                                 else format-number(1 div $times, '0.0') || '× slower')                           else if ($lower) then f:percent(abs($change)) || (if ($change ge 0) then ' fewer' else ' more')                           else f:percent(abs($change)) || (if ($change le 0) then ' higher' else ' lower')"/>
  </xsl:function>
  <!-- Resolve an inline <metric> against its bars.xsd data file: returns
       { text, raw, about } so HTML renders <data class="metric" value title>
       and Markdown renders the exact same resolved string. -->
  <xsl:function name="f:metric-resolved" as="map(xs:string, xs:string)">
    <xsl:param name="metric" as="element(s:metric)"/>
    <xsl:variable name="data" select="f:bar-data($metric)"/>
    <xsl:variable name="about" select="normalize-space($data/b:about)"/>
    <xsl:variable name="kind" select="local-name($data)"/>
    <xsl:variable name="as" select="if ($metric/@as) then string($metric/@as)                                     else if ($kind = 'progress') then 'percent'                                     else 'delta'"/>
    <xsl:choose>
      <xsl:when test="$kind = 'progress'">
        <xsl:if test="not($as = ('percent', 'done', 'of', 'fraction'))">
          <xsl:message terminate="yes">site: {f:where($metric)}: &lt;metric as="{$as}"&gt; is not valid for a progress file ({$metric/@src})</xsl:message>
        </xsl:if>
        <xsl:variable name="row" select="$data/b:row[@id = $metric/@row][1]"/>
        <xsl:if test="empty($row)">
          <xsl:message terminate="yes">site: {f:where($metric)}: no row "{$metric/@row}" in {$metric/@src}</xsl:message>
        </xsl:if>
        <xsl:variable name="done" select="xs:integer($row/@done)"/>
        <xsl:variable name="of" select="xs:integer($row/@of)"/>
        <xsl:variable name="share" select="f:share($row)"/>
        <xsl:sequence select="map {           'about': $about,           'raw': if ($as = 'done') then string($done)                  else if ($as = 'of') then string($of)                  else format-number($share, '0.######'),           'text': if ($as = 'percent') then f:percent($share)                   else if ($as = 'done') then format-number($done, '#,##0')                   else if ($as = 'of') then format-number($of, '#,##0')                   else format-number($done, '#,##0') || ' of ' || format-number($of, '#,##0')         }"/>
      </xsl:when>
      <xsl:when test="$kind = 'comparison'">
        <xsl:if test="not($as = ('delta', 'wins'))">
          <xsl:message terminate="yes">site: {f:where($metric)}: &lt;metric as="{$as}"&gt; is not valid for a comparison file ({$metric/@src})</xsl:message>
        </xsl:if>
        <xsl:choose>
          <xsl:when test="$as = 'wins'">
            <xsl:variable name="lower" select="$data/@better = 'lower'"/>
            <xsl:variable name="total" select="count($data/b:row)"/>
            <xsl:variable name="won" select="count($data/b:row[let $v := b:value ! xs:double(.) return if ($lower) then $v[1] le $v[2] else $v[1] ge $v[2]])"/>
            <xsl:sequence select="map {               'about': $about,               'raw': string($won),               'text': format-number($won, '#,##0') || ' of ' || format-number($total, '#,##0')             }"/>
          </xsl:when>
          <xsl:otherwise>
            <xsl:variable name="row" select="$data/b:row[@id = $metric/@row][1]"/>
            <xsl:if test="empty($row)">
              <xsl:message terminate="yes">site: {f:where($metric)}: no row "{$metric/@row}" in {$metric/@src}</xsl:message>
            </xsl:if>
            <xsl:variable name="values" select="$row/b:value ! xs:double(.)"/>
            <xsl:sequence select="map {               'about': $about,               'raw': format-number($values[1] div $values[2], '0.######'),               'text': f:comparison-verdict($data, $row)             }"/>
          </xsl:otherwise>
        </xsl:choose>
      </xsl:when>
      <xsl:otherwise>
        <xsl:message terminate="yes">site: {f:where($metric)}: {$metric/@src} is &lt;{$kind}&gt;, not a bars.xsd progress or comparison</xsl:message>
      </xsl:otherwise>
    </xsl:choose>
  </xsl:function>
  <xsl:function name="f:metric" as="xs:string">
    <xsl:param name="metric" as="element(s:metric)"/>
    <xsl:sequence select="f:metric-resolved($metric)?text"/>
  </xsl:function>
  <xsl:template match="s:metric">
    <xsl:variable name="m" select="f:metric-resolved(.)"/>
    <data class="metric" value="{$m?raw}" title="{$m?about}">{$m?text}</data>
  </xsl:template>
  <xsl:variable name="facts-doc" as="element(fa:facts)?" select="if ($site/s:facts/@src) then doc(resolve-uri($site/s:facts/@src, base-uri($site)))/fa:facts else ()"/>
  <xsl:function name="f:fact-resolved" as="map(xs:string, xs:string)"><xsl:param name="fact" as="element(s:fact)"/><xsl:variable name="ref" select="string($fact/@ref)"/><xsl:variable name="entry" select="$facts-doc/fa:fact[@id = $ref][1]"/><xsl:if test="empty($facts-doc)"><xsl:message terminate="yes">site: <xsl:value-of select="f:where($fact)"/>: &lt;fact ref="<xsl:value-of select="$ref"/>"/&gt; used, but site.xml declares no &lt;facts src="..."/&gt;</xsl:message></xsl:if><xsl:if test="empty($entry)"><xsl:message terminate="yes">site: <xsl:value-of select="f:where($fact)"/>: unresolved fact ref "<xsl:value-of select="$ref"/>"</xsl:message></xsl:if><xsl:sequence select="map { 'text': string($entry/@value), 'raw': string(($entry/@raw, $entry/@value)[1]), 'title': if (normalize-space($entry) != '') then normalize-space($entry) || ' (' || string($entry/@source) || ')' else 'Source: ' || string($entry/@source) }"/></xsl:function>
  <xsl:function name="f:fact" as="xs:string"><xsl:param name="fact" as="element(s:fact)"/><xsl:sequence select="f:fact-resolved($fact)?text"/></xsl:function>
  <xsl:function name="f:fact-by-id" as="xs:string"><xsl:param name="ref" as="xs:string"/><xsl:variable name="entry" select="$facts-doc/fa:fact[@id = $ref][1]"/><xsl:if test="empty($facts-doc)"><xsl:message terminate="yes">site: f:fact-by-id("<xsl:value-of select="$ref"/>") used, but site.xml declares no &lt;facts src="..."/&gt;</xsl:message></xsl:if><xsl:if test="empty($entry)"><xsl:message terminate="yes">site: unresolved fact ref "<xsl:value-of select="$ref"/>"</xsl:message></xsl:if><xsl:sequence select="string($entry/@value)"/></xsl:function>
  <xsl:template match="s:fact"><xsl:variable name="f" select="f:fact-resolved(.)"/><data class="fact" data-fact="{@ref}" value="{$f?raw}" title="{$f?title}"><xsl:value-of select="$f?text"/></data></xsl:template>
  <!-- Progress: the first row large, the rest below it, each a bar on a
       ruled track and its percentage, with the counts it is made of. -->
  <xsl:template match="s:progress">
    <figure class="progress">
      <xsl:for-each select="f:bar-rows(.)">
        <xsl:variable name="share" select="f:share(.)"/>
        <div class="progress__row{if (position() = 1) then ' progress__row--lead' else ''}">
          <span class="progress__label">{@label}</span>
          <span class="progress__value">{f:percent($share)}</span>
          <span class="progress__track" role="img" aria-label="{@label}: {f:percent($share)}">
            <span class="progress__fill" style="width: {format-number(100 * $share, '0.##')}%"/>
          </span>
          <span class="progress__count">{format-number(xs:integer(@done), '#,##0')} of {format-number(xs:integer(@of), '#,##0')}</span>
        </div>
      </xsl:for-each>
      <figcaption class="progress__caption">
        <xsl:apply-templates select="s:caption/node()"/>
      </figcaption>
    </figure>
  </xsl:template>
  <!-- A comparison: per task, a bar for each competitor scaled to the
       task's largest value, and how the subject compares with the second. -->
  <xsl:template match="s:comparison">
    <xsl:variable name="data" select="f:bar-data(.)"/>
    <xsl:variable name="names" select="$data/b:competitor ! string()"/>
    <xsl:variable name="lower" select="$data/@better = 'lower'"/>
    <figure class="comparison">
      <ul class="comparison__legend" role="list">
        <xsl:for-each select="$names">
          <li class="comparison__key comparison__key--{position()}">{.}</li>
        </xsl:for-each>
      </ul>
      <ul class="comparison__rows" role="list">
        <xsl:for-each select="f:bar-rows(.)">
          <xsl:variable name="values" select="b:value ! xs:double(.)"/>
          <xsl:variable name="max" select="max($values)"/>
          <xsl:variable name="change" select="1 - $values[1] div $values[2]"/>
          <xsl:variable name="wins" select="if ($lower) then $values[1] le $values[2] else $values[1] ge $values[2]"/>
          <xsl:variable name="times" select="$values[2] div $values[1]"/>
          <xsl:variable name="verdict" select="if ($data/@measure = 'time') then (if ($times ge 1) then format-number($times, '0.0') || '× faster'                                                                                  else format-number(1 div $times, '0.0') || '× slower')                                                else if ($lower) then f:percent(abs($change)) || (if ($change ge 0) then ' fewer' else ' more')                                                else f:percent(abs($change)) || (if ($change le 0) then ' higher' else ' lower')"/>
          <li class="comparison__row{if ($wins) then '' else ' comparison__row--lost'}">
            <span class="comparison__label"><span class="comparison__name">{@label}</span></span>
            <span class="comparison__verdict">{$verdict} than {$names[2]}</span>
            <span class="comparison__bars">
              <xsl:for-each select="$values">
                <xsl:variable name="i" select="position()"/>
                <span class="comparison__bar comparison__bar--{$i}" style="width: {format-number(100 * . div $max, '0.##')}%" role="img" aria-label="{$names[$i]}: {if ($i = 1) then '' else format-number(. div $values[1], '0.0') || '× ' || $names[1] || ', '}{format-number(100 * . div $max, '0')}% of the largest"/>
              </xsl:for-each>
            </span>
          </li>
        </xsl:for-each>
      </ul>
      <figcaption class="comparison__caption">
        <xsl:apply-templates select="s:caption/node()"/>
      </figcaption>
    </figure>
  </xsl:template>
  <!-- A layout (style/memory.css): the regions as one band of cells in
       their kinds' tones, as the design system's MemoryLayout draws a
       struct, the legend, then a row per region, numbered as the band is. -->
  <xsl:template match="s:layout">
    <xsl:variable name="data" select="f:bar-data(.)"/>
    <xsl:variable name="tone" select="map:merge($data/l:kind ! map { string(@id): string(@tone) })"/>
    <figure class="ta-mem layout">
      <ol class="layout__band" role="list" aria-hidden="true">
        <xsl:for-each select="$data/l:region">
          <li class="layout__cell layout__cell--{$tone(@kind)}" title="{@name}">
            <span>{position()}</span>
          </li>
        </xsl:for-each>
      </ol>
      <ul class="layout__legend" role="list">
        <xsl:for-each select="$data/l:kind">
          <li class="layout__key layout__key--{@tone}">{.}</li>
        </xsl:for-each>
      </ul>
      <ol class="layout__regions" role="list">
        <xsl:for-each select="$data/l:region">
          <li class="layout__region layout__region--{$tone(@kind)}">
            <span class="layout__index">{position()}</span>
            <span class="layout__name">
              <code>{@name}</code>
            </span>
            <span class="layout__detail">{@detail}{if (@when) then ', when ' else ''}<xsl:if test="@when"><code>{@when}</code></xsl:if></span>
            <span class="layout__holds">{.}</span>
          </li>
        </xsl:for-each>
      </ol>
      <figcaption class="layout__caption">
        <xsl:apply-templates select="s:caption/node()"/>
      </figcaption>
    </figure>
  </xsl:template>
  <!-- A board (style/board.css): cards grouped in boxes, each in its
       status's state colour, with a legend that counts them. A card is a
       button that opens its details to a row of its own
       (components/board.mjs, which animates it); without scripts the
       details show under every card. -->
  <xsl:template match="s:board">
    <xsl:variable name="data" select="f:bar-data(.)"/>
    <xsl:variable name="tone" select="map:merge($data/bd:status ! map { string(@id): string(@tone) })"/>
    <xsl:variable name="label" select="map:merge($data/bd:status ! map { string(@id): string(.) })"/>
    <figure class="board">
      <ul class="board__legend" role="list">
        <xsl:for-each select="$data/bd:status">
          <li class="board__key board__key--{@tone}">{.} <span class="board__n">{count($data/bd:group/bd:card[@status = current()/@id])}</span></li>
        </xsl:for-each>
      </ul>
      <div class="board__groups">
        <xsl:for-each select="$data/bd:group">
          <xsl:variable name="cards" select="bd:card"/>
          <xsl:variable name="n" select="max((1, count($cards)))"/>
          <xsl:variable name="cols" select="sort(1 to $n, (), function($c) { let $r := ceiling($n div $c), $ratio := (1.6 * $r) div $c return max(($ratio, 1 div $ratio)) + (($c * $r - $n) * 0.01) })[1]"/>
          <xsl:variable name="rows" select="ceiling($n div $cols)"/>
          <section class="board__group" aria-labelledby="board-{@id}">
            <h3 class="board__group-title" id="board-{@id}">
              <button type="button" class="board__group-toggle" aria-expanded="false" aria-controls="board-{@id}-cards">
                <span class="board__mosaic" style="--board-cols: {$cols}; --board-rows: {$rows}" aria-hidden="true">
                  <xsl:for-each select="$cards">
                    <span class="board__cell board__cell--{$tone(@status)}"/>
                  </xsl:for-each>
                </span>
                <span class="board__group-head">
                  <span class="board__group-id">{@id}</span>
                  <span class="board__group-name">{@title}</span>
                  <span class="board__tally">{string-join(for $s in $data/bd:status[@id = $cards/@status] return count($cards[@status = $s/@id]) || ' ' || lower-case($s), ' · ')}</span>
                </span>
              </button>
            </h3>
            <ol class="board__cards" id="board-{@id}-cards" role="list">
              <xsl:for-each select="$cards">
                <li class="board__card board__card--{$tone(@status)}" id="{@id}">
                  <button type="button" class="board__toggle" aria-expanded="false" aria-controls="{@id}-detail">
                    <span class="board__id">{@id}</span>
                    <span class="board__title">{bd:title}</span>
                    <span class="board__status">{$label(@status)}</span>
                  </button>
                  <dl class="board__detail" id="{@id}-detail">
                    <xsl:for-each-group select="* except bd:title" group-adjacent="local-name() || ' ' || @label">
                      <div class="board__row">
                        <dt>{@label}</dt>
                        <dd>
                          <xsl:choose>
                            <xsl:when test="self::bd:list">
                              <ul>
                                <xsl:for-each select="bd:item">
                                  <li>{.}</li>
                                </xsl:for-each>
                              </ul>
                            </xsl:when>
                            <xsl:when test="self::bd:ref">
                              <xsl:for-each select="current-group()">
                                <xsl:if test="position() gt 1">, </xsl:if>
                                <a href="#{@card}" class="board__ref">{@card}</a>
                              </xsl:for-each>
                            </xsl:when>
                            <xsl:when test="self::bd:link">
                              <xsl:for-each select="current-group()">
                                <xsl:if test="position() gt 1">, </xsl:if>
                                <a href="{@href}">{.}</a>
                              </xsl:for-each>
                            </xsl:when>
                            <xsl:otherwise>
                              <xsl:for-each select="current-group()">
                                <p>{.}</p>
                              </xsl:for-each>
                            </xsl:otherwise>
                          </xsl:choose>
                        </dd>
                      </div>
                    </xsl:for-each-group>
                  </dl>
                </li>
              </xsl:for-each>
            </ol>
          </section>
        </xsl:for-each>
      </div>
      <figcaption class="board__caption">
        <xsl:apply-templates select="s:caption/node()"/>
      </figcaption>
    </figure>
  </xsl:template>
  <!-- An exchange (style/memory.css): two lanes, and each message a card
       in its sender's lane, as the design system's MailboxStack draws a
       message (ta-mbox__msg, __row, __note), numbered in the order sent. -->
  <xsl:template match="s:exchange">
    <figure class="exchange">
      <div class="exchange__lanes" aria-hidden="true">
        <span class="exchange__lane">{@from}</span>
        <span class="exchange__lane">{@to}</span>
      </div>
      <ol class="exchange__messages" role="list">
        <xsl:for-each select="s:message">
          <li class="exchange__message exchange__message--{@by}">
            <div class="ta-mbox__msg exchange__card">
              <span class="ta-mbox__row">
                <span>{@label}</span>
                <span class="exchange__who">{if (@by = 'from') then ../@from else ../@to} · {position()}</span>
              </span>
              <pre class="exchange__code">
                <code data-language="{s:code/@language}">{normalize-space(s:code)}</code>
              </pre>
              <span class="exchange__note">
                <xsl:apply-templates select="s:note/node()"/>
              </span>
            </div>
          </li>
        </xsl:for-each>
      </ol>
      <figcaption class="exchange__caption">
        <xsl:apply-templates select="s:caption/node()"/>
      </figcaption>
    </figure>
  </xsl:template>
  <!-- A glossary: each term a definition with an anchor a link names
       (#id), which the term's name links to itself. -->
  <xsl:template match="s:glossary">
    <dl class="glossary">
      <xsl:for-each select="s:term">
        <div class="glossary__term" id="{@id}">
          <dt>
            <a class="glossary__anchor" href="#{@id}">
              <xsl:apply-templates select="s:name/node()"/>
            </a>
          </dt>
          <dd>
            <xsl:apply-templates select="s:text/node()"/>
          </dd>
        </div>
      </xsl:for-each>
    </dl>
  </xsl:template>
  <!-- A split section: its heading and words in one column, the one thing
       it shows in the other. -->
  <xsl:template match="s:section[@layout = 'split']" priority="2">
    <xsl:variable name="shown" select="(s:code, s:example, s:program, s:figure, s:playground)"/>
    <section id="{@id}" class="section section--split" aria-labelledby="{@id}-heading">
      <div class="wrap split">
        <div class="split__words">
          <header class="section__head">
            <h2 id="{@id}-heading">
              <a class="section__anchor" href="#{@id}">
                <xsl:apply-templates select="s:heading/node()"/>
              </a>
            </h2>
          </header>
          <div class="section__body">
            <xsl:apply-templates select="* except (s:heading, $shown)"/>
          </div>
        </div>
        <div class="split__shown">
          <xsl:apply-templates select="$shown"/>
        </div>
      </div>
    </section>
  </xsl:template>
  <!-- The page's last word: set apart, centred, with what to do next. -->
  <xsl:template match="s:section[@layout = 'closing']" priority="2">
    <section id="{@id}" class="section section--closing" aria-labelledby="{@id}-heading">
      <div class="wrap">
        <div class="closing">
          <h2 id="{@id}-heading" class="closing__heading">
            <xsl:apply-templates select="s:heading/node()"/>
          </h2>
          <xsl:apply-templates select="* except s:heading"/>
        </div>
      </div>
    </section>
  </xsl:template>
  <xsl:template match="s:section">
    <section id="{@id}" class="section" aria-labelledby="{@id}-heading">
      <div class="wrap">
        <header class="section__head">
          <h2 id="{@id}-heading">
            <a class="section__anchor" href="#{@id}">
              <xsl:apply-templates select="s:heading/node()"/>
            </a>
          </h2>
        </header>
        <div class="section__body">
          <xsl:apply-templates select="* except s:heading"/>
        </div>
      </div>
    </section>
  </xsl:template>
  <xsl:template match="s:section/s:p | s:reference/s:p | s:more/s:p">
    <p class="prose">
      <xsl:apply-templates/>
    </p>
  </xsl:template>
  <!-- A problem: what the section solves, set apart under its heading. -->
  <xsl:template match="s:section/s:problem">
    <p class="problem">
      <xsl:apply-templates/>
    </p>
  </xsl:template>
  <!-- A passage: the explanation voice's paragraph, set for reading at length. -->
  <xsl:template match="s:section/s:passage">
    <p class="prose passage">
      <xsl:apply-templates/>
    </p>
  </xsl:template>
  <!-- Questions a reader asks: each opens to its answer. -->
  <xsl:template match="s:list[@as = 'questions']" priority="2">
    <div class="questions">
      <xsl:for-each select="s:item">
        <details class="question">
          <summary class="question__ask">
            <xsl:apply-templates select="s:term/node()"/>
          </summary>
          <p class="question__answer">
            <xsl:apply-templates select="s:text/node()"/>
          </p>
        </details>
      </xsl:for-each>
    </div>
  </xsl:template>
  <xsl:template match="s:list">
    <xsl:element name="{if (@ordered = 'true') then 'ol' else 'ul'}">
      <!-- terms that are all code (options, commands) take the width they need -->
      <xsl:attribute name="class" select="'items', if (s:item/s:term) then 'items--terms' else (),           if (s:item/s:term and (every $t in s:item/s:term satisfies normalize-space(string-join($t//s:code)) = normalize-space($t))) then 'items--code' else ()"/>
      <xsl:for-each select="s:item">
        <li>
          <xsl:if test="s:term">
            <span class="items__term">
              <xsl:apply-templates select="s:term/node()"/>
            </span>
          </xsl:if>
          <span class="items__text">
            <xsl:apply-templates select="s:text/node()"/>
          </span>
        </li>
      </xsl:for-each>
    </xsl:element>
  </xsl:template>
  <!-- Code, in the design system's code block: a head naming the file (or
       "output"), then the text as written. -->
  <!-- A chart read from a file: its document, or the whole chart as an
       interactive diagram (scxmljs's <scxml-view>, made when the tab is
       first shown: components/chart.mjs). -->
  <xsl:template match="s:code[@language = 'scxml' and @src][parent::s:section or parent::s:example]" priority="2">
    <xsl:variable name="id" select="generate-id()"/>
    <ta-tabs class="ta-code code chart">
      <div class="ta-code__head">
        <span>{(@file, @language)[1]}</span>
        <div role="tablist" class="ta-tabs ta-tabs--segmented chart__views" aria-label="View">
          <button type="button" role="tab" class="ta-tab" id="{$id}-tab-1" aria-controls="{$id}-panel-1" aria-selected="true" tabindex="0">Source</button>
          <button type="button" role="tab" class="ta-tab" id="{$id}-tab-2" aria-controls="{$id}-panel-2" aria-selected="false" tabindex="-1">Diagram</button>
        </div>
      </div>
      <div role="tabpanel" id="{$id}-panel-1" aria-labelledby="{$id}-tab-1">
        <xsl:sequence select="f:copyable(f:pre(.))"/>
      </div>
      <div role="tabpanel" id="{$id}-panel-2" aria-labelledby="{$id}-tab-2" class="chart__diagram" data-src="{f:url(@src)}" hidden="hidden"/>
    </ta-tabs>
  </xsl:template>
  <xsl:template match="s:code[parent::s:section or parent::s:example or parent::s:program or parent::s:more]">
    <xsl:variable name="viewable" select="@role = 'output' and @language = $output-formats"/>
    <figure class="ta-code code{if (@role = 'output') then ' code--output' else ''}">
      <figcaption class="ta-code__head">
        <span>{if (@role = 'output') then 'output' else (@file, @language)[1]}</span>
        <xsl:if test="@file and not(@role = 'output')">
          <span class="code__language">{@language}</span>
        </xsl:if>
        <!-- an output in a format the page can show: its switch between the
             preview and the source (components/output.mjs shows it) -->
        <xsl:if test="$viewable">
          <span class="output__switch" role="group" aria-label="View" hidden="hidden">
            <button type="button" data-view="preview" aria-pressed="false">Preview</button>
            <button type="button" data-view="source" aria-pressed="true">Source</button>
          </span>
        </xsl:if>
      </figcaption>
      <xsl:choose>
        <xsl:when test="$viewable">
          <ta-output class="output" data-format="{@language}">
            <xsl:sequence select="f:copyable(f:pre(.))"/>
          </ta-output>
        </xsl:when>
        <xsl:otherwise>
          <xsl:sequence select="f:copyable(f:pre(.))"/>
        </xsl:otherwise>
      </xsl:choose>
    </figure>
  </xsl:template>
  <!-- The formats an output can be previewed in (components/output.mjs). -->
  <xsl:variable name="output-formats" as="xs:string+" select="('markdown', 'json', 'jsonl', 'xml')"/>
  <!-- What a command's example prints: what its line asks for with
       format, the protocol's JSON lines of run, the SCXML fmt writes;
       else the command's default answer, Markdown. -->
  <xsl:function name="f:output-language" as="xs:string">
    <xsl:param name="line" as="xs:string"/>
    <xsl:param name="command" as="xs:string"/>
    <xsl:variable name="format" select="replace($line, '^.*(-f|--format)[ =]?([a-z]+).*$', '$2')[matches($line, '(-f|--format)[ =]?[a-z]+')]"/>
    <xsl:sequence select="if ($format = ('json', 'xml', 'markdown')) then $format                           else if ($format = 'svg') then 'xml'                           else if ($command = 'run') then 'jsonl'                           else if ($command = 'fmt') then 'xml'                           else 'markdown'"/>
  </xsl:function>
  <!-- A live example: the button runs the module's export; until the
       components load, it stays disabled. -->
  <xsl:template match="s:live">
    <ta-live class="live" src="{f:url(@src)}" call="{@call}">
      <p class="live__run">
        <button type="button" class="ta-btn ta-btn--primary" disabled="disabled">{normalize-space(s:label)}</button>
        <span class="live__status" aria-live="polite"/>
      </p>
      <figure class="ta-code code code--output live__output" hidden="hidden">
        <figcaption class="ta-code__head">
          <span>output</span>
          <span class="code__language">in your browser</span>
        </figcaption>
        <xsl:sequence select="f:copyable(f:pre(()))"/>
      </figure>
    </ta-live>
  </xsl:template>
  <!-- A table transcluded from a guide: its first row is the head. -->
  <!-- A table written in the content: the head, then each row, its
       first cell naming it. -->
  <xsl:template match="s:table[s:head]" priority="2">
    <figure class="table">
      <div class="table__scroll" tabindex="0">
        <table>
          <thead>
            <tr>
              <xsl:for-each select="s:head/s:cell">
                <th scope="col">
                  <xsl:apply-templates/>
                </th>
              </xsl:for-each>
            </tr>
          </thead>
          <tbody>
            <xsl:for-each select="s:row">
              <tr>
                <xsl:for-each select="s:cell">
                  <xsl:choose>
                    <xsl:when test="position() = 1">
                      <th scope="row">
                        <xsl:apply-templates/>
                      </th>
                    </xsl:when>
                    <xsl:otherwise>
                      <td>
                        <xsl:apply-templates/>
                      </td>
                    </xsl:otherwise>
                  </xsl:choose>
                </xsl:for-each>
              </tr>
            </xsl:for-each>
          </tbody>
        </table>
      </div>
      <xsl:if test="s:caption">
        <figcaption class="table__caption">
          <xsl:apply-templates select="s:caption/node()"/>
        </figcaption>
      </xsl:if>
    </figure>
  </xsl:template>
  <xsl:template match="s:table">
    <xsl:variable name="rows" select="f:table(.)"/>
    <figure class="table">
      <div class="table__scroll" tabindex="0">
        <table>
          <thead>
            <tr>
              <xsl:for-each select="f:cells($rows[1])">
                <th scope="col">
                  <xsl:sequence select="f:inline(.)"/>
                </th>
              </xsl:for-each>
            </tr>
          </thead>
          <tbody>
            <xsl:for-each select="$rows[position() gt 2]">
              <tr>
                <xsl:for-each select="f:cells(.)">
                  <xsl:choose>
                    <xsl:when test="position() = 1">
                      <th scope="row">
                        <xsl:sequence select="f:inline(.)"/>
                      </th>
                    </xsl:when>
                    <xsl:otherwise>
                      <td>
                        <xsl:sequence select="f:inline(.)"/>
                      </td>
                    </xsl:otherwise>
                  </xsl:choose>
                </xsl:for-each>
              </tr>
            </xsl:for-each>
          </tbody>
        </table>
      </div>
      <xsl:if test="s:caption">
        <figcaption class="table__caption">
          <xsl:apply-templates select="s:caption/node()"/>
        </figcaption>
      </xsl:if>
    </figure>
  </xsl:template>
  <!-- A playground: the module mounts itself into the element. Without
       scripts, the description says what it shows. -->
  <xsl:template match="s:playground">
    <ta-playground class="playground{if (parent::s:hero) then ' hero__scene' else ''}" src="{f:url(@src)}">
      <p class="playground__description">
        <xsl:apply-templates select="s:description/node()"/>
      </p>
    </ta-playground>
  </xsl:template>
  <!-- A figure: its SVG written into the page, so its classes take the
       design system's colors; the description is its caption and its
       accessible name. -->
  <xsl:template match="s:figure">
    <xsl:variable name="id" select="'figure-' || generate-id()"/>
    <xsl:choose>
      <xsl:when test="starts-with(@src, '../images/news/')">
        <xsl:apply-templates select="." mode="post-figure">
          <xsl:with-param name="id" select="$id"/>
        </xsl:apply-templates>
      </xsl:when>
      <xsl:otherwise>
        <xsl:apply-templates select="." mode="site-figure">
          <xsl:with-param name="id" select="$id"/>
        </xsl:apply-templates>
      </xsl:otherwise>
    </xsl:choose>
  </xsl:template>
  <!-- A post's drawing (uploaded with the post): written into the page
       through an allow-list. Its elements, attributes and class names are
       the drawing vocabulary of the schema's `figure`; anything else stops
       the build, naming the file. Its ids and the references to them take
       the figure's id as a prefix, so two drawings of one page keep
       their own markers and patterns. -->
  <xsl:variable name="f:svg-elements" select="('svg', 'g', 'defs', 'title', 'desc', 'pattern', 'marker', 'clipPath', 'path', 'rect', 'circle', 'ellipse', 'line', 'polyline', 'polygon', 'text', 'tspan', 'animate', 'animateMotion')"/>
  <xsl:variable name="f:svg-attributes" select="('id', 'class', 'viewBox', 'preserveAspectRatio', 'x', 'y', 'x1', 'y1', 'x2', 'y2', 'cx', 'cy', 'r', 'rx', 'ry', 'width', 'height', 'd', 'points', 'transform', 'dx', 'dy', 'patternUnits', 'patternContentUnits', 'patternTransform', 'clipPathUnits', 'markerWidth', 'markerHeight', 'markerUnits', 'refX', 'refY', 'orient', 'marker-start', 'marker-mid', 'marker-end', 'clip-path', 'fill', 'stroke', 'text-anchor', 'dominant-baseline', 'font-size', 'font-weight', 'font-style', 'letter-spacing', 'stroke-width', 'stroke-dasharray', 'stroke-linecap', 'stroke-linejoin', 'opacity', 'fill-opacity', 'stroke-opacity', 'attributeName', 'values', 'keyTimes', 'keyPoints', 'keySplines', 'calcMode', 'dur', 'repeatCount', 'path', 'rotate')"/>
  <!-- What a drawing's animation may change, and the shape of its other attributes' values (tinyactors-support's lib/news/drawing.mjs says the same). -->
  <xsl:variable name="f:svg-animated" select="('opacity', 'fill-opacity', 'stroke-opacity', 'stroke-dashoffset', 'stroke-dasharray')"/>
  <xsl:variable name="f:svg-values" as="map(xs:string, xs:string)" select="map {     'values': '^[0-9.;\s-]*$', 'keyTimes': '^[0-9.;\s]*$', 'keyPoints': '^[0-9.;\s]*$', 'keySplines': '^[0-9.;,\s]*$',     'calcMode': '^(discrete|linear|paced|spline)$', 'dur': '^[0-9]+(\.[0-9]+)?(ms|s)$', 'repeatCount': '^(indefinite|[0-9]+(\.[0-9]+)?)$',     'path': '^[MmLlHhVvCcSsQqTtAaZz0-9.,\s-]*$', 'rotate': '^(auto|auto-reverse|-?[0-9]+(\.[0-9]+)?)$'}"/>
  <xsl:template match="s:figure" mode="post-figure">
    <xsl:param name="id"/>
    <xsl:variable name="file" select="resolve-uri(@src, base-uri(.))"/>
    <figure class="figure figure--drawing">
      <div class="figure__scroll" tabindex="0">
        <xsl:apply-templates select="document($file)/*" mode="post-svg">
          <xsl:with-param name="prefix" select="$id || '-'" tunnel="yes"/>
          <xsl:with-param name="file" select="@src" tunnel="yes"/>
          <xsl:with-param name="label" select="$id" tunnel="yes"/>
        </xsl:apply-templates>
      </div>
      <figcaption class="figure__caption" id="{$id}">
        <xsl:apply-templates select="s:description/node()"/>
      </figcaption>
    </figure>
  </xsl:template>
  <!-- The drawing's preview colours, for Obsidian and file viewers: the page has its own. -->
  <xsl:template match="*:style[parent::*[not(parent::*)]]" mode="post-svg" priority="2"/>
  <xsl:template match="*" mode="post-svg">
    <xsl:param name="file" tunnel="yes"/>
    <xsl:param name="label" tunnel="yes"/>
    <xsl:if test="namespace-uri() != 'http://www.w3.org/2000/svg' or not(local-name() = $f:svg-elements)">
      <xsl:message terminate="yes">site: {$file}: the element &lt;{name()}&gt; is not one a post's drawing may hold ({string-join($f:svg-elements, ', ')})</xsl:message>
    </xsl:if>
    <xsl:element name="{local-name()}" namespace="http://www.w3.org/2000/svg">
      <xsl:if test="not(parent::*)">
        <xsl:attribute name="role">img</xsl:attribute>
        <xsl:attribute name="aria-labelledby" select="$label"/>
      </xsl:if>
      <xsl:apply-templates select="@* except (if (parent::*) then () else (@width, @height))" mode="post-svg"/>
      <xsl:apply-templates select="node()" mode="post-svg"/>
    </xsl:element>
  </xsl:template>
  <xsl:template match="@*" mode="post-svg">
    <xsl:param name="prefix" tunnel="yes"/>
    <xsl:param name="file" tunnel="yes"/>
    <xsl:variable name="value" select="string(.)"/>
    <xsl:choose>
      <xsl:when test="namespace-uri() != '' or not(local-name() = $f:svg-attributes)">
        <xsl:message terminate="yes">site: {$file}: the attribute {name()} on &lt;{name(..)}&gt; is not one a post's drawing may hold</xsl:message>
      </xsl:when>
      <xsl:when test="local-name() = 'class' and (some $c in tokenize($value) satisfies not(matches($c, '^figure__[a-z0-9-]+$')))">
        <xsl:message terminate="yes">site: {$file}: the class "{$value}" on &lt;{name(..)}&gt;: a drawing's classes are figure__* (its colors come from the page)</xsl:message>
      </xsl:when>
      <xsl:when test="local-name() = 'attributeName' and not($value = $f:svg-animated)">
        <xsl:message terminate="yes">site: {$file}: attributeName="{$value}" on &lt;{name(..)}&gt;: a drawing's animation may change {string-join($f:svg-animated, ', ')}</xsl:message>
      </xsl:when>
      <xsl:when test="map:contains($f:svg-values, local-name()) and not(matches($value, $f:svg-values(local-name())))">
        <xsl:message terminate="yes">site: {$file}: {name()}="{$value}" on &lt;{name(..)}&gt; is not one a drawing's animation may say</xsl:message>
      </xsl:when>
      <xsl:when test="local-name() = 'fill' and local-name(..) = ('animate', 'animateMotion')">
        <xsl:if test="not($value = ('freeze', 'remove'))">
          <xsl:message terminate="yes">site: {$file}: fill="{$value}" on &lt;{name(..)}&gt;: freeze or remove</xsl:message>
        </xsl:if>
        <xsl:attribute name="fill" select="$value"/>
      </xsl:when>
      <xsl:when test="local-name() = ('fill', 'stroke') and not(matches($value, '^(none|url\(#[A-Za-z0-9_-]+\))$'))">
        <xsl:message terminate="yes">site: {$file}: {name()}="{$value}" on &lt;{name(..)}&gt;: a drawing's colors are its figure__* classes; fill and stroke may say only none or url(#id)</xsl:message>
      </xsl:when>
      <xsl:when test="local-name() = ('marker-start', 'marker-mid', 'marker-end', 'clip-path') and not(matches($value, '^(none|url\(#[A-Za-z0-9_-]+\))$'))">
        <xsl:message terminate="yes">site: {$file}: {name()}="{$value}" on &lt;{name(..)}&gt; names no element of the drawing</xsl:message>
      </xsl:when>
      <xsl:when test="local-name() = 'id'">
        <xsl:attribute name="id" select="$prefix || $value"/>
      </xsl:when>
      <xsl:otherwise>
        <xsl:attribute name="{local-name()}" select="replace($value, 'url\(#', 'url(#' || $prefix)"/>
      </xsl:otherwise>
    </xsl:choose>
  </xsl:template>
  <xsl:template match="text()" mode="post-svg">
    <xsl:value-of select="."/>
  </xsl:template>
  <xsl:template match="comment() | processing-instruction()" mode="post-svg"/>
  <xsl:template match="s:figure" mode="site-figure">
    <xsl:param name="id"/>
    <figure class="figure">
      <div class="figure__scroll" tabindex="0">
        <xsl:for-each select="document(resolve-uri(@src, base-uri(.)))/*">
          <xsl:copy>
            <xsl:copy-of select="@* except (@width, @height)"/>
            <xsl:attribute name="role">img</xsl:attribute>
            <xsl:attribute name="aria-labelledby" select="$id"/>
            <xsl:copy-of select="node()"/>
          </xsl:copy>
        </xsl:for-each>
      </div>
      <figcaption class="figure__caption" id="{$id}">
        <xsl:apply-templates select="s:description/node()"/>
      </figcaption>
    </figure>
  </xsl:template>
  <!-- A demo: the video, its caption, and its steps, each seeking the
       video (components/demo.mjs; without scripts, the times read as text). -->
  <xsl:template match="s:demo">
    <figure class="demo">
      <ta-demo class="demo__frame">
        <!-- H.264 for Safari and Chrome, VP9 for browsers without H.264 (Chromium builds on Linux) -->
        <video class="demo__video" controls="controls" preload="metadata" playsinline="playsinline" poster="{replace(@poster, '^\.\./videos/', '/assets/videos/')}">
          <source src="{replace(@src, '^\.\./videos/', '/assets/videos/')}" type="video/mp4"/>
          <source src="{replace(replace(@src, '^\.\./videos/', '/assets/videos/'), '\.mp4$', '.webm')}" type="video/webm"/>
        </video>
        <ol class="demo__steps">
          <xsl:for-each select="s:step">
            <xsl:variable name="seconds" select="xs:integer(substring-before(@at, ':')) * 60 + xs:integer(substring-after(@at, ':'))"/>
            <li>
              <button type="button" class="demo__at" data-at="{$seconds}">
                <xsl:value-of select="@at"/>
              </button>
              <span class="demo__text">
                <xsl:apply-templates/>
              </span>
            </li>
          </xsl:for-each>
        </ol>
      </ta-demo>
      <figcaption class="demo__caption">
        <xsl:apply-templates select="s:description/node()"/>
      </figcaption>
    </figure>
  </xsl:template>
  <xsl:template match="s:example">
    <div class="example">
      <xsl:apply-templates select="s:code"/>
      <xsl:if test="s:caption">
        <p class="example__caption">
          <xsl:apply-templates select="s:caption/node()"/>
        </p>
      </xsl:if>
    </div>
  </xsl:template>
  <!-- One program for several packages: a tab per package, whose choice
       is the install commands' (data-group: the reader's platform holds),
       and in each a tab per file, a chart's file followed by its diagram
       (components/chart.mjs); the file tabs choose for their block only
       (data-local). Then what the programs print. -->
  <xsl:template match="s:program">
    <xsl:variable name="id" select="generate-id()"/>
    <div class="example program">
      <ta-tabs class="program__packages">
        <xsl:if test="count(s:in) gt 1">
          <div role="tablist" class="ta-tabs ta-tabs--segmented" aria-label="Program for" data-group="Install for">
            <xsl:for-each select="s:in">
              <button type="button" role="tab" class="ta-tab" id="{$id}-tab-{position()}" aria-controls="{$id}-panel-{position()}" aria-selected="{position() = 1}" tabindex="{if (position() = 1) then 0 else -1}">
                <xsl:sequence select="f:platform(f:package(.))"/>
              </button>
            </xsl:for-each>
          </div>
        </xsl:if>
        <xsl:for-each select="s:in">
          <div class="program__panel" role="{if (count(../s:in) gt 1) then 'tabpanel' else 'group'}" id="{$id}-panel-{position()}" aria-labelledby="{$id}-tab-{position()}">
            <xsl:if test="count(../s:in) = 1">
              <xsl:attribute name="aria-label" select="'Program for ' || f:package(.)/@for"/>
            </xsl:if>
            <xsl:if test="position() gt 1">
              <xsl:attribute name="hidden" select="'hidden'"/>
            </xsl:if>
            <xsl:apply-templates select="." mode="files"/>
          </div>
        </xsl:for-each>
      </ta-tabs>
      <xsl:apply-templates select="s:code"/>
    </div>
  </xsl:template>
  <!-- A program's files for one package, a tab each; a chart's diagram is
       a tab after its file. -->
  <xsl:template match="s:in" mode="files">
    <xsl:variable name="tabs" as="map(*)*">
      <xsl:for-each select="s:code">
        <xsl:sequence select="map { 'id': generate-id(), 'label': string(@file), 'code': . }"/>
        <xsl:if test="@language = 'scxml'">
          <xsl:sequence select="map { 'id': generate-id() || '-diagram', 'label': 'Diagram', 'chart': . }"/>
        </xsl:if>
      </xsl:for-each>
    </xsl:variable>
    <!-- the tab shown first: a diagram marked first, else the first file -->
    <xsl:variable name="charts-first" select="../s:diagram[@first = 'true']/@chart ! string()"/>
    <xsl:variable name="first" select="(for $i in 1 to count($tabs) return (if (exists($tabs[$i]?chart) and string($tabs[$i]?chart/@file) = $charts-first) then $i else ()), 1)[1]"/>
    <ta-tabs class="ta-code code chart program__files" data-local="">
      <div class="ta-code__head">
        <div role="tablist" class="ta-tabs ta-tabs--segmented chart__views" aria-label="Files">
          <xsl:for-each select="$tabs">
            <button type="button" role="tab" class="ta-tab" id="{?id}-tab" aria-controls="{?id}-panel" aria-selected="{position() = $first}" tabindex="{if (position() = $first) then 0 else -1}">{?label}</button>
          </xsl:for-each>
        </div>
      </div>
      <xsl:for-each select="$tabs">
        <xsl:choose>
          <xsl:when test="exists(?chart)">
            <xsl:variable name="diagram" select="?chart/../../s:diagram[@chart = current()?chart/@file]"/>
            <div role="tabpanel" id="{?id}-panel" aria-labelledby="{?id}-tab" class="chart__diagram" data-src="{f:url(?chart/@src)}">
              <xsl:if test="position() != $first">
                <xsl:attribute name="hidden" select="'hidden'"/>
              </xsl:if>
              <xsl:if test="$diagram/s:event">
                <xsl:attribute name="data-event-data" select="serialize(map:merge($diagram/s:event ! map { string(@name): parse-json(@data) }, map { 'duplicates': 'use-first' }), map { 'method': 'json' })"/>
              </xsl:if>
              <xsl:if test="$diagram/s:event[normalize-space()]">
                <xsl:attribute name="data-events" select="serialize(array { $diagram/s:event[normalize-space()] ! map { 'name': string(@name), 'data': parse-json(@data), 'label': normalize-space() } }, map { 'method': 'json' })"/>
              </xsl:if>
            </div>
          </xsl:when>
          <xsl:otherwise>
            <div role="tabpanel" id="{?id}-panel" aria-labelledby="{?id}-tab">
              <xsl:if test="position() != $first">
                <xsl:attribute name="hidden" select="'hidden'"/>
              </xsl:if>
              <xsl:sequence select="f:copyable(f:pre(?code))"/>
            </div>
          </xsl:otherwise>
        </xsl:choose>
      </xsl:for-each>
    </ta-tabs>
  </xsl:template>
  <!-- The command's commands, from its help: its usage, then a list of
       its commands, each linked to its page with its summary. -->
  <xsl:template match="s:commands">
    <xsl:apply-templates select="f:commands-blocks()"/>
  </xsl:template>
  <!-- An API reference: the package's own declarations and doc comments
       (mise/api.rb, build/api/api.xml), as blocks of their own. -->
  <xsl:template match="s:api">
    <xsl:apply-templates select="f:api-blocks(.)"/>
  </xsl:template>
  <!-- The table of contents: each group of each part, linked, with the
       names it declares. -->
  <xsl:template match="s:api-contents">
    <nav class="api-contents" aria-labelledby="api-contents">
      <h2 id="api-contents" class="api-contents__name">
        <xsl:apply-templates select="s:name/node()"/>
      </h2>
      <xsl:apply-templates select="s:list"/>
    </nav>
  </xsl:template>
  <!-- A part (the package's largest grouping) and a group of it: a heading
       that links to itself, its text, then what it declares. -->
  <xsl:template match="s:api-part | s:api-group">
    <xsl:variable name="level" select="if (self::s:api-part) then 'h2' else 'h3'"/>
    <div class="{local-name()}" id="{@id}">
      <xsl:element name="{$level}">
        <xsl:attribute name="class" select="local-name() || '__name'"/>
        <a class="section__anchor" href="#{@id}">
          <xsl:apply-templates select="s:name/node()"/>
        </a>
      </xsl:element>
      <xsl:apply-templates select="* except s:name"/>
    </div>
  </xsl:template>
  <!-- A declaration: its name, its signature (each overload's, with its
       own doc comment), then its members. -->
  <xsl:template match="s:api-item">
    <article class="api-item" id="{@id}" aria-labelledby="{@id}-name">
      <h4 class="api-item__name" id="{@id}-name">
        <a class="section__anchor" href="#{@id}">
          <code>{@name}</code>
        </a>
        <span class="api-item__kind">{@kind}</span>
      </h4>
      <xsl:apply-templates select="* except s:api-member-group"/>
      <xsl:if test="s:api-member-group">
        <div class="api-members">
          <xsl:apply-templates select="s:api-member-group"/>
        </div>
      </xsl:if>
    </article>
  </xsl:template>
  <xsl:template match="s:api-member-group">
    <xsl:if test="s:name">
      <p class="api-members__group">
        <xsl:apply-templates select="s:name/node()"/>
      </p>
    </xsl:if>
    <xsl:apply-templates select="s:api-member"/>
  </xsl:template>
  <xsl:template match="s:api-member">
    <div class="api-member" id="{@id}">
      <xsl:apply-templates/>
    </div>
  </xsl:template>
  <xsl:template match="s:signature">
    <pre class="api-signature" tabindex="0">
      <code data-language="{@language}">{string(.)}</code>
    </pre>
  </xsl:template>
  <xsl:template match="s:api-intro">
    <div class="api-intro">
      <xsl:apply-templates/>
    </div>
  </xsl:template>
  <xsl:template match="s:api-intro/s:p | s:api-part/s:p | s:api-group/s:p | s:api-item/s:p | s:api-member/s:p">
    <p class="prose">
      <xsl:apply-templates/>
    </p>
  </xsl:template>
  <!-- The reference's blocks, from the capture of the package `api` names:
       its version, the introduction, the contents, then each part. -->
  <xsl:function name="f:api-blocks" as="element()*" cache="yes">
    <xsl:param name="api" as="element(s:api)"/>
    <xsl:variable name="capture" select="$api-doc/api[@package = $api/@package]"/>
    <xsl:variable name="ids" select="$capture//(item, member)/@id ! string()"/>
    <xsl:variable name="blocks" as="element()*">
      <s:api-intro>
        <s:p>
          <s:code>{$capture/@package} {$capture/@version}</s:code>
        </s:p>
        <xsl:apply-templates select="$capture/intro/*" mode="api">
          <xsl:with-param name="api" select="$api" tunnel="yes"/>
          <xsl:with-param name="ids" select="$ids" tunnel="yes"/>
        </xsl:apply-templates>
      </s:api-intro>
      <s:api-contents>
        <s:name>
          <xsl:sequence select="$api/s:contents/node()"/>
        </s:name>
        <s:list>
          <xsl:for-each select="$capture/part/group">
            <s:item>
              <s:term>
                <s:link href="#{if (@title = ../@title) then ../@id else @id}">{(@title, normalize-space($api/s:others))[1]}</s:link>
              </s:term>
              <s:text>
                <xsl:for-each select="item">
                  <xsl:if test="position() gt 1">, </xsl:if>
                  <s:link href="#{@id}">
                    <s:code>{@name}</s:code>
                  </s:link>
                </xsl:for-each>
              </s:text>
            </s:item>
          </xsl:for-each>
        </s:list>
      </s:api-contents>
      <xsl:for-each select="$capture/part">
        <xsl:variable name="groups" as="element()*">
          <!-- a part of one group of its name holds its declarations itself -->
          <xsl:for-each select="group[@title = ../@title]">
            <xsl:apply-templates select="item" mode="api">
              <xsl:with-param name="api" select="$api" tunnel="yes"/>
              <xsl:with-param name="ids" select="$ids" tunnel="yes"/>
              <xsl:with-param name="language" select="string($capture/@language)" tunnel="yes"/>
            </xsl:apply-templates>
          </xsl:for-each>
          <xsl:for-each select="group[not(@title = ../@title)]">
            <s:api-group id="{@id}">
              <s:name>{(@title, normalize-space($api/s:others))[1]}</s:name>
              <xsl:apply-templates select="doc/*, item" mode="api">
                <xsl:with-param name="api" select="$api" tunnel="yes"/>
                <xsl:with-param name="ids" select="$ids" tunnel="yes"/>
                <xsl:with-param name="language" select="string($capture/@language)" tunnel="yes"/>
              </xsl:apply-templates>
            </s:api-group>
          </xsl:for-each>
        </xsl:variable>
        <xsl:choose>
          <xsl:when test="@title">
            <s:api-part id="{@id}">
              <s:name>{@title}</s:name>
              <xsl:apply-templates select="doc/*" mode="api">
                <xsl:with-param name="api" select="$api" tunnel="yes"/>
                <xsl:with-param name="ids" select="$ids" tunnel="yes"/>
              </xsl:apply-templates>
              <xsl:sequence select="$groups"/>
            </s:api-part>
          </xsl:when>
          <xsl:otherwise>
            <xsl:sequence select="$groups"/>
          </xsl:otherwise>
        </xsl:choose>
      </xsl:for-each>
    </xsl:variable>
    <xsl:sequence select="$blocks"/>
  </xsl:function>
  <!-- The capture's elements as the content's: a declaration, a member,
       a signature in the package's language, a paragraph, a list, an
       example (the content names it), a link to a declaration on the page
       (code when it names none). -->
  <xsl:template match="item" mode="api">
    <s:api-item id="{@id}" name="{@name}" kind="{@kind}">
      <xsl:apply-templates select="signature, doc/*, member-group" mode="api"/>
    </s:api-item>
  </xsl:template>
  <xsl:template match="member-group" mode="api">
    <s:api-member-group>
      <xsl:if test="@title">
        <s:name>{@title}</s:name>
      </xsl:if>
      <xsl:apply-templates select="member" mode="api"/>
    </s:api-member-group>
  </xsl:template>
  <xsl:template match="member" mode="api">
    <s:api-member id="{@id}" name="{@name}">
      <xsl:apply-templates select="signature, doc/*" mode="api"/>
    </s:api-member>
  </xsl:template>
  <xsl:template match="signature" mode="api">
    <xsl:param name="language" tunnel="yes" as="xs:string"/>
    <s:signature language="{$language}">{string(.)}</s:signature>
  </xsl:template>
  <!-- an overload's doc follows its signature -->
  <xsl:template match="doc" mode="api">
    <xsl:apply-templates select="*" mode="api"/>
  </xsl:template>
  <xsl:template match="p" mode="api">
    <s:p>
      <xsl:apply-templates mode="api"/>
    </s:p>
  </xsl:template>
  <xsl:template match="list" mode="api">
    <s:list>
      <xsl:for-each select="item">
        <s:item>
          <s:text>
            <xsl:apply-templates mode="api"/>
          </s:text>
        </s:item>
      </xsl:for-each>
    </s:list>
  </xsl:template>
  <xsl:template match="example" mode="api">
    <xsl:param name="api" tunnel="yes" as="element(s:api)"/>
    <xsl:param name="language" tunnel="yes" as="xs:string"/>
    <s:example>
      <s:code language="{$language}" file="{normalize-space($api/s:examples)}">{string(.)}</s:code>
    </s:example>
  </xsl:template>
  <xsl:template match="code" mode="api">
    <s:code>{string(.)}</s:code>
  </xsl:template>
  <xsl:template match="link" mode="api">
    <xsl:param name="ids" tunnel="yes" as="xs:string*"/>
    <xsl:choose>
      <xsl:when test="@anchor = $ids">
        <s:link href="#{@anchor}">
          <xsl:apply-templates mode="api"/>
        </s:link>
      </xsl:when>
      <xsl:otherwise>
        <xsl:apply-templates mode="api"/>
      </xsl:otherwise>
    </xsl:choose>
  </xsl:template>
  <xsl:template match="text()" mode="api">
    <xsl:value-of select="."/>
  </xsl:template>
  <!-- A picture a command drew: a help example's SVG, from the capture (href),
       or one under examples/ (src), such as the tutorial's graph;
       alt says what it shows. -->
  <xsl:template match="s:drawing">
    <figure class="figure drawing">
      <div class="figure__scroll" tabindex="0">
        <img src="{(@href, @src ! f:url(.))[1]}" alt="{@alt}"/>
      </div>
    </figure>
  </xsl:template>
  <!-- Claims: each a card with its statement, why, and where to check it. -->
  <xsl:template match="s:claims">
    <xsl:param name="docs-base" as="xs:string" select="''" tunnel="yes"/>
    <div class="claims">
      <xsl:for-each select="s:claim">
        <article class="ta-card claim">
          <div class="ta-card__body">
            <h3 class="claim__statement">
              <xsl:apply-templates select="s:statement/node()"/>
            </h3>
            <xsl:for-each select="s:p">
              <p class="claim__text">
                <xsl:apply-templates/>
              </p>
            </xsl:for-each>
            <p class="claim__sources">
              <span class="claim__label">Source:</span>
              <xsl:for-each select="s:source">
                <xsl:if test="position() gt 1">
                  <span class="claim__sep" aria-hidden="true"> · </span>
                </xsl:if>
                <a href="{f:href(., $docs-base)}">
                  <xsl:apply-templates/>
                </a>
              </xsl:for-each>
            </p>
          </div>
        </article>
      </xsl:for-each>
    </div>
  </xsl:template>
  <xsl:template match="s:more"><details class="more"><xsl:if test="@open = 'true'"><xsl:attribute name="open">open</xsl:attribute></xsl:if><summary class="more__summary">{normalize-space(@summary)}</summary><div class="more__body"><xsl:apply-templates select="*"/></div></details></xsl:template>
  <!-- Install commands do one thing in different words: one shows at a
       time, behind tabs (components/tabs.mjs); without its script the
       first shows. A single command needs no tabs. -->
  <xsl:template match="s:prompt">
    <xsl:variable name="label" select="normalize-space(s:label)"/>
    <ta-copy class="prompt">
      <button type="button" class="ta-btn ta-btn--lg ta-btn--primary prompt__copy" data-copy-label="{$label}" data-done="{normalize-space(s:copied)}" hidden="hidden">{$label}</button>
      <span class="copy__status visually-hidden" role="status"/>
      <details>
        <summary>{normalize-space(s:preview)}</summary>
        <pre data-copy-text="" tabindex="0">{f:prompt-text(.)}</pre>
      </details>
    </ta-copy>
  </xsl:template>
  <xsl:function name="f:prompt-text" as="xs:string">
    <xsl:param name="prompt" as="element(s:prompt)"/>
    <xsl:sequence select="replace(string($prompt/s:text), '^\s+|\s+$', '')"/>
  </xsl:function>
  <xsl:template match="s:install">
    <xsl:variable name="id" select="generate-id()"/>
    <ta-tabs class="install">
      <xsl:if test="count(s:command) gt 1">
        <div role="tablist" class="ta-tabs ta-tabs--segmented" aria-label="Install for">
          <xsl:for-each select="s:command">
            <button type="button" role="tab" class="ta-tab" id="{$id}-tab-{position()}" aria-controls="{$id}-panel-{position()}" aria-selected="{position() = 1}" tabindex="{if (position() = 1) then 0 else -1}">
              <xsl:sequence select="f:platform(f:package(.))"/>
            </button>
          </xsl:for-each>
        </div>
      </xsl:if>
      <xsl:for-each select="s:command">
        <div class="install__panel" role="{if (count(../s:command) gt 1) then 'tabpanel' else 'group'}" id="{$id}-panel-{position()}" aria-labelledby="{$id}-tab-{position()}">
          <xsl:if test="count(../s:command) = 1">
            <xsl:attribute name="aria-label" select="'Install for ' || f:package(.)/@for"/>
          </xsl:if>
          <xsl:if test="position() gt 1">
            <xsl:attribute name="hidden" select="'hidden'"/>
          </xsl:if>
          <xsl:variable name="package" select="f:package(.)"/>
          <xsl:variable name="release" select="f:releases($package)[1]"/>
          <xsl:variable name="command" as="element()">
            <code class="install__command"><span class="install__prompt" aria-hidden="true">$ </span>{replace(normalize-space(.), '\{version\}', $release?version)}</code>
          </xsl:variable>
          <xsl:sequence select="f:copyable($command)"/>
          <p class="install__version">
            <span>{$package} {$release?version}, {f:date($release?date)}</span>
            <a href="{f:changelog-href($package)}">{$site/s:packages/s:changes}</a>
            <xsl:if test="@guide">
              <a class="install__guide" href="{@guide}">{$package/@for} guide</a>
            </xsl:if>
          </p>
        </div>
      </xsl:for-each>
    </ta-tabs>
  </xsl:template>
  <!-- Every package's releases, behind the install commands' tabs (the
       same tablist name, so the reader's platform holds): the newest
       release open, the older ones folded, each the hand-written part of
       its changelog section, quoted. -->
  <xsl:template match="s:changelog">
    <xsl:variable name="changelog" select="."/>
    <xsl:variable name="id" select="generate-id()"/>
    <xsl:variable name="packages" select="$site/s:packages/s:package"/>
    <ta-tabs class="changelog">
      <div role="tablist" class="ta-tabs ta-tabs--segmented" aria-label="Install for">
        <xsl:for-each select="$packages">
          <button type="button" role="tab" class="ta-tab" id="{$id}-tab-{position()}" aria-controls="{$id}-panel-{position()}" aria-selected="{position() = 1}" tabindex="{if (position() = 1) then 0 else -1}">
            <xsl:sequence select="f:platform(.)"/>
          </button>
        </xsl:for-each>
      </div>
      <xsl:for-each select="$packages">
        <xsl:variable name="package" select="."/>
        <div class="changelog__panel" role="tabpanel" id="{$id}-panel-{position()}" aria-labelledby="{$id}-tab-{position()}">
          <xsl:if test="position() gt 1">
            <xsl:attribute name="hidden" select="'hidden'"/>
          </xsl:if>
          <xsl:for-each select="f:releases($package)">
            <xsl:variable name="release" select="."/>
            <xsl:variable name="title" select="$package || ' ' || ?version || ', ' || f:date(?date)"/>
            <xsl:variable name="body">
              <blockquote class="changelog__quote">
                <xsl:sequence select="f:release-body(?lines)"/>
              </blockquote>
              <p class="changelog__more">
                <a href="{f:release-href($package, $release)}">{$changelog/s:more}</a>
              </p>
            </xsl:variable>
            <xsl:choose>
              <xsl:when test="position() = 1">
                <article class="changelog__release" id="{$package/@id}-{translate(?version, '.', '-')}">
                  <h3 class="changelog__title">{$title}</h3>
                  <xsl:sequence select="$body"/>
                </article>
              </xsl:when>
              <xsl:otherwise>
                <details class="changelog__release" id="{$package/@id}-{translate(?version, '.', '-')}">
                  <summary class="changelog__title">{$title}</summary>
                  <xsl:sequence select="$body"/>
                </details>
              </xsl:otherwise>
            </xsl:choose>
          </xsl:for-each>
        </div>
      </xsl:for-each>
    </ta-tabs>
  </xsl:template>
  <!-- The first action is the one the page wants taken: the primary button. -->
  <xsl:template match="s:actions">
    <xsl:param name="exclude" as="element(s:action)*" select="()"/>
    <xsl:param name="docs-base" as="xs:string" select="''" tunnel="yes"/>
    <p class="actions">
      <xsl:for-each select="s:action except $exclude">
        <a class="ta-btn ta-btn--lg {if (position() = 1) then 'ta-btn--primary' else 'ta-btn--secondary'}" href="{f:href(., $docs-base)}">
          <xsl:apply-templates select="." mode="text"/>
        </a>
      </xsl:for-each>
    </p>
  </xsl:template>
  <!-- ===================================================== inline -->
  <xsl:template match="s:em">
    <em>
      <xsl:apply-templates/>
    </em>
  </xsl:template>
  <xsl:template match="s:strong">
    <strong>
      <xsl:apply-templates/>
    </strong>
  </xsl:template>
  <xsl:template match="s:code">
    <code>
      <xsl:apply-templates/>
    </code>
  </xsl:template>
  <xsl:template match="s:link">
    <xsl:param name="docs-base" as="xs:string" select="''" tunnel="yes"/>
    <xsl:variable name="glossary-target" select="$pages[@id = current()/@to][.//s:glossary/s:term[@id = current()/@section]]"/>
    <a href="{f:href(., $docs-base)}">
      <xsl:if test="exists($glossary-target)">
        <xsl:attribute name="class" select="'glossary-trigger'"/>
        <xsl:attribute name="data-glossary-term" select="@section"/>
      </xsl:if>
      <xsl:if test="@source">
        <xsl:attribute name="class" select="'source-trigger'"/>
        <xsl:attribute name="data-source-popover" select="''"/>
        <xsl:attribute name="data-src" select="f:url(@source)"/>
        <xsl:attribute name="data-source-file" select="tokenize(@source, '/')[last()]"/>
        <xsl:if test="@note">
          <xsl:attribute name="data-source-note" select="@note"/>
        </xsl:if>
      </xsl:if>
      <xsl:apply-templates select="." mode="text"/>
    </a>
  </xsl:template>
  <!-- A link's text: its own, or the title of the page it names. -->
  <xsl:template match="s:link | s:action" mode="text">
    <xsl:choose>
      <xsl:when test="normalize-space(.) != ''">
        <xsl:apply-templates/>
      </xsl:when>
      <xsl:otherwise>{normalize-space($pages[@id = current()/@to]/s:title)}</xsl:otherwise>
    </xsl:choose>
  </xsl:template>
  <xsl:template match="s:fact" mode="text"><xsl:value-of select="f:fact(.)"/></xsl:template>
  <!-- ===================================================== functions -->
  <!-- Where a page is written: "/" and "/x/" as index.html in their
       directory, "/x" as x.html. -->
  <xsl:function name="f:file" as="xs:string">
    <xsl:param name="path" as="xs:string"/>
    <xsl:sequence select="if (ends-with($path, '/')) then substring($path, 2) || 'index.html' else substring($path, 2) || '.html'"/>
  </xsl:function>
  <!-- Where the site serves a file of examples/. -->
  <xsl:function name="f:url" as="xs:string">
    <xsl:param name="src" as="xs:string"/>
    <xsl:sequence select="replace($src, '^.*?examples/', '/examples/')"/>
  </xsl:function>
  <xsl:function name="f:docs-nav-groups" as="element(s:group)*">
    <xsl:sequence select="$site/s:nav/s:group[@label = ('Docs', 'Guides', 'CLI', 'Reference', 'Compare')]"/>
  </xsl:function>
  <xsl:function name="f:docs-page-ids" as="xs:string*">
    <xsl:sequence select="distinct-values(f:docs-nav-groups()[not(@label = 'Compare')]//s:link/@to ! string())"/>
  </xsl:function>
  <xsl:function name="f:is-docs-page" as="xs:boolean">
    <xsl:param name="page" as="element(s:page)"/>
    <xsl:sequence select="$page/@id = f:docs-page-ids() and empty($page/s:command-nav) and empty($page/s:app) and empty($page//s:playground)"/>
  </xsl:function>
  <xsl:function name="f:docs-preview-path" as="xs:string">
    <xsl:param name="page" as="element(s:page)"/>
    <xsl:param name="base" as="xs:string"/>
    <xsl:variable name="clean-base" select="replace($base, '/+$', '')"/>
    <xsl:variable name="entry-id" select="string(($site/s:nav/s:group[@label = 'Docs']/s:link[1]/@to)[1])"/>
    <xsl:variable name="path" select="string($page/@path)"/>
    <xsl:sequence select="if ($page/@id = $entry-id) then $clean-base || '/' else if (starts-with($path, '/docs/')) then $clean-base || '/' || substring-after($path, '/docs/') else $clean-base || $path"/>
  </xsl:function>
  <xsl:function name="f:href" as="xs:string">
    <xsl:param name="link" as="element()"/>
    <xsl:sequence select="f:href($link, '')"/>
  </xsl:function>
  <xsl:function name="f:href" as="xs:string">
    <xsl:param name="link" as="element()"/>
    <xsl:param name="docs-base" as="xs:string"/>
    <xsl:choose>
      <xsl:when test="$link/@href">
        <xsl:sequence select="string($link/@href)"/>
      </xsl:when>
      <xsl:otherwise>
        <xsl:variable name="target" select="$pages[@id = $link/@to][1]"/>
        <xsl:variable name="base-path" select="if ($docs-base != '' and exists($target) and $target/@id = f:docs-page-ids()) then f:docs-preview-path($target, $docs-base) else string($target/@path)"/>
        <xsl:sequence select="$base-path || (if ($link/@section) then '#' || $link/@section else '')"/>
      </xsl:otherwise>
    </xsl:choose>
  </xsl:function>
  <!-- A code block's text: the file `src` names, or its own text with the
       blank first and last lines and the common indentation removed. -->
  <xsl:function name="f:code" as="xs:string">
    <xsl:param name="code" as="element(s:code)"/>
    <xsl:variable name="text" select="if ($code/@fence) then f:fence($code)                                       else if ($code/@src) then unparsed-text(resolve-uri($code/@src, base-uri($code)))                                       else string($code)"/>
    <xsl:variable name="all" select="tokenize(replace(replace($text, '^\s*\n', ''), '\n\s*$', ''), '\n')"/>
    <xsl:variable name="first" select="if ($code/@lines) then xs:integer(substring-before($code/@lines, '-')) else 1"/>
    <xsl:variable name="last" select="if ($code/@lines) then xs:integer(substring-after($code/@lines, '-')) else count($all)"/>
    <xsl:if test="$last gt count($all)">
      <xsl:message terminate="yes">site: {f:where($code)}: lines {$code/@lines} of {$code/@src}, which has {count($all)}</xsl:message>
    </xsl:if>
    <xsl:variable name="lines" select="$all[position() ge $first and position() le $last]"/>
    <xsl:variable name="indent" select="min($lines[normalize-space(.) != ''] ! string-length(replace(., '^( *).*$', '$1')))"/>
    <xsl:sequence select="string-join($lines ! substring(., $indent + 1), '&#xA;')"/>
  </xsl:function>
  <!-- ===================================================== Markdown
       What the site transcludes from the repository's guides. A section
       runs from its "## heading" line to the next "## " line; a fence is
       the lines between two "```" lines; a table is a run of lines that
       start with "|". mise/tasks/test reads them the same way. -->
  <xsl:function name="f:section" as="xs:string*">
    <xsl:param name="node" as="element()"/>
    <xsl:variable name="lines" select="tokenize(unparsed-text(resolve-uri($node/@src, base-uri($node))), '\r?\n')"/>
    <xsl:variable name="start" select="index-of($lines, '## ' || $node/@section)[1]"/>
    <xsl:if test="empty($start)">
      <xsl:message terminate="yes">site: {f:where($node)}: {$node/@src} has no section "## {$node/@section}"</xsl:message>
    </xsl:if>
    <xsl:variable name="after" select="subsequence($lines, $start + 1)"/>
    <xsl:variable name="end" select="(index-of($after ! starts-with(., '## '), true())[1], count($after) + 1)[1]"/>
    <xsl:sequence select="subsequence($after, 1, $end - 1)"/>
  </xsl:function>
  <xsl:function name="f:fence" as="xs:string">
    <xsl:param name="code" as="element(s:code)"/>
    <xsl:variable name="lines" select="f:section($code)"/>
    <xsl:variable name="marks" select="index-of($lines ! starts-with(., '```'), true())"/>
    <xsl:variable name="n" select="xs:integer($code/@fence)"/>
    <xsl:if test="count($marks) lt 2 * $n">
      <xsl:message terminate="yes">site: {f:where($code)}: "## {$code/@section}" of {$code/@src} has no fence {$n}</xsl:message>
    </xsl:if>
    <xsl:sequence select="string-join(subsequence($lines, $marks[2 * $n - 1] + 1, $marks[2 * $n] - $marks[2 * $n - 1] - 1), '&#xA;')"/>
  </xsl:function>
  <xsl:function name="f:table" as="xs:string*">
    <xsl:param name="table" as="element(s:table)"/>
    <xsl:variable name="lines" select="f:section($table)"/>
    <xsl:variable name="row" select="$lines ! starts-with(., '|')"/>
    <xsl:variable name="starts" select="for $i in 1 to count($lines) return (if ($row[$i] and ($i = 1 or not($row[$i - 1]))) then $i else ())"/>
    <xsl:variable name="n" select="xs:integer(($table/@index, 1)[1])"/>
    <xsl:if test="count($starts) lt $n">
      <xsl:message terminate="yes">site: {f:where($table)}: "## {$table/@section}" of {$table/@src} has no table {$n}</xsl:message>
    </xsl:if>
    <xsl:variable name="from" select="$starts[$n]"/>
    <xsl:variable name="rest" select="subsequence($row, $from)"/>
    <xsl:variable name="length" select="(index-of($rest, false())[1] - 1, count($rest))[1]"/>
    <xsl:sequence select="subsequence($lines, $from, $length)"/>
  </xsl:function>
  <xsl:function name="f:cells" as="xs:string*">
    <xsl:param name="row" as="xs:string"/>
    <xsl:sequence select="tokenize(replace($row, '^\s*\|\s*|\s*\|\s*$', ''), '\s*\|\s*')"/>
  </xsl:function>
  <!-- A cell's Markdown: `code` and **strong** kept, a link's text only. -->
  <xsl:function name="f:inline" as="node()*">
    <xsl:param name="text" as="xs:string"/>
    <xsl:analyze-string select="$text" regex="`([^`]+)`|\*\*([^*]+)\*\*|\[([^\]]+)\]\([^)]+\)">
      <xsl:matching-substring>
        <xsl:choose>
          <xsl:when test="regex-group(1)">
            <code>{regex-group(1)}</code>
          </xsl:when>
          <xsl:when test="regex-group(2)">
            <strong>{regex-group(2)}</strong>
          </xsl:when>
          <xsl:otherwise>{regex-group(3)}</xsl:otherwise>
        </xsl:choose>
      </xsl:matching-substring>
      <xsl:non-matching-substring>{.}</xsl:non-matching-substring>
    </xsl:analyze-string>
  </xsl:function>
  <!-- ===================================================== changelogs
       A package's CHANGELOG.md (docs/adr/0002-changelogs.md): a release is
       a "## [version] - date" section, newest first; its hand-written part
       ("### Summary", "### Upgrading": paragraphs and "- " items, a line
       each) runs to the "<!-\- Generated" line, the generated lists after
       it. -->
  <xsl:function name="f:package" as="element(s:package)">
    <xsl:param name="command" as="element()"/>
    <xsl:variable name="package" select="$site/s:packages/s:package[@id = $command/@package]"/>
    <xsl:if test="empty($package)">
      <xsl:message terminate="yes">site: {f:where($command)}: no package "{$command/@package}" in site.xml's packages</xsl:message>
    </xsl:if>
    <xsl:sequence select="$package"/>
  </xsl:function>
  <!-- Each release of a package, newest first: {version, date, lines}. -->
  <xsl:function name="f:releases" as="map(*)*" cache="yes">
    <xsl:param name="package" as="element(s:package)"/>
    <xsl:variable name="lines" select="tokenize(unparsed-text(resolve-uri($package/@changelog, base-uri($package))), '\r?\n')"/>
    <xsl:variable name="starts" select="index-of($lines ! matches(., '^## \[[^\]]+\] - \d{4}-\d{2}-\d{2}$'), true())"/>
    <xsl:if test="empty($starts)">
      <xsl:message terminate="yes">site: {$package/@changelog} has no "## [version] - date" section</xsl:message>
    </xsl:if>
    <xsl:for-each select="$starts">
      <xsl:variable name="i" select="position()"/>
      <xsl:variable name="section" select="subsequence($lines, . + 1, ($starts[$i + 1], count($lines) + 1)[1] - . - 1)"/>
      <xsl:variable name="end" select="(index-of($section ! starts-with(., '&lt;!-- Generated'), true())[1], count($section) + 1)[1]"/>
      <xsl:sequence select="map {         'heading': substring($lines[current()], 4),         'version': replace($lines[current()], '^## \[([^\]]+)\].*$', '$1'),         'date': replace($lines[current()], '^.* - ', ''),         'lines': subsequence($section, 1, $end - 1)       }"/>
    </xsl:for-each>
  </xsl:function>
  <xsl:function name="f:date" as="xs:string">
    <xsl:param name="date" as="xs:string"/>
    <xsl:sequence select="format-date(xs:date($date), '[D] [MNn] [Y]', 'en', (), ())"/>
  </xsl:function>
  <!-- A release's hand-written part: "### " headings, paragraphs, lists. -->
  <xsl:function name="f:release-body" as="node()*">
    <xsl:param name="lines" as="xs:string*"/>
    <xsl:for-each-group select="$lines[normalize-space()]" group-adjacent="if (starts-with(., '- ')) then 'item' else if (starts-with(., '### ')) then 'heading' else 'p' || position()">
      <xsl:choose>
        <xsl:when test="current-grouping-key() = 'heading'">
          <h4>{substring(., 5)}</h4>
        </xsl:when>
        <xsl:when test="current-grouping-key() = 'item'">
          <ul>
            <xsl:for-each select="current-group()">
              <li>
                <xsl:sequence select="f:inline(substring(., 3))"/>
              </li>
            </xsl:for-each>
          </ul>
        </xsl:when>
        <xsl:otherwise>
          <p>
            <xsl:sequence select="f:inline(.)"/>
          </p>
        </xsl:otherwise>
      </xsl:choose>
    </xsl:for-each-group>
  </xsl:function>
  <!-- A release's whole section in the changelog on main, which holds
       every release (an early tag can predate the file): GitHub's anchor
       of the heading. -->
  <xsl:function name="f:release-href" as="xs:string">
    <xsl:param name="package" as="element(s:package)"/>
    <xsl:param name="release" as="map(*)"/>
    <xsl:variable name="directory" select="tokenize($package/@changelog, '/')[last() - 1]"/>
    <xsl:variable name="anchor" select="replace(replace(lower-case($release?heading), '[^a-z0-9 -]', ''), ' ', '-')"/>
    <xsl:sequence select="$site/s:packages/@source || '/blob/main/' || $directory || '/CHANGELOG.md#' || $anchor"/>
  </xsl:function>
  <!-- The changelog's Atom feed (RFC 4287), beside the page that holds
       the changelogs ("/changelog/" as /changelog/feed.xml), which links it
       in its head: an entry per release of each package, newest first, its
       link the release on that page and its content the release's
       hand-written part as the page quotes it. -->
  <xsl:template name="feed">
    <xsl:variable name="page" select="$pages[.//s:changelog][1]"/>
    <xsl:if test="exists($page)">
      <xsl:variable name="changelog" select="($page//s:changelog)[1]"/>
      <xsl:variable name="releases" as="map(*)*">
        <xsl:for-each select="$site/s:packages/s:package">
          <xsl:variable name="package" select="."/>
          <xsl:for-each select="f:releases($package)">
            <xsl:sequence select="map:put(., 'package', $package)"/>
          </xsl:for-each>
        </xsl:for-each>
      </xsl:variable>
      <xsl:variable name="newest-first" select="sort($releases, (), function($release) { xs:date($release?date) }) => reverse()"/>
      <xsl:result-document href="{substring(f:feed-path($page), 2)}" method="xml" indent="yes">
        <feed xmlns="http://www.w3.org/2005/Atom">
          <title>{normalize-space($page/s:title)}</title>
          <subtitle>{normalize-space($page/s:description)}</subtitle>
          <id>{$origin}{f:feed-path($page)}</id>
          <link rel="self" type="application/atom+xml" href="{$origin}{f:feed-path($page)}"/>
          <link rel="alternate" type="text/html" href="{$origin}{$page/@path}"/>
          <updated>{$newest-first[1]?date}T00:00:00Z</updated>
          <author>
            <name>{normalize-space($site/s:name)}</name>
          </author>
          <xsl:for-each select="$newest-first">
            <xsl:variable name="release" select="."/>
            <xsl:variable name="package" select="?package"/>
            <xsl:variable name="href" select="$origin || $page/@path || '#' || $package/@id || '-' || translate(?version, '.', '-')"/>
            <xsl:variable name="body" as="node()*">
              <xsl:sequence select="f:release-body(?lines)"/>
              <p xmlns="">
                <a href="{f:release-href($package, $release)}">{normalize-space($changelog/s:more)}</a>
              </p>
            </xsl:variable>
            <entry>
              <title>{$package} {?version}</title>
              <id>{$href}</id>
              <link rel="alternate" type="text/html" href="{$href}"/>
              <updated>{?date}T00:00:00Z</updated>
              <content type="html">{serialize($body, map { 'method': 'html' })}</content>
            </entry>
          </xsl:for-each>
        </feed>
      </xsl:result-document>
    </xsl:if>
  </xsl:template>
  <!-- The news's Atom feed (RFC 4287), beside the page that lists the
       news ("/news/" as /news/feed.xml), which links it in its head, as
       every post does: an entry per post and per release, newest first. A
       post's links the post, its author the post's, its summary the post's
       description; a release's links its section on the changelog page,
       its summary the first paragraph of the release's summary. -->
  <xsl:template name="news-feed">
    <xsl:variable name="page" select="$pages[.//s:news][1]"/>
    <xsl:if test="exists($page)">
      <xsl:variable name="entries" select="f:news()"/>
      <xsl:result-document href="{substring(f:feed-path($page), 2)}" method="xml" indent="yes">
        <feed xmlns="http://www.w3.org/2005/Atom">
          <title>{normalize-space($page/s:title)}</title>
          <subtitle>{normalize-space($page/s:description)}</subtitle>
          <id>{$origin}{f:feed-path($page)}</id>
          <link rel="self" type="application/atom+xml" href="{$origin}{f:feed-path($page)}"/>
          <link rel="alternate" type="text/html" href="{$origin}{$page/@path}"/>
          <updated>{($entries[1]?date, f:lastmod($page), '2026-01-01')[1]}T00:00:00Z</updated>
          <author>
            <name>{normalize-space($site/s:name)}</name>
          </author>
          <xsl:for-each select="$entries">
            <xsl:choose>
              <xsl:when test="?kind = 'post'">
                <xsl:variable name="post" select="?page"/>
                <entry>
                  <title>{normalize-space($post/s:title)}</title>
                  <id>{$origin}{$post/@path}</id>
                  <link rel="alternate" type="text/html" href="{$origin}{$post/@path}"/>
                  <published>{?date}T00:00:00Z</published>
                  <updated>{?date}T00:00:00Z</updated>
                  <author>
                    <name>{normalize-space($post/s:hero/s:author)}</name>
                    <uri>{$post/s:hero/s:author/@href}</uri>
                  </author>
                  <category term="post" label="{normalize-space($page//s:news/s:post)}"/>
                  <summary>{normalize-space($post/s:description)}</summary>
                </entry>
              </xsl:when>
              <xsl:otherwise>
                <entry>
                  <title>{?title}</title>
                  <id>{$origin}{?href}</id>
                  <link rel="alternate" type="text/html" href="{$origin}{?href}"/>
                  <published>{?date}T00:00:00Z</published>
                  <updated>{?date}T00:00:00Z</updated>
                  <category term="release" label="{normalize-space($page//s:news/s:release)}"/>
                  <summary type="html">{serialize(f:inline(string(?summary)), map { 'method': 'html' })}</summary>
                </entry>
              </xsl:otherwise>
            </xsl:choose>
          </xsl:for-each>
        </feed>
      </xsl:result-document>
    </xsl:if>
  </xsl:template>
  <!-- The news, newest first, as maps: a post's {kind: 'post', date,
       page}, a release's {kind: 'release', date, title, href, summary},
       one per release of each changelog of site.xml's packages (packages
       that share a changelog, @tinyactors/node and @tinyactors/wasm, share
       its entries: "@tinyactors/node and @tinyactors/wasm 0.5.0"), its
       href the release on the changelog page (the first package's), its
       summary the first paragraph of the release's hand-written part. On
       one day, posts come first, then releases in the packages' order. -->
  <xsl:function name="f:news" as="map(*)*" cache="yes">
    <xsl:variable name="changelog" select="$pages[.//s:changelog][1]"/>
    <xsl:variable name="entries" as="map(*)*">
      <xsl:for-each select="f:posts()">
        <xsl:sequence select="map { 'kind': 'post', 'date': string(s:hero/s:published), 'page': . }"/>
      </xsl:for-each>
      <xsl:if test="exists($changelog)">
        <xsl:for-each-group select="$site/s:packages/s:package" group-by="@changelog">
          <xsl:variable name="packages" select="current-group()"/>
          <xsl:for-each select="f:releases($packages[1])">
            <xsl:sequence select="map {               'kind': 'release',               'date': ?date,               'title': string-join($packages ! normalize-space(.), ' and ') || ' ' || ?version,               'href': $changelog/@path || '#' || $packages[1]/@id || '-' || translate(?version, '.', '-'),               'summary': (?lines[normalize-space()][not(matches(., '^(#|- |&lt;!--)'))])[1]             }"/>
          </xsl:for-each>
        </xsl:for-each-group>
      </xsl:if>
    </xsl:variable>
    <xsl:perform-sort select="$entries">
      <xsl:sort select="?date" order="descending"/>
    </xsl:perform-sort>
  </xsl:function>
  <!-- Where the build serves an image of content/images/ ("../images/x.jpg"
       from a page, "../images/news/name/x.png" from a post): under
       /assets/images/. -->
  <xsl:function name="f:image-path" as="xs:string">
    <xsl:param name="src" as="xs:string"/>
    <xsl:sequence select="replace($src, '^(\.\./)+images/', '/assets/images/')"/>
  </xsl:function>
  <!-- The site's posts (each page whose hero has a published date),
       newest first. -->
  <xsl:function name="f:posts" as="element(s:page)*">
    <xsl:sequence select="sort($pages[s:hero/s:published], (), function($post) { xs:date($post/s:hero/s:published) }) => reverse()"/>
  </xsl:function>
  <!-- The page whose feed a page links in its head: its own, for the page
       of the changelogs or of the news; the news's, for a post. -->
  <xsl:function name="f:feed-page" as="element(s:page)?">
    <xsl:param name="page" as="element(s:page)"/>
    <xsl:sequence select="if ($page//(s:changelog, s:news)) then $page                           else if ($page/s:hero/s:published) then $pages[.//s:news][1]                           else ()"/>
  </xsl:function>
  <xsl:function name="f:feed-path" as="xs:string">
    <xsl:param name="page" as="element(s:page)"/>
    <xsl:sequence select="$page/@path || 'feed.xml'"/>
  </xsl:function>
  <!-- The page that holds the changelogs, at the newest release of `package`. -->
  <xsl:function name="f:changelog-href" as="xs:string">
    <xsl:param name="package" as="element(s:package)"/>
    <xsl:variable name="page" select="$pages[.//s:changelog][1]"/>
    <xsl:if test="empty($page)">
      <xsl:message terminate="yes">site: install commands link to the changelogs, and no page holds a changelog</xsl:message>
    </xsl:if>
    <xsl:sequence select="$page/@path || '#' || $package/@id || '-' || translate(f:releases($package)[1]?version, '.', '-')"/>
  </xsl:function>
  <!-- A code block's text: highlighted later by components/highlight.mjs
       (its language), the live example's output written by its run. -->
  <xsl:function name="f:pre" as="element()">
    <xsl:param name="code" as="element(s:code)?"/>
    <pre tabindex="0">
      <code>
        <xsl:if test="$code"><xsl:attribute name="data-language" select="$code/@language"/>{f:code($code)}</xsl:if>
      </code>
    </pre>
  </xsl:function>
  <!-- A block of code a reader can copy (components/copy.mjs): a button
       over its top right corner, shown on hover, focus or a tap, that copies
       its text but what is aria-hidden (a command's prompt). Hidden until
       the component makes it work. The icons are Lucide's (lucide-static,
       ISC), inlined so they take the text's colour. -->
  <xsl:function name="f:copyable" as="element()">
    <xsl:param name="block" as="element()"/>
    <ta-copy class="copy">
      <xsl:sequence select="$block"/>
      <button type="button" class="copy__button" aria-label="Copy code" title="Copy" data-done="Copied" hidden="hidden">
        <xsl:sequence select="f:lucide('copy', 'copy__icon copy__icon--copy')"/>
        <xsl:sequence select="f:lucide('check', 'copy__icon copy__icon--done')"/>
      </button>
      <span class="copy__status visually-hidden" role="status"/>
    </ta-copy>
  </xsl:function>
  <!-- A Lucide icon, from the site's lucide-static (its package.json). -->
  <xsl:function name="f:lucide" as="element()" cache="yes">
    <xsl:param name="name" as="xs:string"/>
    <xsl:param name="class" as="xs:string"/>
    <xsl:variable name="svg" select="doc(resolve-uri('../node_modules/lucide-static/icons/' || $name || '.svg', base-uri($site)))/*"/>
    <svg xmlns="http://www.w3.org/2000/svg" viewBox="{$svg/@viewBox}" class="{$class}" aria-hidden="true" focusable="false">
      <xsl:copy-of select="$svg/(@fill, @stroke, @stroke-width, @stroke-linecap, @stroke-linejoin)"/>
      <xsl:copy-of select="$svg/*"/>
    </svg>
  </xsl:function>
  <!-- ===================================================== platforms
       A package's platforms as their icons (its `runs-on`; icons/platforms/,
       served at /assets/platforms/): a logo as an image of its own (their
       gradients have ids, which an inlined copy would repeat), the globe of
       a browser inlined, so it takes the text's colour. The package's `for`
       is the accessible name, as text a screen reader reads and the tabs
       compare (components/tabs.mjs), and the tooltip. -->
  <xsl:function name="f:platform" as="element()">
    <xsl:param name="package" as="element(s:package)"/>
    <span class="platform" title="{$package/@for}">
      <xsl:for-each select="tokenize($package/@runs-on)">
        <xsl:sequence select="f:icon(.)"/>
      </xsl:for-each>
      <span class="visually-hidden">{$package/@for}</span>
    </span>
  </xsl:function>
  <xsl:function name="f:icon" as="element()" cache="yes">
    <xsl:param name="platform" as="xs:string"/>
    <xsl:choose>
      <xsl:when test="$platform = 'browser'">
        <xsl:sequence select="f:inline-icon($platform)"/>
      </xsl:when>
      <xsl:otherwise>
        <img class="platform__icon platform__icon--{$platform}" src="/assets/platforms/{$platform}.svg" alt="" width="18" height="18"/>
      </xsl:otherwise>
    </xsl:choose>
  </xsl:function>
  <xsl:function name="f:inline-icon" as="element()">
    <xsl:param name="platform" as="xs:string"/>
    <xsl:variable name="svg" select="doc(resolve-uri('../icons/platforms/' || $platform || '.svg', static-base-uri()))/*"/>
    <svg xmlns="http://www.w3.org/2000/svg" viewBox="{$svg/@viewBox}" class="platform__icon platform__icon--{$platform}" aria-hidden="true" focusable="false">
      <xsl:copy-of select="$svg/(@fill, @stroke, @stroke-width, @stroke-linecap, @stroke-linejoin)"/>
      <xsl:if test="empty($svg/@fill)">
        <xsl:attribute name="fill" select="'currentColor'"/>
      </xsl:if>
      <xsl:copy-of select="$svg/* except $svg/*:title"/>
    </svg>
  </xsl:function>
  <!-- Every need of these audiences, as "audience.need". -->
  <xsl:function name="f:needs" as="xs:string*">
    <xsl:param name="audiences" as="element(s:audience)*"/>
    <xsl:sequence select="$audiences ! (let $a := @id return (s:want, s:task, s:objection) ! ($a || '.' || @id))"/>
  </xsl:function>
  <xsl:function name="f:where" as="xs:string">
    <xsl:param name="node" as="element()"/>
    <xsl:sequence select="replace(base-uri($node), '^.*/content/', 'content/')"/>
  </xsl:function>
  <!-- ===================================================== the CLI
       The pages of the command's commands (mise/cli.rb, build/cli/cli.xml),
       made of the content's own blocks so the HTML, the Markdown and the
       checks treat them as any page: no word of them is written here. The
       help's text is the command's, the headings and labels the content's
       (<commands>), each command's page at the commands page's path
       followed by its name, its id the page's followed by "-" and its
       name. -->
  <!-- A namespace URI's path on the site, when the URI is of $origin or
       of the alias that redirects to it; empty otherwise. -->
  <xsl:function name="f:namespace-path" as="xs:string?">
    <xsl:param name="uri" as="xs:string"/>
    <xsl:sequence select="($origins[starts-with($uri, . || '/')] ! substring-after($uri, .))[1]"/>
  </xsl:function>
  <!-- A page per namespace of site.xml's `namespaces`, at its URI's
       path: a reference whose headline is the namespace's title. -->
  <xsl:function name="f:namespace-pages" as="element(s:page)*">
    <xsl:for-each select="$site/s:namespaces/s:namespace">
      <xsl:variable name="path" select="f:namespace-path(@uri)"/>
      <s:page id="ns-{translate(substring-after($path, '/ns/'), '/', '-')}" path="{$path}">
        <xsl:sequence select="s:title, s:description"/>
        <s:reference>
          <s:headline>
            <xsl:sequence select="s:title/node()"/>
          </s:headline>
          <xsl:sequence select="* except (s:title, s:description)"/>
        </s:reference>
      </s:page>
    </xsl:for-each>
  </xsl:function>
  <!-- When a page's content last changed, as a date: its own entry in
       $dates, a command's page its commands page's, any other page (a
       namespace's) site.xml's. Empty when the build gave no dates. -->
  <xsl:function name="f:lastmod" as="xs:string?">
    <xsl:param name="page" as="element(s:page)"/>
    <xsl:variable name="commands-path" select="string($commands/ancestor::s:page/@path)"/>
    <xsl:sequence select="($dates-doc/page[@path = $page/@path]/@date,                            if ($commands-path != '' and starts-with($page/@path, $commands-path)) then $dates-doc/page[@path = $commands-path]/@date else (),                            $dates-doc/@site)[1] ! string(.)"/>
  </xsl:function>
  <xsl:function name="f:command-pages" as="element(s:page)*">
    <xsl:variable name="page" select="$commands/ancestor::s:page"/>
    <xsl:for-each select="$cli-doc/command">
      <xsl:variable name="name" select="string(@name)"/>
      <xsl:variable name="help" select="help"/>
      <s:page id="{$page/@id}-{$name}" path="{$page/@path}{$name}/">
        <s:title>{f:fill($commands/s:title, 'command', $name)}</s:title>
        <s:description>{f:sentence($help/@summary)}</s:description>
        <s:purpose kind="reference" for="{$commands/@for}"/>
        <s:hero>
          <s:headline>
            <s:code>{$cli-doc/help/@name} {$name}</s:code>
          </s:headline>
          <s:lede>
            <xsl:sequence select="f:help-text(f:sentence($help/@summary))"/>
          </s:lede>
        </s:hero>
        <s:section id="usage">
          <s:heading>{normalize-space($commands/s:usage)}</s:heading>
          <s:code language="shell">{$help/@usage}</s:code>
          <xsl:if test="normalize-space($help/@description)">
            <s:p>
              <xsl:sequence select="f:help-text($help/@description)"/>
            </s:p>
          </xsl:if>
        </s:section>
        <s:section id="options">
          <s:heading>{normalize-space($commands/s:options)}</s:heading>
          <xsl:if test="$help/options/option">
            <xsl:sequence select="f:options-list($help/options/option)"/>
          </xsl:if>
          <xsl:choose>
            <xsl:when test="$commands/s:shared">
              <s:p>
                <xsl:sequence select="$commands/s:shared/node()"/>
              </s:p>
            </xsl:when>
            <xsl:otherwise>
              <xsl:sequence select="f:options-list($help/programOptions/option)"/>
            </xsl:otherwise>
          </xsl:choose>
        </s:section>
        <xsl:if test="runs/example">
          <s:section id="examples">
            <s:heading>{normalize-space($commands/s:examples)}</s:heading>
            <xsl:for-each select="runs/example">
              <xsl:variable name="caption" select="string-join((                   if (normalize-space(@caption)) then f:sentence(replace(normalize-space(@caption), ':$', '')) else (),                   if (@status != 0) then f:fill($commands/s:status, 'status', @status) else ()), ' ')"/>
              <s:example>
                <s:code language="shell">{@line}</s:code>
                <xsl:if test="normalize-space(output)">
                  <s:code language="{f:output-language(@line, $name)}" role="output">{output}</s:code>
                </xsl:if>
                <xsl:if test="$caption">
                  <s:caption>
                    <xsl:sequence select="f:help-text($caption)"/>
                  </s:caption>
                </xsl:if>
              </s:example>
              <xsl:for-each select="svg">
                <s:drawing href="{$page/@path}{@href}" alt="{../@line}" file="{@file}"/>
              </xsl:for-each>
            </xsl:for-each>
          </s:section>
        </xsl:if>
        <!-- the help's exit statuses, when it gives them: each status and
             when the command exits with it -->
        <xsl:variable name="statuses" select="$help/*[matches(local-name(), '^exit', 'i')]/*[(@status, @code)]"/>
        <xsl:if test="$statuses">
          <s:section id="exit-status">
            <s:heading>{normalize-space($commands/s:exit-status)}</s:heading>
            <s:list>
              <xsl:for-each select="$statuses">
                <s:item>
                  <s:term>
                    <s:code>{(@status, @code)[1]}</s:code>
                  </s:term>
                  <s:text>
                    <xsl:sequence select="f:help-text(f:sentence((@description, @meaning, @when, string(.))[normalize-space()][1]))"/>
                  </s:text>
                </s:item>
              </xsl:for-each>
            </s:list>
          </s:section>
        </xsl:if>
        <xsl:variable name="see" select="$commands/(s:related, s:artifact)[@command = $name]"/>
        <!-- the commands that do a job with this one, in the jobs' order -->
        <xsl:variable name="siblings" select="distinct-values($commands/s:job[tokenize(normalize-space(@commands), ' ') = $name]/tokenize(normalize-space(@commands), ' '))[. != $name]"/>
        <xsl:if test="$see or exists($siblings)">
          <s:section id="see">
            <s:heading>{normalize-space($commands/s:see)}</s:heading>
            <s:list>
              <xsl:for-each select="$see">
                <s:item>
                  <s:text>
                    <xsl:choose>
                      <xsl:when test="self::s:related">
                        <xsl:sequence select="s:link"/>
                      </xsl:when>
                      <xsl:otherwise>
                        <s:link href="{$page/@path}{@file}">{normalize-space(.)}</s:link>
                      </xsl:otherwise>
                    </xsl:choose>
                  </s:text>
                </s:item>
              </xsl:for-each>
              <xsl:for-each select="$siblings">
                <xsl:variable name="command" select="$cli-doc/help/commands/command[@command = current()]"/>
                <s:item>
                  <s:term>
                    <s:link to="{$page/@id}-{.}">
                      <s:code>{$cli-doc/help/@name} {.}</s:code>
                    </s:link>
                  </s:term>
                  <s:text>
                    <xsl:sequence select="f:help-text(f:sentence($command/@summary))"/>
                  </s:text>
                </s:item>
              </xsl:for-each>
            </s:list>
          </s:section>
        </xsl:if>
        <!-- every command beside the page (render: the command layout) -->
        <s:command-nav current="{$name}"/>
      </s:page>
    </xsl:for-each>
  </xsl:function>
  <!-- A command's page ends with the way to the others: the one before and
       the one after it in the help's order, then every command, this one
       marked. -->
  <!-- Every command, beside a command's page: under each job's name its
       commands, this one marked. On a narrow screen it follows the page. -->
  <xsl:template match="s:command-nav" mode="sidebar">
    <xsl:variable name="page" select="$commands/ancestor::s:page"/>
    <xsl:variable name="names" select="$cli-doc/help/commands/command/@command ! string()"/>
    <xsl:variable name="current" select="string(@current)"/>
    <xsl:variable name="groups" as="map(*)*" select="if ($commands/s:job)         then $commands/s:job ! map { 'name': s:name, 'names': tokenize(normalize-space(@commands), ' ') }         else map { 'name': (), 'names': $names }"/>
    <nav class="command-sidebar" aria-labelledby="command-sidebar-title">
      <p class="command-sidebar__title" id="command-sidebar-title">
        <a href="{$page/@path}">{normalize-space($commands/s:all)}</a>
      </p>
      <xsl:for-each select="$groups">
        <p class="command-sidebar__label">
          <xsl:apply-templates select="?name/node()"/>
        </p>
        <ul class="command-sidebar__list">
          <xsl:for-each select="?names">
            <li>
              <xsl:choose>
                <xsl:when test=". = $current">
                  <a href="{$page/@path}{.}/" aria-current="page">
                    <code>{.}</code>
                  </a>
                </xsl:when>
                <xsl:otherwise>
                  <a href="{$page/@path}{.}/">
                    <code>{.}</code>
                  </a>
                </xsl:otherwise>
              </xsl:choose>
            </li>
          </xsl:for-each>
        </ul>
      </xsl:for-each>
    </nav>
  </xsl:template>
  <!-- The command before and the one after, in the help's order, at the
       page's end. -->
  <xsl:template match="s:command-nav" mode="steps">
    <xsl:variable name="page" select="$commands/ancestor::s:page"/>
    <xsl:variable name="names" select="$cli-doc/help/commands/command/@command ! string()"/>
    <xsl:variable name="at" select="index-of($names, string(@current))[1]"/>
    <xsl:variable name="program" select="string($cli-doc/help/@name)"/>
    <nav class="command-steps wrap" aria-label="{normalize-space($commands/s:all)}">
      <xsl:if test="$at gt 1">
        <a class="command-steps__step" rel="prev" href="{$page/@path}{$names[$at - 1]}/">
          <span aria-hidden="true">← </span>
          <code>{$program} {$names[$at - 1]}</code>
        </a>
      </xsl:if>
      <xsl:if test="$at lt count($names)">
        <a class="command-steps__step command-steps__step--next" rel="next" href="{$page/@path}{$names[$at + 1]}/">
          <code>{$program} {$names[$at + 1]}</code>
          <span aria-hidden="true"> →</span>
        </a>
      </xsl:if>
    </nav>
  </xsl:template>
  <!-- Options as a list of terms: each one's names, then what it does,
       then the values it takes (the help's own words; the content's word
       for "values"). A list, not a table: a description wraps, and on a
       phone each option stacks. -->
  <xsl:function name="f:options-list" as="element(s:list)">
    <xsl:param name="options" as="element(option)*"/>
    <s:list>
      <xsl:for-each select="$options">
        <xsl:variable name="values" select="tokenize(@values, ',\s*')[. != '']"/>
        <s:item>
          <s:term>
            <s:code>{@option}</s:code>
          </s:term>
          <s:text>
            <xsl:sequence select="f:help-text(f:sentence(@description))"/>
            <xsl:if test="exists($values) and not(contains(@description, normalize-space($commands/s:values) || ':'))">
              <xsl:text> </xsl:text>{normalize-space($commands/s:values)}: <xsl:for-each select="$values"><xsl:if test="position() gt 1">, </xsl:if><s:code>{.}</s:code></xsl:for-each>.</xsl:if>
          </s:text>
        </s:item>
      </xsl:for-each>
    </s:list>
  </xsl:function>
  <!-- The commands page's blocks: the program's usage, then each command
       (in a section of their own, as the templates of a section's blocks match them). -->
  <xsl:function name="f:commands-blocks" as="element()*">
    <xsl:variable name="page" select="$commands/ancestor::s:page"/>
    <xsl:variable name="blocks" as="element(s:section)">
      <s:section id="commands">
        <s:p>
          <s:code>{$cli-doc/help/@usage}</s:code>
        </s:p>
        <xsl:choose>
          <!-- by job, as the content groups them -->
          <xsl:when test="$commands/s:job">
            <xsl:for-each select="$commands/s:job">
              <s:command-group id="{@id}">
                <s:name>
                  <xsl:sequence select="s:name/node()"/>
                </s:name>
                <s:summary>
                  <xsl:sequence select="s:summary/node()"/>
                </s:summary>
                <xsl:sequence select="f:command-items(tokenize(normalize-space(@commands), ' '))"/>
              </s:command-group>
            </xsl:for-each>
          </xsl:when>
          <xsl:otherwise>
            <xsl:sequence select="f:command-items($cli-doc/help/commands/command/@command ! string())"/>
          </xsl:otherwise>
        </xsl:choose>
        <!-- the options every command takes, once, where each command's page links -->
        <s:command-group id="program-options">
          <s:name>{normalize-space($commands/s:program-options)}</s:name>
          <xsl:sequence select="f:options-list(($cli-doc/command/help/programOptions)[1]/option)"/>
        </s:command-group>
      </s:section>
    </xsl:variable>
    <xsl:sequence select="$blocks/*"/>
  </xsl:function>
  <!-- The commands named, each linked to its page with its summary. -->
  <xsl:function name="f:command-items" as="element(s:list)">
    <xsl:param name="names" as="xs:string*"/>
    <xsl:variable name="page" select="$commands/ancestor::s:page"/>
    <s:list>
      <xsl:for-each select="$names">
        <xsl:variable name="command" select="$cli-doc/help/commands/command[@command = current()]"/>
        <s:item>
          <s:term>
            <s:link to="{$page/@id}-{.}">
              <s:code>{$cli-doc/help/@name} {.}</s:code>
            </s:link>
          </s:term>
          <s:text>
            <xsl:sequence select="f:help-text(f:sentence($command/@summary))"/>
          </s:text>
        </s:item>
      </xsl:for-each>
    </s:list>
  </xsl:function>
  <!-- A group of the commands page: its name as a heading that links to
       itself, what the group is for, and its commands or options. -->
  <xsl:template match="s:command-group">
    <div class="command-group" id="{@id}">
      <h3 class="command-group__name">
        <a class="section__anchor" href="#{@id}">
          <xsl:apply-templates select="s:name/node()"/>
        </a>
      </h3>
      <xsl:if test="s:summary">
        <p class="prose command-group__summary">
          <xsl:apply-templates select="s:summary/node()"/>
        </p>
      </xsl:if>
      <xsl:apply-templates select="s:list"/>
    </div>
  </xsl:template>
  <!-- The placeholders the command's usage lines and options name (INPUT,
       DIR, FORMAT, ...), which its prose refers to; "ID" is a word too. -->
  <xsl:variable name="metavariables" as="xs:string*" select="distinct-values(       ($cli-doc//@usage, $cli-doc//option/@option) ! tokenize(., '[^A-Z0-9_]+')[matches(., '^[A-Z][A-Z0-9_]+$')][. != 'ID'])"/>
  <!-- The help's prose with what a reader types set as code: an option
       (a dash or two and a name, with its =VALUE), a placeholder of the usage (INPUT,
       NAME=VALUE), a file or an extension (order.scxml, .tai) and an
       element (<system>). -->
  <xsl:function name="f:help-text" as="node()*">
    <xsl:param name="text" as="xs:string"/>
    <xsl:variable name="meta" select="if (exists($metavariables)) then string-join($metavariables, '|') else 'NO_PLACEHOLDER'"/>
    <xsl:variable name="re" select="'(^|[\s(\[,;&quot;''])(--?[A-Za-z][A-Za-z0-9-]*(=[^\s,;)]+)?|(' || $meta || ')(=[^\s,;)]+)?(\.\.\.)?|[A-Za-z0-9_*/-]*\.(scxml|tai|jsonl|json|xml|svg|snapshot|md)|&lt;[a-z][a-z-]*>)'"/>
    <xsl:analyze-string select="$text" regex="{$re}">
      <xsl:matching-substring>
        <xsl:value-of select="regex-group(1)"/>
        <s:code>{regex-group(2)}</s:code>
      </xsl:matching-substring>
      <xsl:non-matching-substring>
        <xsl:value-of select="."/>
      </xsl:non-matching-substring>
    </xsl:analyze-string>
  </xsl:function>
  <!-- The content's words with "{name}" filled in. -->
  <xsl:function name="f:fill" as="xs:string">
    <xsl:param name="words" as="element()"/>
    <xsl:param name="name" as="xs:string"/>
    <xsl:param name="value" as="xs:string"/>
    <xsl:sequence select="replace(normalize-space($words), '{' || $name || '}', $value, 'q')"/>
  </xsl:function>
  <!-- The help's lowercase summary as a sentence. -->
  <xsl:function name="f:sentence" as="xs:string">
    <xsl:param name="text" as="xs:string"/>
    <xsl:variable name="text" select="normalize-space($text)"/>
    <xsl:sequence select="upper-case(substring($text, 1, 1)) || substring($text, 2) || (if (matches($text, '[.!?]$')) then '' else '.')"/>
  </xsl:function>
</xsl:stylesheet>
