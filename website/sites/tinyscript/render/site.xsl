<?xml version="1.0" encoding="UTF-8"?>
<!--
  tinyscript.tinyactors.dev's own templates over the site kit's stylesheet
  (website/kit/render/site.xsl, which says what it writes): the reference,
  made from tinyscript's specification at the commit site.xml's <spec>
  pins, and the analytics beacon. Run as the kit's, with the
  specification (mise/site.rb reads it from git):

    sxml transform -\-result-directory=build/site -\-param=spec=file:///.../tinyscript.xml render/site.xsl content/site.xml
-->
<xsl:stylesheet version="4.0"
                xmlns:xsl="http://www.w3.org/1999/XSL/Transform"
                xmlns:xs="http://www.w3.org/2001/XMLSchema"
                xmlns:s="https://www.tinyactors.dev/ns/site"
                xmlns:f="https://www.tinyactors.dev/ns/site/functions"
                xmlns:r="https://www.tinyactors.dev/ns/research"
                exclude-result-prefixes="xs s f r"
                expand-text="yes">

  <xsl:import href="../../../kit/render/site.xsl"/>

  <!-- The specification, valid against its own schema (mise run validate). -->
  <xsl:param name="spec" as="xs:string" required="yes"/>
  <xsl:variable name="features" select="doc($spec)/tinyscript/features/feature"/>
  <xsl:variable name="commit" select="string($site/s:spec/@commit)"/>
  <!-- The competitor research (research/competitors.xml, valid against
       schema/research.xsd): /compare/ is made from it. -->
  <xsl:param name="research" as="xs:string" required="yes"/>
  <xsl:variable name="compared" select="doc($research)/r:research/r:competitor[not(@status = 'unrelated')]"/>
  <!-- A file of tinyscript at the pinned commit. -->
  <xsl:function name="f:spec-href" as="xs:string">
    <xsl:param name="path" as="xs:string"/>
    <xsl:sequence select="$site/s:spec/@repository || '/blob/' || $commit || '/tinyscript/' || $path"/>
  </xsl:function>

  <!-- The feature areas, in the order the reference lists them, each with
       the name its page has. An area the specification has and this list
       does not stops the build. -->
  <xsl:variable name="areas" as="map(xs:string, xs:string)" select="map:merge((
      map:entry('language', 'Language'),
      map:entry('statements', 'Statements and declarations'),
      map:entry('expressions', 'Expressions'),
      map:entry('operators', 'Operators'),
      map:entry('built-in', 'Built-in objects'),
      map:entry('web-platform', 'Web platform APIs'),
      map:entry('TypeScript', 'TypeScript')), map{'duplicates': 'reject'})"
      xmlns:map="http://www.w3.org/2005/xpath-functions/map"/>
  <xsl:variable name="area-order" as="xs:string*" select="('language', 'statements', 'expressions', 'operators', 'built-in', 'web-platform', 'TypeScript')"/>
  <xsl:variable name="statuses" as="xs:string*" select="('implemented', 'partial', 'planned', 'excluded')"/>

  <xsl:function name="f:area-id" as="xs:string">
    <xsl:param name="area" as="xs:string"/>
    <xsl:sequence select="'reference-' || lower-case($area)"/>
  </xsl:function>

  <!-- The reference: an index of the areas, then a page for each, every
       feature with its status, what works and its tests. -->
  <xsl:function name="f:site-pages" as="element(s:page)*">
    <xsl:for-each select="distinct-values($features/@area)[not(. = $area-order)]">
      <xsl:message terminate="yes">tinyscript: the specification has the feature area "{.}", which render/site.xsl does not list</xsl:message>
    </xsl:for-each>
    <s:page id="reference" path="/reference/">
      <s:title>Reference</s:title>
      <s:description>Every JavaScript and TypeScript feature tinyscript compiles, by area, with how far each works.</s:description>
      <s:purpose kind="reference" for="script-author embedder" answers="script-author.coverage script-author.look-up embedder.subset"/>
      <s:reference>
        <s:headline>Reference</s:headline>
        <s:p>Every feature tinyscript compiles or plans to, named as MDN names it. A partial feature works as its notes say, and no further.</s:p>
        <s:table>
          <s:caption>Features by area and status, at tinyscript commit <s:link href="{$site/s:spec/@repository}/tree/{$commit}/tinyscript"><s:code>{substring($commit, 1, 8)}</s:code></s:link>.</s:caption>
          <s:head><s:cell>Area</s:cell><s:cell>Features</s:cell><xsl:for-each select="$statuses"><s:cell>{f:capitalized(.)}</s:cell></xsl:for-each></s:head>
          <xsl:for-each select="$area-order[. = $features/@area]">
            <xsl:variable name="area" select="."/>
            <s:row>
              <s:cell><s:link to="{f:area-id($area)}">{$areas($area)}</s:link></s:cell>
              <s:cell>{count($features[@area = $area])}</s:cell>
              <xsl:for-each select="$statuses"><s:cell>{count($features[@area = $area][@status = current()])}</s:cell></xsl:for-each>
            </s:row>
          </xsl:for-each>
        </s:table>
        <s:list>
          <xsl:for-each select="$statuses">
            <s:item><s:text><s:strong>{f:capitalized(.)}</s:strong>: {f:status-meaning(.)}</s:text></s:item>
          </xsl:for-each>
        </s:list>
      </s:reference>
    </s:page>
    <xsl:for-each select="$area-order[. = $features/@area]">
      <xsl:variable name="area" select="."/>
      <xsl:variable name="in" select="$features[@area = $area]"/>
      <s:page id="{f:area-id($area)}" path="/reference/{lower-case($area)}/">
        <s:title>{$areas($area)} · Reference</s:title>
        <s:description>Which {lower-case($areas($area))} tinyscript compiles, and how far each works.</s:description>
        <s:purpose kind="reference" for="script-author embedder" answers="script-author.coverage"/>
        <s:reference>
          <s:headline>{$areas($area)}</s:headline>
          <s:p>{count($in)} features: {string-join(for $s in $statuses[. = $in/@status] return count($in[@status = $s]) || ' ' || $s, ', ')}. Back to <s:link to="reference">all areas</s:link>.</s:p>
          <s:table>
            <s:caption>At tinyscript commit <s:link href="{$site/s:spec/@repository}/tree/{$commit}/tinyscript"><s:code>{substring($commit, 1, 8)}</s:code></s:link>; each test is a program that runs the feature.</s:caption>
            <s:head><s:cell>Feature</s:cell><s:cell>Status</s:cell><s:cell>What works</s:cell><s:cell>Test</s:cell></s:head>
            <xsl:for-each select="$in">
              <xsl:sort select="lower-case(@name)"/>
              <s:row>
                <s:cell>
                  <xsl:choose>
                    <xsl:when test="$area = ('built-in', 'web-platform')"><s:code>{@name}</s:code></xsl:when>
                    <xsl:otherwise>{translate(@name, '_', ' ')}</xsl:otherwise>
                  </xsl:choose>
                </s:cell>
                <s:cell>{@status}</s:cell>
                <s:cell>{normalize-space(.)}</s:cell>
                <s:cell><xsl:for-each select="@evidence"><s:link href="{f:spec-href(.)}"><s:code>{.}</s:code></s:link></xsl:for-each></s:cell>
              </s:row>
            </xsl:for-each>
          </s:table>
        </s:reference>
      </s:page>
    </xsl:for-each>
    <!-- /compare/: on each axis, who is ahead of whom; then when to
         choose each engine, linking its guide (compare-ID, written by hand
         from the same research). -->
    <xsl:variable name="axes" select="doc($research)/r:research/r:axes/r:axis"/>
    <s:page id="compare" path="/compare/">
      <s:title>Compare JavaScript engines · tinyscript</s:title>
      <s:description>tinyscript beside djs, Psychoscript, quickjs-wasi, V8 isolates, scriptc, Duktape and AssemblyScript: who is ahead on each axis, and when to choose which.</s:description>
      <s:purpose kind="reference" for="embedder agent-builder platform" answers="embedder.compare embedder.why-not-quickjs agent-builder.isolates platform.native"/>
      <s:reference>
        <s:headline>Compare engines</s:headline>
        <s:p>Each engine on the questions people ask when they run code they did not write. A cell names who is ahead on that question, by each project's own published facts, researched {format-date(xs:date(doc($research)/r:research/@date), '[D] [MNn] [Y]')}.</s:p>
        <s:table>
          <s:caption>Who is ahead of whom, axis by axis: "even" when both do it, "open" when no source settles it. Each guide gives the facts and their sources.</s:caption>
          <s:head><s:cell>Question</s:cell><xsl:for-each select="$compared"><s:cell><s:link to="compare-{@id}">{r:name}</s:link></s:cell></xsl:for-each></s:head>
          <xsl:for-each select="$axes">
            <xsl:variable name="axis" select="@id"/>
            <s:row>
              <s:cell>{r:question}</s:cell>
              <xsl:for-each select="$compared">
                <xsl:variable name="verdict" select="string(r:assessment[@axis = $axis]/@verdict)"/>
                <s:cell>{map{'competitor': string(r:name), 'tinyscript': 'tinyscript', 'even': 'even', 'unknown': 'open'}($verdict)}</s:cell>
              </xsl:for-each>
            </s:row>
          </xsl:for-each>
        </s:table>
        <s:list>
          <xsl:for-each select="$compared">
            <s:item><s:term>{r:name}</s:term><s:text>{normalize-space(r:use-when[@choose = 'competitor'][1])} <s:link to="compare-{@id}">Read the comparison</s:link>.</s:text></s:item>
          </xsl:for-each>
        </s:list>
      </s:reference>
    </s:page>
  </xsl:function>

  <xsl:function name="f:capitalized" as="xs:string">
    <xsl:param name="word" as="xs:string"/>
    <xsl:sequence select="upper-case(substring($word, 1, 1)) || substring($word, 2)"/>
  </xsl:function>

  <!-- What each status means (the specification's design, "Target"). -->
  <xsl:function name="f:status-meaning" as="xs:string">
    <xsl:param name="status" as="xs:string"/>
    <xsl:sequence select="map{
      'implemented': 'compiles and runs.',
      'partial': 'works as far as its notes say; the rest is open.',
      'planned': 'in scope, not done yet.',
      'excluded': 'outside the profile tinyscript compiles.'}($status)"/>
  </xsl:function>

  <!-- Cloudflare Web Analytics on every page, when site.xml names its token. -->
  <xsl:template match="s:page" mode="body-end">
    <xsl:for-each select="$site/s:analytics">
      <script defer="" src="https://static.cloudflareinsights.com/beacon.min.js" data-cf-beacon="{{&quot;token&quot;: &quot;{@token}&quot;}}"></script>
    </xsl:for-each>
  </xsl:template>

</xsl:stylesheet>
