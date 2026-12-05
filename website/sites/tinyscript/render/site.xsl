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
                xmlns:ps="https://tinyscript.tinyactors.dev/ns/psychoscript-support"
                exclude-result-prefixes="xs s f r ps"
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
  <!-- Psychoscript's extracted language and library support map
       (research/psychoscript-support.xml, valid against
       schema/psychoscript-support.xsd): /compare/psychoscript/support/ is
       made from it. -->
  <xsl:param name="psychoscript-support" as="xs:string" required="yes"/>
  <xsl:variable name="ps" select="doc($psychoscript-support)/ps:psychoscript-support"/>
  <xsl:function name="f:ps-href" as="xs:string">
    <xsl:param name="path" as="xs:string"/>
    <xsl:sequence select="$ps/@repository || '/blob/' || $ps/@commit || '/' || $path"/>
  </xsl:function>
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
    <!-- /compare/psychoscript/support/: Psychoscript's exact syntax,
         globals, built-in members, Rust-only typed arrays, test262
         exclusions and open checklist items beside tinyscript's spec. -->
    <xsl:variable name="ps-all-globals" select="($ps/ps:globals/ps:global, $ps/ps:rust-extra-globals/ps:global)"/>
    <xsl:variable name="ps-builtin-names" select="$ps/ps:builtins/ps:builtin/@name"/>
    <xsl:variable name="ps-standalone-globals" select="$ps/ps:globals/ps:global[not(. = $ps-builtin-names) and not(. = $ps/ps:error-types/ps:error)]"/>
    <xsl:variable name="ts-only-globals" select="$features[@area = ('built-in', 'web-platform') and not(@name = $ps-all-globals) and not(@name = $ps/ps:intrinsics/ps:intrinsic)]"/>
    <s:page id="compare-psychoscript-support" path="/compare/psychoscript/support/">
      <s:title>Psychoscript language and library map · Compare</s:title>
      <s:description>Every syntax node, global, built-in member, Rust-only typed array, test262 exclusion and open checklist item in Psychoscript v{$ps/@version}, beside tinyscript's specification.</s:description>
      <s:purpose kind="reference" for="embedder agent-builder script-author" answers="embedder.compare script-author.coverage"/>
      <s:hero>
        <s:headline>Psychoscript language and library map</s:headline>
        <s:lede>Every syntax node, global, built-in member and exclusion in Psychoscript v{$ps/@version} ({substring($ps/@commit, 1, 8)}), beside tinyscript's current status. Skip psychoscript.com's satirical matrix, which lags behind the repository.</s:lede>
        <s:actions>
          <s:action to="compare-psychoscript">Back to the comparison</s:action>
          <s:action href="{f:ps-href('interpreter-support.md')}">Psychoscript's checklist</s:action>
        </s:actions>
      </s:hero>
      <s:section id="builtins">
        <s:heading>Built-ins beside tinyscript</s:heading>
        <s:p>Psychoscript exposes {count($ps/ps:globals/ps:global)} globals in TypeScript and {count($ps/ps:rust-extra-globals/ps:global)} more typed arrays in Rust. Across {count($ps/ps:builtins/ps:builtin)} built-ins and intrinsic prototypes, it defines {count($ps/ps:builtins/ps:builtin/ps:constants/ps:item)} constants, {count($ps/ps:builtins/ps:builtin/ps:statics/ps:item)} statics, {count($ps/ps:builtins/ps:builtin/ps:accessors/ps:item)} accessors and {count($ps/ps:builtins/ps:builtin/ps:prototype/ps:item)} prototype methods.</s:p>
        <s:table>
          <s:caption>Psychoscript v{$ps/@version} (<s:link href="{$ps/@repository}/tree/{$ps/@commit}"><s:code>{substring($ps/@commit, 1, 8)}</s:code></s:link>) built-in APIs beside tinyscript commit <s:link href="{$site/s:spec/@repository}/tree/{$commit}/tinyscript"><s:code>{substring($commit, 1, 8)}</s:code></s:link>. {count($ps/ps:prelude-installed/ps:fn)} methods come from <s:link href="{f:ps-href('src/prelude/source.ts')}"><s:code>src/prelude/source.ts</s:code></s:link>.</s:caption>
          <s:head><s:cell>Built-in</s:cell><s:cell>tinyscript</s:cell><s:cell>Constants and statics</s:cell><s:cell>Accessors and prototype</s:cell></s:head>
          <xsl:for-each select="$ps/ps:builtins/ps:builtin">
            <xsl:variable name="bname" select="string(@name)"/>
            <xsl:variable name="ts-feature" select="$features[@area = ('built-in', 'web-platform') and @name = $bname][1]"/>
            <xsl:variable name="cs" select="(ps:constants/ps:item, ps:statics/ps:item)"/>
            <xsl:variable name="ap" select="(ps:accessors/ps:item, ps:prototype/ps:item)"/>
            <s:row>
              <s:cell><s:link href="{f:ps-href(@source)}"><s:code>{$bname}</s:code></s:link></s:cell>
              <s:cell>
                <xsl:choose>
                  <xsl:when test="exists($ts-feature)"><s:link to="{f:area-id(string($ts-feature/@area))}">{string($ts-feature/@status)}</s:link></xsl:when>
                  <xsl:otherwise>not in spec</xsl:otherwise>
                </xsl:choose>
              </s:cell>
              <s:cell>{if (exists($cs)) then string-join($cs, ', ') else '—'}</s:cell>
              <s:cell>{if (exists($ap)) then string-join($ap, ', ') else '—'}</s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
        <s:list>
          <s:item><s:term>Standalone globals ({count($ps-standalone-globals)})</s:term><s:text><s:code>{string-join($ps-standalone-globals, ', ')}</s:code> (from <s:link href="{f:ps-href('src/runtime/globals.ts')}"><s:code>src/runtime/globals.ts</s:code></s:link>; <s:code>Buffer</s:code> is exposed only when the host provides it).</s:text></s:item>
          <s:item><s:term>Error types ({count($ps/ps:error-types/ps:error)})</s:term><s:text><s:code>{string-join($ps/ps:error-types/ps:error, ', ')}</s:code> (from <s:link href="{f:ps-href('src/runtime/intrinsics.ts')}"><s:code>src/runtime/intrinsics.ts</s:code></s:link>).</s:text></s:item>
          <s:item><s:term>Rust-only typed arrays ({count($ps/ps:rust-extra-globals/ps:global)})</s:term><s:text><s:code>{string-join($ps/ps:rust-extra-globals/ps:global, ', ')}</s:code> (from <s:link href="{f:ps-href('rust/crates/psychoscript/src/host.rs')}"><s:code>rust/crates/psychoscript/src/host.rs</s:code></s:link>; absent in the TypeScript VM).</s:text></s:item>
          <s:item><s:term>In tinyscript's spec, absent in Psychoscript ({count($ts-only-globals)})</s:term><s:text><s:code>{string-join(sort($ts-only-globals/@name ! string(.)), ', ')}</s:code>. See <s:link to="reference-built-in">Built-in objects</s:link> and <s:link to="reference-web-platform">Web platform APIs</s:link> for tinyscript's current status on each.</s:text></s:item>
        </s:list>
      </s:section>
      <s:section id="syntax">
        <s:heading>Syntax Psychoscript compiles</s:heading>
        <s:p>Psychoscript compiles {count($ps/ps:syntax/ps:statements/ps:node)} statement nodes, {count($ps/ps:syntax/ps:expressions/ps:node)} expression nodes and {count($ps/ps:syntax/ps:patterns/ps:node)} pattern nodes in <s:link href="{f:ps-href('src/compiler/compile.ts')}"><s:code>src/compiler/compile.ts</s:code></s:link>. It rejects <s:code>with</s:code>, <s:code>debugger</s:code>, <s:code>export</s:code>, <s:code>new.target</s:code>, <s:code>import.meta</s:code>, private members (<s:code>#x</s:code>), static blocks, decorators and TypeScript syntax.</s:p>
        <s:table>
          <s:caption>ESTree node dispatch tables in <s:link href="{f:ps-href('src/compiler/compile.ts')}"><s:code>src/compiler/compile.ts</s:code></s:link>.</s:caption>
          <s:head><s:cell>Category</s:cell><s:cell>Count</s:cell><s:cell>AST nodes</s:cell></s:head>
          <s:row><s:cell>Statements</s:cell><s:cell>{count($ps/ps:syntax/ps:statements/ps:node)}</s:cell><s:cell>{string-join($ps/ps:syntax/ps:statements/ps:node, ', ')}</s:cell></s:row>
          <s:row><s:cell>Expressions</s:cell><s:cell>{count($ps/ps:syntax/ps:expressions/ps:node)}</s:cell><s:cell>{string-join($ps/ps:syntax/ps:expressions/ps:node, ', ')}</s:cell></s:row>
          <s:row><s:cell>Patterns</s:cell><s:cell>{count($ps/ps:syntax/ps:patterns/ps:node)}</s:cell><s:cell>{string-join($ps/ps:syntax/ps:patterns/ps:node, ', ')}</s:cell></s:row>
        </s:table>
      </s:section>
      <s:section id="exclusions">
        <s:heading>Test262 exclusions and boundaries</s:heading>
        <s:p>Psychoscript filters test262 (revision <s:code>{substring($ps/ps:test262/@revision, 1, 8)}</s:code>) with <s:link href="{f:ps-href('test/test262/manifest.json')}"><s:code>manifest.json</s:code></s:link> and skips {$ps/ps:test262/@skipped-files} files in <s:link href="{f:ps-href('test/test262/skipped.txt')}"><s:code>skipped.txt</s:code></s:link>. It excludes {count($ps/ps:test262/ps:excluded-flags/ps:flag)} flags, {count($ps/ps:test262/ps:excluded-boundaries/ps:boundary)} regex boundaries and {count($ps/ps:test262/ps:excluded-features/ps:feature)} feature flags.</s:p>
        <s:table>
          <s:caption>Regex boundaries excluded in <s:link href="{f:ps-href('test/test262/manifest.json')}"><s:code>test/test262/manifest.json</s:code></s:link>.</s:caption>
          <s:head><s:cell>Boundary</s:cell><s:cell>Pattern</s:cell></s:head>
          <xsl:for-each select="$ps/ps:test262/ps:excluded-boundaries/ps:boundary">
            <s:row><s:cell>{@name}</s:cell><s:cell>{.}</s:cell></s:row>
          </xsl:for-each>
        </s:table>
        <s:list>
          <s:item><s:term>Excluded flags ({count($ps/ps:test262/ps:excluded-flags/ps:flag)})</s:term><s:text><s:code>{string-join($ps/ps:test262/ps:excluded-flags/ps:flag, ', ')}</s:code>.</s:text></s:item>
          <s:item><s:term>Excluded test262 features ({count($ps/ps:test262/ps:excluded-features/ps:feature)})</s:term><s:text><s:code>{string-join($ps/ps:test262/ps:excluded-features/ps:feature, ', ')}</s:code>.</s:text></s:item>
        </s:list>
      </s:section>
      <s:section id="gaps">
        <s:heading>Open items in Psychoscript's checklist</s:heading>
        <s:p>Psychoscript's <s:link href="{f:ps-href('interpreter-support.md')}"><s:code>interpreter-support.md</s:code></s:link> tracks {$ps/ps:checklist/@total-checked} supported items and {$ps/ps:checklist/@total-unchecked} open gaps across {count($ps/ps:checklist/ps:section)} sections.</s:p>
        <s:list>
          <xsl:for-each select="$ps/ps:checklist/ps:section[ps:gap]">
            <s:item>
              <s:term>{@title} ({@checked} done, {@unchecked} open)</s:term>
              <s:text>{string-join(ps:gap, ' ')}</s:text>
            </s:item>
          </xsl:for-each>
        </s:list>
        <s:actions>
          <s:action to="compare-psychoscript">Back to the comparison</s:action>
          <s:action href="{f:ps-href('interpreter-support.md')}">Read interpreter-support.md</s:action>
        </s:actions>
      </s:section>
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
