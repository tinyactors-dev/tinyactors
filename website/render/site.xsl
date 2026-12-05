<?xml version="1.0" encoding="UTF-8"?>
<!--
  tinyactors.dev's own templates over the site kit's stylesheet
  (kit/render/site.xsl, which says what it writes): the home page's motion
  and its hero's exhibit, the anthill, and the presence ants on every page.
  Run as the kit's:

    sxml transform -\-result-directory=build/site render/site.xsl content/site.xml
-->
<xsl:stylesheet version="4.0"
                xmlns:xsl="http://www.w3.org/1999/XSL/Transform"
                xmlns:xs="http://www.w3.org/2001/XMLSchema"
                xmlns:s="https://www.tinyactors.dev/ns/site"
                xmlns:f="https://www.tinyactors.dev/ns/site/functions"
                exclude-result-prefixes="xs s f"
                expand-text="yes">

  <xsl:import href="../kit/render/site.xsl"/>

  <!-- The home page's motion (demos/homepage-motion), served at
       /assets/homepage/: its typeface preloaded, its layout and its script. -->
  <xsl:template match="s:page[@id = 'home']" mode="head-before-styles">
    <link rel="preload" href="/assets/homepage/newsreader-latin.woff2" as="font" type="font/woff2" crossorigin="anonymous"/>
  </xsl:template>
  <xsl:template match="s:page[@id = 'home']" mode="head-after-styles">
    <link rel="stylesheet" href="/assets/homepage/layout.css?v={$version}"/>
    <script type="module" src="/assets/homepage/main.mjs?v={$version}"></script>
  </xsl:template>

  <!-- Where the site serves a file a page names: the home page's motion
       under /assets/homepage/, the examples under /examples/. -->
  <xsl:function name="f:url" as="xs:string">
    <xsl:param name="src" as="xs:string"/>
    <xsl:sequence select="if (matches($src, '^\.\./(\.\./)*demos/homepage-motion/'))
                          then replace($src, '^\.\./(\.\./)*demos/homepage-motion/', '/assets/homepage/')
                          else replace($src, '^.*?examples/', '/examples/')"/>
  </xsl:function>

  <!-- The home page's hero shows its action to the anthill as an exhibit:
       a cover with the chart, which starts the anthill in place. -->
  <xsl:function name="f:hero-exhibit" as="element(s:action)*">
    <xsl:param name="hero" as="element(s:hero)"/>
    <xsl:sequence select="if ($hero/parent::s:page/@id = 'home') then $hero/s:actions/s:action[@to = 'anthill'] else ()"/>
  </xsl:function>
  <xsl:template match="s:action" mode="hero-exhibit">
    <div class="hero__exhibit">
      <div class="hero__exhibit-cover ta-instrument">
        <div class="hero__exhibit-chart" aria-hidden="true"/>
        <a class="ta-btn ta-btn--primary" href="{f:href(.)}" data-start-anthill=""><xsl:apply-templates select="." mode="text"/></a>
      </div>
    </div>
  </xsl:template>

  <!-- Every page ends with the presence ants. -->
  <xsl:template match="s:page" mode="body-end">
    <xsl:apply-templates select="$site/s:presence">
      <xsl:with-param name="current" select="."/>
    </xsl:apply-templates>
  </xsl:template>

  <!-- Presence (docs/presence.md): the ant button, which opens the site's
       navigation, the switch for this tab's ant and the greeting line;
       presence/client.mjs runs it. Its words are the content's, handed to
       the script as data attributes. -->
  <xsl:template match="s:presence">
    <xsl:param name="current" as="element(s:page)"/>
    <div class="presence" data-server="{@server}" data-greeted="{normalize-space(s:greeted)}"
         data-greeted-anonymous="{normalize-space(s:greeted-anonymous)}" data-count="{normalize-space(s:count)}">
      <xsl:if test="$current/@id = 'home'"><xsl:attribute name="data-start-on-open"/></xsl:if>
      <p class="presence__toast" role="status" hidden=""></p>
      <button class="presence__button" type="button" popovertarget="presence-menu" aria-label="{normalize-space(s:label)}">
        <picture><source srcset="/assets/brand/logo-mark-dark.svg" media="(prefers-color-scheme: dark)"/><img src="/assets/brand/logo-mark.svg" alt="" width="30" height="30"/></picture>
      </button>
      <div class="presence__menu" id="presence-menu" popover="">
        <nav class="presence__links" aria-label="Site">
          <xsl:call-template name="nav-links">
            <xsl:with-param name="current" select="$current"/>
          </xsl:call-template>
        </nav>
        <div class="presence__controls">
          <!-- One row: the switch, the greeting, and the count as the ant
               mark and a number (its sentence is its accessible name). -->
          <div class="presence__row">
            <button class="presence__switch" type="button" role="switch" aria-checked="true">
              <span class="presence__pill" aria-hidden="true"></span>
              <span>{normalize-space(s:switch)}</span>
            </button>
            <button class="presence__greet" type="button">{normalize-space(s:greet)}</button>
            <span class="presence__count" role="img" hidden="">
              <picture><source srcset="/assets/brand/logo-mark-dark.svg" media="(prefers-color-scheme: dark)"/><img src="/assets/brand/logo-mark.svg" alt="" width="16" height="16"/></picture>
              <span class="presence__number"></span>
            </span>
          </div>
          <p class="presence__status"></p>
        </div>
      </div>
    </div>
    <script type="module" src="/assets/presence/client.mjs?v={$version}"></script>
  </xsl:template>

</xsl:stylesheet>
