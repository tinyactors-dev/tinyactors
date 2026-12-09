<?xml version="1.0" encoding="UTF-8"?>
<!--
  tinyscript.tinyactors.dev's own templates over the site kit's stylesheet
  (website/kit/render/site.xsl, which says what it writes): the reference,
  made from tinyscript's specification at the commit site.xml's <spec>
  pins, and the analytics beacon. Run as the kit's, with the
  specification (mise/site.rb reads it from git):

    sxml transform -\-result-directory=build/site -\-param=spec=file:///.../tinyscript.xml render/site.xsl content/site.xml
-->
<xsl:stylesheet xmlns:xsl="http://www.w3.org/1999/XSL/Transform" xmlns:xs="http://www.w3.org/2001/XMLSchema" xmlns:s="https://www.tinyactors.dev/ns/site" xmlns:f="https://www.tinyactors.dev/ns/site/functions" xmlns:r="https://www.tinyactors.dev/ns/research" xmlns:ps="https://tinyscript.tinyactors.dev/ns/psychoscript-support" xmlns:p="https://www.tinyactors.dev/ns/tinyscript/host-protocol" xmlns:c="https://tinyscript.tinyactors.dev/ns/compatibility" version="4.0" exclude-result-prefixes="xs s f r ps p c" expand-text="yes">
  <xsl:import href="../../../kit/render/site.xsl"/>
  <xsl:variable name="docs-preview-base" as="xs:string" select="'/preview/docs'"/>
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
  <!-- The standalone host protocol specifications (tinyscript/spec/host-protocol*.xml,
       valid against tinyscript/spec/host-protocol.xsd): /docs/protocol/ is made from them. -->
  <xsl:param name="protocol" as="xs:string" required="yes"/>
  <xsl:param name="protocol-v2" as="xs:string" required="yes"/>
  <xsl:param name="compatibility" as="xs:string" required="yes"/>
  <xsl:variable name="compat" select="doc($compatibility)/c:compatibility"/>
  <xsl:variable name="proto" select="doc($protocol)/p:host-protocol"/>
  <xsl:variable name="proto-v2" select="doc($protocol-v2)/p:host-protocol"/>
  <!-- A file of tinyscript at the pinned commit. -->
  <xsl:function name="f:spec-href" as="xs:string">
    <xsl:param name="path" as="xs:string"/>
    <xsl:sequence select="$site/s:spec/@repository || '/blob/' || $commit || '/tinyscript/' || $path"/>
  </xsl:function>
  <!-- The feature areas, in the order the reference lists them, each with
       the name its page has. An area the specification has and this list
       does not stops the build. -->
  <xsl:variable xmlns:map="http://www.w3.org/2005/xpath-functions/map" name="areas" as="map(xs:string, xs:string)" select="map:merge((       map:entry('language', 'Language'),       map:entry('statements', 'Statements and declarations'),       map:entry('expressions', 'Expressions'),       map:entry('operators', 'Operators'),       map:entry('built-in', 'Built-in objects'),       map:entry('web-platform', 'Web platform APIs'),       map:entry('TypeScript', 'TypeScript')), map{'duplicates': 'reject'})"/>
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
          <s:head>
            <s:cell>Area</s:cell>
            <s:cell>Features</s:cell>
            <xsl:for-each select="$statuses">
              <s:cell>{f:capitalized(.)}</s:cell>
            </xsl:for-each>
          </s:head>
          <xsl:for-each select="$area-order[. = $features/@area]">
            <xsl:variable name="area" select="."/>
            <s:row>
              <s:cell>
                <s:link to="{f:area-id($area)}">{$areas($area)}</s:link>
              </s:cell>
              <s:cell>{count($features[@area = $area])}</s:cell>
              <xsl:for-each select="$statuses">
                <s:cell>{count($features[@area = $area][@status = current()])}</s:cell>
              </xsl:for-each>
            </s:row>
          </xsl:for-each>
        </s:table>
        <s:list>
          <xsl:for-each select="$statuses">
            <s:item>
              <s:text><s:strong>{f:capitalized(.)}</s:strong>: {f:status-meaning(.)}</s:text>
            </s:item>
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
            <s:head>
              <s:cell>Feature</s:cell>
              <s:cell>Status</s:cell>
              <s:cell>What works</s:cell>
              <s:cell>Test</s:cell>
            </s:head>
            <xsl:for-each select="$in">
              <xsl:sort select="lower-case(@name)"/>
              <s:row>
                <s:cell>
                  <xsl:choose>
                    <xsl:when test="$area = ('built-in', 'web-platform')">
                      <s:code>{@name}</s:code>
                    </xsl:when>
                    <xsl:otherwise>{translate(@name, '_', ' ')}</xsl:otherwise>
                  </xsl:choose>
                </s:cell>
                <s:cell>{@status}</s:cell>
                <s:cell>{normalize-space(.)}</s:cell>
                <s:cell>
                  <xsl:for-each select="@evidence">
                    <s:link href="{f:spec-href(.)}">
                      <s:code>{.}</s:code>
                    </s:link>
                  </xsl:for-each>
                </s:cell>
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
          <s:head>
            <s:cell>Question</s:cell>
            <xsl:for-each select="$compared">
              <s:cell>
                <s:link to="compare-{@id}">{r:name}</s:link>
              </s:cell>
            </xsl:for-each>
          </s:head>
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
            <s:item>
              <s:term>{r:name}</s:term>
              <s:text>{normalize-space(r:use-when[@choose = 'competitor'][1])} <s:link to="compare-{@id}">Read the comparison</s:link>.</s:text>
            </s:item>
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
          <s:head>
            <s:cell>Built-in</s:cell>
            <s:cell>tinyscript</s:cell>
            <s:cell>Constants and statics</s:cell>
            <s:cell>Accessors and prototype</s:cell>
          </s:head>
          <xsl:for-each select="$ps/ps:builtins/ps:builtin">
            <xsl:variable name="bname" select="string(@name)"/>
            <xsl:variable name="ts-feature" select="$features[@area = ('built-in', 'web-platform') and @name = $bname][1]"/>
            <xsl:variable name="cs" select="(ps:constants/ps:item, ps:statics/ps:item)"/>
            <xsl:variable name="ap" select="(ps:accessors/ps:item, ps:prototype/ps:item)"/>
            <s:row>
              <s:cell>
                <s:link href="{f:ps-href(@source)}">
                  <s:code>{$bname}</s:code>
                </s:link>
              </s:cell>
              <s:cell>
                <xsl:choose>
                  <xsl:when test="exists($ts-feature)">
                    <s:link to="{f:area-id(string($ts-feature/@area))}">{string($ts-feature/@status)}</s:link>
                  </xsl:when>
                  <xsl:otherwise>not in spec</xsl:otherwise>
                </xsl:choose>
              </s:cell>
              <s:cell>{if (exists($cs)) then string-join($cs, ', ') else '—'}</s:cell>
              <s:cell>{if (exists($ap)) then string-join($ap, ', ') else '—'}</s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
        <s:list>
          <s:item>
            <s:term>Standalone globals ({count($ps-standalone-globals)})</s:term>
            <s:text><s:code>{string-join($ps-standalone-globals, ', ')}</s:code> (from <s:link href="{f:ps-href('src/runtime/globals.ts')}"><s:code>src/runtime/globals.ts</s:code></s:link>; <s:code>Buffer</s:code> is exposed only when the host provides it).</s:text>
          </s:item>
          <s:item>
            <s:term>Error types ({count($ps/ps:error-types/ps:error)})</s:term>
            <s:text><s:code>{string-join($ps/ps:error-types/ps:error, ', ')}</s:code> (from <s:link href="{f:ps-href('src/runtime/intrinsics.ts')}"><s:code>src/runtime/intrinsics.ts</s:code></s:link>).</s:text>
          </s:item>
          <s:item>
            <s:term>Rust-only typed arrays ({count($ps/ps:rust-extra-globals/ps:global)})</s:term>
            <s:text><s:code>{string-join($ps/ps:rust-extra-globals/ps:global, ', ')}</s:code> (from <s:link href="{f:ps-href('rust/crates/psychoscript/src/host.rs')}"><s:code>rust/crates/psychoscript/src/host.rs</s:code></s:link>; absent in the TypeScript VM).</s:text>
          </s:item>
          <s:item>
            <s:term>In tinyscript's spec, absent in Psychoscript ({count($ts-only-globals)})</s:term>
            <s:text><s:code>{string-join(sort($ts-only-globals/@name ! string(.)), ', ')}</s:code>. See <s:link to="reference-built-in">Built-in objects</s:link> and <s:link to="reference-web-platform">Web platform APIs</s:link> for tinyscript's current status on each.</s:text>
          </s:item>
        </s:list>
      </s:section>
      <s:section id="syntax">
        <s:heading>Syntax Psychoscript compiles</s:heading>
        <s:p>Psychoscript compiles {count($ps/ps:syntax/ps:statements/ps:node)} statement nodes, {count($ps/ps:syntax/ps:expressions/ps:node)} expression nodes and {count($ps/ps:syntax/ps:patterns/ps:node)} pattern nodes in <s:link href="{f:ps-href('src/compiler/compile.ts')}"><s:code>src/compiler/compile.ts</s:code></s:link>. It rejects <s:code>with</s:code>, <s:code>debugger</s:code>, <s:code>export</s:code>, <s:code>new.target</s:code>, <s:code>import.meta</s:code>, private members (<s:code>#x</s:code>), static blocks, decorators and TypeScript syntax.</s:p>
        <s:table>
          <s:caption>ESTree node dispatch tables in <s:link href="{f:ps-href('src/compiler/compile.ts')}"><s:code>src/compiler/compile.ts</s:code></s:link>.</s:caption>
          <s:head>
            <s:cell>Category</s:cell>
            <s:cell>Count</s:cell>
            <s:cell>AST nodes</s:cell>
          </s:head>
          <s:row>
            <s:cell>Statements</s:cell>
            <s:cell>{count($ps/ps:syntax/ps:statements/ps:node)}</s:cell>
            <s:cell>{string-join($ps/ps:syntax/ps:statements/ps:node, ', ')}</s:cell>
          </s:row>
          <s:row>
            <s:cell>Expressions</s:cell>
            <s:cell>{count($ps/ps:syntax/ps:expressions/ps:node)}</s:cell>
            <s:cell>{string-join($ps/ps:syntax/ps:expressions/ps:node, ', ')}</s:cell>
          </s:row>
          <s:row>
            <s:cell>Patterns</s:cell>
            <s:cell>{count($ps/ps:syntax/ps:patterns/ps:node)}</s:cell>
            <s:cell>{string-join($ps/ps:syntax/ps:patterns/ps:node, ', ')}</s:cell>
          </s:row>
        </s:table>
      </s:section>
      <s:section id="exclusions">
        <s:heading>Test262 exclusions and boundaries</s:heading>
        <s:p>Psychoscript filters test262 (revision <s:code>{substring($ps/ps:test262/@revision, 1, 8)}</s:code>) with <s:link href="{f:ps-href('test/test262/manifest.json')}"><s:code>manifest.json</s:code></s:link> and skips {$ps/ps:test262/@skipped-files} files in <s:link href="{f:ps-href('test/test262/skipped.txt')}"><s:code>skipped.txt</s:code></s:link>. It excludes {count($ps/ps:test262/ps:excluded-flags/ps:flag)} flags, {count($ps/ps:test262/ps:excluded-boundaries/ps:boundary)} regex boundaries and {count($ps/ps:test262/ps:excluded-features/ps:feature)} feature flags.</s:p>
        <s:table>
          <s:caption>Regex boundaries excluded in <s:link href="{f:ps-href('test/test262/manifest.json')}"><s:code>test/test262/manifest.json</s:code></s:link>.</s:caption>
          <s:head>
            <s:cell>Boundary</s:cell>
            <s:cell>Pattern</s:cell>
          </s:head>
          <xsl:for-each select="$ps/ps:test262/ps:excluded-boundaries/ps:boundary">
            <s:row>
              <s:cell>{@name}</s:cell>
              <s:cell>{.}</s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
        <s:list>
          <s:item>
            <s:term>Excluded flags ({count($ps/ps:test262/ps:excluded-flags/ps:flag)})</s:term>
            <s:text><s:code>{string-join($ps/ps:test262/ps:excluded-flags/ps:flag, ', ')}</s:code>.</s:text>
          </s:item>
          <s:item>
            <s:term>Excluded test262 features ({count($ps/ps:test262/ps:excluded-features/ps:feature)})</s:term>
            <s:text><s:code>{string-join($ps/ps:test262/ps:excluded-features/ps:feature, ', ')}</s:code>.</s:text>
          </s:item>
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
    <!-- /docs/protocol/: generated directly from tinyscript/spec/host-protocol.xml
         so independent engine and host implementers can implement either side and
         run the conformance harness against the exact same normative data. -->
    <s:page id="docs-protocol" path="/docs/protocol/">
      <s:title>Host protocol · tinyscript</s:title>
      <s:description>Normative specification of tinyscript's CBOR host protocol (version {$proto/@version}): wire framing, data model, built-in methods, caller-owned buffers, state machine and conformance harnesses for both sides.</s:description>
      <s:purpose kind="reference" for="embedder agent-builder platform" answers="embedder.embed embedder.no-io embedder.bounds embedder.snapshot agent-builder.sandbox"/>
      <s:hero>
        <s:headline>Host protocol v{$proto/@version}</s:headline>
        <s:lede>{normalize-space($proto/p:overview/p:summary)}</s:lede>
        <s:actions>
          <s:action to="docs-protocol" section="buffers">Read buffer rules</s:action>
          <s:action to="docs-protocol" section="conformance">Run conformance tests</s:action>
        </s:actions>
      </s:hero>
      <s:section id="frames">
        <s:heading>Request and reply frames</s:heading>
        <s:p>{normalize-space($proto/p:frames/p:summary)}</s:p>
        <s:table>
          <s:caption>Protocol version {$proto/@version} frames ({$proto/@encoding}).</s:caption>
          <s:head>
            <s:cell>Frame</s:cell>
            <s:cell>Direction</s:cell>
            <s:cell>Syntax</s:cell>
            <s:cell>Meaning</s:cell>
          </s:head>
          <xsl:for-each select="$proto/p:frames/p:frame">
            <s:row>
              <s:cell>{p:name}</s:cell>
              <s:cell>{@direction}</s:cell>
              <s:cell>
                <s:code>{p:syntax}</s:code>
              </s:cell>
              <s:cell>{normalize-space(p:description)}</s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
        <s:p>{normalize-space($proto/p:frames/p:error-mapping/p:summary)} Built-in classes: {string-join($proto/p:frames/p:error-mapping/p:class, ', ')}.</s:p>
        <s:list>
          <xsl:for-each select="$proto/p:frames/p:error-mapping/p:rule">
            <s:item>
              <s:text>{normalize-space(.)}</s:text>
            </s:item>
          </xsl:for-each>
        </s:list>
      </s:section>
      <s:section id="wire">
        <s:heading>CBOR wire profile and values</s:heading>
        <s:p>{normalize-space($proto/p:wire/p:summary)}</s:p>
        <s:list>
          <xsl:for-each select="$proto/p:wire/p:rule">
            <s:item>
              <s:term>{@name}</s:term>
              <s:text>{normalize-space(.)}</s:text>
            </s:item>
          </xsl:for-each>
        </s:list>
        <s:table>
          <s:caption>JavaScript-to-CBOR value encoding and decoding rules.</s:caption>
          <s:head>
            <s:cell>Value</s:cell>
            <s:cell>CBOR</s:cell>
            <s:cell>Encode</s:cell>
            <s:cell>Decode</s:cell>
          </s:head>
          <xsl:for-each select="$proto/p:wire/p:types/p:type">
            <s:row>
              <s:cell>{p:name}</s:cell>
              <s:cell>{p:cbor}</s:cell>
              <s:cell>{normalize-space(p:encode)}</s:cell>
              <s:cell>{normalize-space(p:decode)}</s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
        <s:table>
          <s:caption>Inputs rejected by both sides.</s:caption>
          <s:head>
            <s:cell>Rejected input</s:cell>
            <s:cell>Status</s:cell>
            <s:cell>Behaviour</s:cell>
          </s:head>
          <xsl:for-each select="$proto/p:wire/p:rejected/p:item">
            <s:row>
              <s:cell>{@case}</s:cell>
              <s:cell>
                <s:code>{@status}</s:code>
              </s:cell>
              <s:cell>{normalize-space(.)}</s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
      </s:section>
      <s:section id="methods">
        <s:heading>Built-in and custom service methods</s:heading>
        <s:p>{normalize-space($proto/p:methods/p:summary)}</s:p>
        <s:table>
          <s:caption>Service methods, reply constraints and buffer placement.</s:caption>
          <s:head>
            <s:cell>Method</s:cell>
            <s:cell>Arguments</s:cell>
            <s:cell>Result</s:cell>
            <s:cell>Constraints and buffers</s:cell>
          </s:head>
          <xsl:for-each select="$proto/p:methods/p:method">
            <s:row>
              <s:cell>
                <s:code>{@name}</s:code>
              </s:cell>
              <s:cell>
                <s:code>{p:arguments}</s:code>
              </s:cell>
              <s:cell>{p:result}</s:cell>
              <s:cell>{normalize-space(p:constraints)} {normalize-space(p:buffers)}</s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
      </s:section>
      <s:section id="globals">
        <s:heading>Session slots and globals exchange</s:heading>
        <s:p>{normalize-space($proto/p:globals-exchange/p:summary)}</s:p>
        <s:table>
          <s:caption>CBOR map keys for ta_tinyscript_read_globals and ta_tinyscript_write_globals.</s:caption>
          <s:head>
            <s:cell>Key</s:cell>
            <s:cell>Shape</s:cell>
            <s:cell>Meaning</s:cell>
          </s:head>
          <xsl:for-each select="$proto/p:globals-exchange/p:entry">
            <s:row>
              <s:cell>
                <s:code>"{@key}"</s:code>
              </s:cell>
              <s:cell>
                <s:code>{@shape}</s:code>
              </s:cell>
              <s:cell>{normalize-space(.)}</s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
        <s:list>
          <xsl:for-each select="$proto/p:globals-exchange/p:rule">
            <s:item>
              <s:text>{normalize-space(.)}</s:text>
            </s:item>
          </xsl:for-each>
        </s:list>
      </s:section>
      <s:section id="buffers">
        <s:heading>Buffer ownership, lifetimes and sizing</s:heading>
        <s:p>{normalize-space($proto/p:buffers/p:summary)}</s:p>
        <s:table>
          <s:caption>Every buffer across compile, prepare, execution, realms and host messages.</s:caption>
          <s:head>
            <s:cell>Buffer</s:cell>
            <s:cell>Sharing</s:cell>
            <s:cell>Owner and lifetime</s:cell>
            <s:cell>Sizing and on LIMIT</s:cell>
          </s:head>
          <xsl:for-each select="$proto/p:buffers/p:buffer">
            <s:row>
              <s:cell>{p:name}</s:cell>
              <s:cell>
                <s:code>{@sharing}</s:code>
              </s:cell>
              <s:cell>{normalize-space(p:owner)} {normalize-space(p:lifetime)} {normalize-space(p:disjoint-from)}</s:cell>
              <s:cell>{normalize-space(p:sizing)} {normalize-space(p:on-limit)}</s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
        <s:list>
          <xsl:for-each select="$proto/p:buffers/p:invariant">
            <s:item>
              <s:term>{@name}</s:term>
              <s:text>{normalize-space(.)}</s:text>
            </s:item>
          </xsl:for-each>
        </s:list>
      </s:section>
      <s:section id="states">
        <s:heading>Invocation states and transitions</s:heading>
        <s:p>{normalize-space($proto/p:states/p:summary)}</s:p>
        <s:table>
          <s:caption>All status codes returned by the engine API.</s:caption>
          <s:head>
            <s:cell>Status</s:cell>
            <s:cell>Kind</s:cell>
            <s:cell>Meaning</s:cell>
            <s:cell>Host action</s:cell>
          </s:head>
          <xsl:for-each select="$proto/p:states/p:status">
            <s:row>
              <s:cell>
                <s:code>{@name}</s:code>
              </s:cell>
              <s:cell>{@kind}</s:cell>
              <s:cell>{normalize-space(p:meaning)}</s:cell>
              <s:cell>{normalize-space(p:host-action)}</s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
        <s:table>
          <s:caption>State transitions and non-mutation guarantees.</s:caption>
          <s:head>
            <s:cell>From</s:cell>
            <s:cell>Call</s:cell>
            <s:cell>To</s:cell>
            <s:cell>Rule</s:cell>
          </s:head>
          <xsl:for-each select="$proto/p:states/p:transitions/p:transition">
            <s:row>
              <s:cell>
                <s:code>{@from}</s:code>
              </s:cell>
              <s:cell>{@call}</s:cell>
              <s:cell>
                <s:code>{@to}</s:code>
              </s:cell>
              <s:cell>{normalize-space(.)}</s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
      </s:section>
      <s:section id="conformance">
        <s:heading>Independent conformance harnesses</s:heading>
        <s:p>{normalize-space($proto/p:vectors/p:summary)}</s:p>
        <s:p>The specification currently ships {count($proto/p:vectors/p:engine/p:vector)} engine vectors, {count($proto/p:vectors/p:buffer-checks/p:check)} buffer-contract checks and {count($proto/p:vectors/p:host/p:vector)} host vectors.</s:p>
        <s:code language="shell">cd tinyscript
mise run protocol

# Test your own host adapter against the normative host vectors
node protocol/harness.mjs --side=host \
  --vectors=build/host-protocol-vectors.json -- &lt;your-host-adapter&gt;

# Test your own engine adapter against the normative engine vectors
node protocol/harness.mjs --side=engine \
  --vectors=build/host-protocol-vectors.json -- &lt;your-engine-adapter&gt;</s:code>
        <s:table>
          <s:caption>Engine-side conformance vectors in tinyscript/spec/host-protocol.xml.</s:caption>
          <s:head>
            <s:cell>Vector</s:cell>
            <s:cell>Category</s:cell>
            <s:cell>Checks</s:cell>
            <s:cell>Outcome</s:cell>
          </s:head>
          <xsl:for-each select="$proto/p:vectors/p:engine/p:vector">
            <s:row>
              <s:cell>
                <s:code>{@id}</s:code>
              </s:cell>
              <s:cell>{@category}</s:cell>
              <s:cell>{normalize-space(p:description)}</s:cell>
              <s:cell>
                <s:code>{p:expect-outcome/@status}</s:code>
              </s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
        <s:table>
          <s:caption>Host-side conformance vectors in tinyscript/spec/host-protocol.xml.</s:caption>
          <s:head>
            <s:cell>Vector</s:cell>
            <s:cell>Category</s:cell>
            <s:cell>Accept</s:cell>
            <s:cell>Checks</s:cell>
          </s:head>
          <xsl:for-each select="$proto/p:vectors/p:host/p:vector">
            <s:row>
              <s:cell>
                <s:code>{@id}</s:code>
              </s:cell>
              <s:cell>{@category}</s:cell>
              <s:cell>{if (p:expect/@accept = 'true') then 'accept' else 'reject'}</s:cell>
              <s:cell>{normalize-space(p:description)}</s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
        <s:actions>
          <s:action href="https://github.com/tinyactors-dev/tinyactors/blob/main/tinyscript/spec/host-protocol.xml">Read v1 XML spec</s:action>
          <s:action href="https://github.com/tinyactors-dev/tinyactors/blob/main/tinyscript/protocol/README.md">Read harness guide</s:action>
          <s:action to="docs-embedding">Read embedding guide</s:action>
        </s:actions>
      </s:section>
      <s:section id="evolution">
        <s:heading>Current host protocol (version 2)</s:heading>
        <s:p>{normalize-space($proto-v2/p:overview/p:summary)}</s:p>
        <xsl:for-each select="$proto-v2/p:overview/p:p">
          <s:p>{normalize-space(.)}</s:p>
        </xsl:for-each>
        <xsl:if test="$proto-v2/p:frames/p:versioning">
          <s:p>{normalize-space($proto-v2/p:frames/p:versioning)}</s:p>
        </xsl:if>
        <s:table>
          <s:caption>Target positional CBOR frames in tinyscript/spec/host-protocol-v2.xml (slot 0 is a pure frame-kind tag 0..4; reversioned to v1 on landing packet p2-host-protocol).</s:caption>
          <s:head>
            <s:cell>Frame</s:cell>
            <s:cell>Direction</s:cell>
            <s:cell>Syntax</s:cell>
            <s:cell>Meaning</s:cell>
          </s:head>
          <xsl:for-each select="$proto-v2/p:frames/p:frame">
            <s:row>
              <s:cell>{p:name}</s:cell>
              <s:cell>{@direction}</s:cell>
              <s:cell>
                <s:code>{p:syntax}</s:code>
              </s:cell>
              <s:cell>{normalize-space(p:description)}</s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
        <s:table>
          <s:caption>Target method modes in tinyscript/spec/host-protocol-v2.xml ({count($proto-v2/p:vectors/p:engine/p:vector)} engine vectors, {count($proto-v2/p:vectors/p:host/p:vector)} host vectors, {count($proto-v2/p:vectors/p:buffer-checks/p:check)} buffer checks).</s:caption>
          <s:head>
            <s:cell>Method</s:cell>
            <s:cell>Mode</s:cell>
            <s:cell>Arguments</s:cell>
            <s:cell>Result</s:cell>
          </s:head>
          <xsl:for-each select="$proto-v2/p:methods/p:method">
            <s:row>
              <s:cell>
                <s:code>{@name}</s:code>
              </s:cell>
              <s:cell>
                <s:code>{@mode}</s:code>
              </s:cell>
              <s:cell>
                <s:code>{p:arguments}</s:code>
              </s:cell>
              <s:cell>{p:result}</s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
        <s:actions>
          <s:action href="https://github.com/tinyactors-dev/tinyactors/blob/main/tinyscript/spec/host-protocol-v2.xml">Read v2 target XML spec</s:action>
        </s:actions>
      </s:section>
    </s:page>
    <s:page id="compatibility" path="/compatibility/">
      <s:title>Compatibility · tinyscript</s:title>
      <s:description>Browse all {format-number($compat/c:summary/@total, '#,##0')} pinned test262 tests by API, topic, feature or status, and run any test or folder live in tinyscript, djs, quickjs-wasi and Psychoscript.</s:description>
      <s:purpose kind="reference" for="embedder script-author agent-builder" answers="embedder.subset script-author.coverage"/>
      <s:hero>
        <s:headline>Every test262 test, live in four engines</s:headline>
        <s:lede>All {format-number($compat/c:summary/@total, '#,##0')} tests from pinned test262 commit {substring($compat/@test262-commit, 1, 8)} are served as static shards beside this site. On tinyscript {substring($compat/@tinyscript-commit, 1, 8)}, {format-number($compat/c:summary/@pass, '#,##0')} pass, {format-number($compat/c:summary/@fail, '#,##0')} are expected failures and {format-number($compat/c:summary/@skip, '#,##0')} are skipped by policy.</s:lede>
        <s:actions>
          <s:action to="compatibility" section="catalogue">Browse the catalogue</s:action>
          <s:action to="compatibility" section="method">Read the method</s:action>
          <s:action to="compatibility" section="skips">See skipped scope</s:action>
        </s:actions>
      </s:hero>
      <s:section id="catalogue">
        <s:heading>Browse and run test262</s:heading>
        <s:p>Search all {format-number($compat/c:summary/@total, '#,##0')} tests by path, ECMA-262 feature or expected status, or walk the tree by API and topic. Selecting a test runs its pinned bytes across four Web Workers with one warm-up and 10 timed runs each.</s:p>
        <s:playground src="../../examples/compatibility/page.mjs">
          <s:description>Interactive test262 catalogue with directory tree browser, search by path, feature and status, folder batch runner, four per-engine live result cards with animated bars and 10-run distribution strips, and full test source viewer.</s:description>
        </s:playground>
      </s:section>
      <s:section id="method">
        <s:heading>Method and pinned engines</s:heading>
        <s:p>Every engine runs the same test bytes and harness files from static site assets at commit <s:link href="{$compat/@test262-repository}/tree/{$compat/@test262-commit}"><s:code>{substring($compat/@test262-commit, 1, 8)}</s:code></s:link>. Includes cover <s:code>assert.js</s:code>, <s:code>sta.js</s:code>, <s:code>doneprintHandle.js</s:code>, test-declared helpers, strict mode and <s:code>$262</s:code>; nothing fetches from GitHub at run time.</s:p>
        <s:list>
          <s:item>
            <s:term>Isolation and timeouts</s:term>
            <s:text>Each engine runs in its own dedicated Web Worker with an execution bound. A test that hangs past its timeout terminates and respawns that worker.</s:text>
          </s:item>
          <s:item>
            <s:term>Timing</s:term>
            <s:text>After one warm-up, each engine runs 10 timed iterations in the same worker. Cards report median, min and max wall-clock milliseconds, splitting compile and run where the engine separates them.</s:text>
          </s:item>
          <s:item>
            <s:term>Refused vs failed</s:term>
            <s:text>An engine that rejects a construct outside its profile is marked Refused rather than Failed. That separates profile boundaries from semantic bugs.</s:text>
          </s:item>
          <s:item>
            <s:term>Psychoscript runtime</s:term>
            <s:text>Psychoscript publishes no browser wasm32 package on npm. This page runs its pinned TypeScript bytecode VM on your browser engine and labels it so.</s:text>
          </s:item>
        </s:list>
        <s:table>
          <s:caption>Pinned engine versions loaded into dedicated Web Workers on this page.</s:caption>
          <s:head>
            <s:cell>Engine</s:cell>
            <s:cell>Version</s:cell>
            <s:cell>Runtime</s:cell>
            <s:cell>Compile / run split</s:cell>
            <s:cell>Notes</s:cell>
          </s:head>
          <xsl:for-each select="$compat/c:engines/c:engine">
            <s:row>
              <s:cell>{@name}</s:cell>
              <s:cell>
                <s:code>{@version}</s:code>
              </s:cell>
              <s:cell>{@runtime}</s:cell>
              <s:cell>{if (@separates-compile = 'true') then 'Yes' else 'Combined'}</s:cell>
              <s:cell>{normalize-space(.)}</s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
      </s:section>
      <s:section id="skips">
        <s:heading>Skipped tests and scope</s:heading>
        <s:p>The skip table (<s:link href="https://github.com/tinyactors-dev/tinyactors/blob/{$compat/@tinyscript-commit}/tinyscript/test262/skips.xml"><s:code>test262/skips.xml</s:code></s:link>) lists every skipped test (today 35 browser-hook and 42 sloppy-mode tests; zero Stage-3 or planned skips). Every skipped test stays browsable and runnable in the catalogue above.</s:p>
        <s:table>
          <s:caption>Skip table rules from skips.xml at tinyscript commit {substring($compat/@tinyscript-commit, 1, 8)}; a test matching multiple rules is counted under the first rule.</s:caption>
          <s:head>
            <s:cell>Selector</s:cell>
            <s:cell>Category</s:cell>
            <s:cell>Tests</s:cell>
            <s:cell>Reason</s:cell>
          </s:head>
          <xsl:for-each select="$compat/c:skips/c:skip">
            <s:row>
              <s:cell>
                <s:code>{@selector-kind}={@selector}</s:code>
              </s:cell>
              <s:cell>
                <xsl:choose>
                  <xsl:when test="exists(@packet)">
                    <s:link to="wip">planned: {@packet}</s:link>
                  </xsl:when>
                  <xsl:otherwise>{@reason}</xsl:otherwise>
                </xsl:choose>
              </s:cell>
              <s:cell>{format-number(@count, '#,##0')}</s:cell>
              <s:cell>{normalize-space(.)}</s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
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
    <xsl:sequence select="map{       'implemented': 'compiles and runs.',       'partial': 'works as far as its notes say; the rest is open.',       'planned': 'in scope, not done yet.',       'excluded': 'outside the profile tinyscript compiles.'}($status)"/>
  </xsl:function>
  <!-- Menus include Home and every page's document table of contents. -->
  <xsl:template match="s:hero[parent::s:page[starts-with(@id, 'compare-') and exists($compared[@id = substring-after(current()/../@id, 'compare-')]/r:logo)]]">
    <xsl:variable name="comp-id" select="substring-after(../@id, 'compare-')"/>
    <xsl:variable name="comp" select="$compared[@id = $comp-id]"/>
    <xsl:variable name="logo" select="$comp/r:logo"/>
    <xsl:variable name="accent" select="($comp/@accent, '#2bb673')[1]"/>
    <nav class="compare-rail compare-page" id="compare-rail" aria-label="Comparison chapters" data-chapter="what" style="--compare-accent: {$accent}">
      <div class="wrap compare-rail__inner">
        <div class="compare-rail__title">
          <span class="compare-rail__dot" aria-hidden="true"/>
          <span>tinyscript vs <xsl:value-of select="$comp/r:name"/></span>
        </div>
        <div class="compare-rail__steps">
          <a class="compare-rail__step" href="#what" data-step="what">
            <xsl:value-of select="$comp/r:name"/>
          </a>
          <xsl:if test="..//s:exhibit">
            <a class="compare-rail__step" href="#lab" data-step="lab">Visual</a>
          </xsl:if>
          <a class="compare-rail__step" href="#differences" data-step="differences">Differences</a>
          <a class="compare-rail__step" href="#choose" data-step="choose">Verdict</a>
        </div>
      </div>
      <div class="compare-rail__bar" aria-hidden="true"/>
    </nav>
    <section class="hero hero--versus compare-hero compare-page" id="top" aria-labelledby="title" style="--compare-accent: {$accent}">
      <canvas class="compare-hero__shader" id="compare-shader" data-accent="{$accent}" aria-hidden="true"/>
      <div class="wrap">
        <div class="ta-sheet ta-sheet--grid hero__sheet">
          <div class="ta-sheet__frame">
            <xsl:for-each select="'tl', 'tr', 'bl', 'br'">
              <span class="ta-sheet__reg ta-sheet__reg--{.}" aria-hidden="true">
                <i/>
              </span>
            </xsl:for-each>
            <div class="ta-sheet__body hero__body hero__body--versus">
              <h1 id="title" class="hero__headline">
                <xsl:apply-templates select="s:headline/node()"/>
              </h1>
              <p class="hero__lede">
                <xsl:apply-templates select="s:lede/node()"/>
              </p>
              <div class="actions">
                <a class="ta-btn ta-btn--primary" href="#choose">Skip to the verdict</a>
                <a class="ta-btn" href="/compare/">Compare all <xsl:value-of select="count($compared)"/> engines</a>
              </div>
            </div>
            <div class="hero-vs" aria-hidden="true">
              <div class="hero-vs__logos">
                <img class="hero-vs__logo hero-vs__logo--left" src="/assets/brand/logo-mark.svg" alt="" width="96" height="96" decoding="async"/>
                <img class="hero-vs__logo hero-vs__logo--right" src="/assets/{$logo/@file}" alt="" width="96" height="96" decoding="async"/>
              </div>
              <img class="hero-vs__emblem" src="/assets/brand/vs.svg" alt="" width="104" height="72" decoding="async"/>
            </div>
          </div>
        </div>
      </div>
    </section>
    <xsl:apply-templates select="s:latest-post"/>
  </xsl:template>
  <xsl:function name="f:menu-toc" as="xs:boolean">
    <xsl:sequence select="true()"/>
  </xsl:function>
  <!-- Floating navigation button (matching tinyactors.dev's bottom-right
       menu, with tinyscript's mark and every level down to the document TOC)
       and Cloudflare Web Analytics when site.xml names its token. -->
  <xsl:template match="s:page" mode="body-end">
    <div class="float-nav">
      <button class="float-nav__button" type="button" popovertarget="float-nav-menu" aria-label="Navigation">
        <img src="/assets/brand/logo-mark.svg" alt="" width="30" height="30"/>
      </button>
      <div class="float-nav__menu" id="float-nav-menu" popover="">
        <nav class="float-nav__links" aria-label="Site">
          <xsl:call-template name="nav-links">
            <xsl:with-param name="current" select="."/>
            <xsl:with-param name="menu" select="true()"/>
            <xsl:with-param name="toc" select="true()"/>
          </xsl:call-template>
        </nav>
      </div>
    </div>
    <script type="module" src="/assets/components/float-nav.mjs?v={$version}"/>
    <xsl:if test=".//s:progress or .//s:comparison">
      <script type="module" src="/assets/components/bars.mjs?v={$version}"/>
    </xsl:if>
    <xsl:for-each select="$site/s:analytics">
      <script defer="" src="https://static.cloudflareinsights.com/beacon.min.js" data-cf-beacon="{{&quot;token&quot;: &quot;{@token}&quot;}}"/>
    </xsl:for-each>
    <xsl:if test="starts-with(@id, 'compare-')">
      <script type="module" src="/assets/components/compare.mjs?v={$version}"/>
    </xsl:if>
  </xsl:template>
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
    <xsl:if test="not($menu)">
      <a class="site-nav__icon" href="https://github.com/tinyactors-dev/tinyactors/tree/main/tinyscript" aria-label="GitHub">
        <svg viewBox="0 0 16 16" width="18" height="18" fill="currentColor" aria-hidden="true">
          <path d="M8 0C3.58 0 0 3.58 0 8c0 3.54 2.29 6.53 5.47 7.59.4.07.55-.17.55-.38 0-.19-.01-.82-.01-1.49-2.01.37-2.53-.49-2.69-.94-.09-.23-.48-.94-.82-1.13-.28-.15-.68-.52-.01-.53.63-.01 1.08.58 1.23.82.72 1.21 1.87.87 2.33.66.07-.52.28-.87.51-1.07-1.78-.2-3.64-.89-3.64-3.95 0-.87.31-1.59.82-2.15-.08-.2-.36-1.02.08-2.12 0 0 .67-.21 2.2.82.64-.18 1.32-.27 2-.27.68 0 1.36.09 2 .27 1.53-1.04 2.2-.82 2.2-.82.44 1.1.16 1.92.08 2.12.51.56.82 1.27.82 2.15 0 3.07-1.87 3.75-3.65 3.95.29.25.54.73.54 1.48 0 1.07-.01 1.93-.01 2.2 0 .21.15.46.55.38A8.013 8.013 0 0 0 16 8c0-4.42-3.58-8-8-8Z"/>
        </svg>
      </a>
    </xsl:if>
  </xsl:template>
  <xsl:template xmlns:b="https://www.tinyactors.dev/ns/bars" match="s:hero[parent::s:page[@id = 'home']]" exclude-result-prefixes="b">
    <xsl:variable name="real-data" select="doc(resolve-uri('../data/real-libraries.xml', base-uri($site)))/b:comparison"/>
    <xsl:variable name="t262-data" select="doc(resolve-uri('../data/test262.xml', base-uri($site)))/b:progress"/>
    <xsl:variable name="parity-data" select="doc(resolve-uri('../data/parity.xml', base-uri($site)))/b:progress"/>
    <xsl:variable name="hero-libs" select="('zod', 'valibot', 'preact', 'diff')"/>
    <xsl:variable name="t262-in-scope" select="$t262-data/b:row[@id = 'in-scope'][1]"/>
    <xsl:variable name="t262-parity" select="$parity-data/b:row[@id = 'test262-parity'][1]"/>
    <section class="hero hero--split" aria-labelledby="title">
      <div class="wrap">
        <div class="ta-sheet ta-sheet--grid hero__sheet">
          <div class="ta-sheet__frame">
            <xsl:for-each select="'tl', 'tr', 'bl', 'br'">
              <span class="ta-sheet__reg ta-sheet__reg--{.}" aria-hidden="true">
                <i/>
              </span>
            </xsl:for-each>
            <div class="ta-sheet__body hero__body hero__split">
              <div class="hero__copy">
                <h1 id="title" class="hero__headline">
                  <xsl:apply-templates select="s:headline/node()"/>
                </h1>
                <p class="hero__lede">
                  <xsl:apply-templates select="s:lede/node()"/>
                </p>
                <ta-tabs data-local="true" class="hero-cmd">
                  <div class="hero-cmd__stage">
                    <div class="hero-cmd__panel" id="hero-cmd-install" role="tabpanel" aria-labelledby="hero-cmd-tab-install">
                      <ta-copy class="hero-cmd__copy">
                        <pre>
                          <code><span class="hero-cmd__prompt" aria-hidden="true">$ </span>curl -fsSL https://tinyscript.tinyactors.dev/install.sh | sh</code>
                        </pre>
                        <button class="hero-cmd__btn" type="button" data-copy-label="Copy" data-done="Copied" hidden="hidden">Copy</button>
                        <span class="copy__status" role="status"/>
                      </ta-copy>
                    </div>
                    <div class="hero-cmd__panel" id="hero-cmd-cli" role="tabpanel" aria-labelledby="hero-cmd-tab-cli" hidden="hidden">
                      <ta-copy class="hero-cmd__copy">
                        <pre>
                          <code><span class="hero-cmd__prompt" aria-hidden="true">$ </span>tinyscript app.ts</code>
                        </pre>
                        <button class="hero-cmd__btn" type="button" data-copy-label="Copy" data-done="Copied" hidden="hidden">Copy</button>
                        <span class="copy__status" role="status"/>
                      </ta-copy>
                    </div>
                    <div class="hero-cmd__panel" id="hero-cmd-wasm" role="tabpanel" aria-labelledby="hero-cmd-tab-wasm" hidden="hidden">
                      <ta-copy class="hero-cmd__copy">
                        <pre>
                          <code><span class="hero-cmd__prompt" aria-hidden="true">$ </span>tinyscript build --target wasm app.ts</code>
                        </pre>
                        <button class="hero-cmd__btn" type="button" data-copy-label="Copy" data-done="Copied" hidden="hidden">Copy</button>
                        <span class="copy__status" role="status"/>
                      </ta-copy>
                    </div>
                    <div class="hero-cmd__panel" id="hero-cmd-c11" role="tabpanel" aria-labelledby="hero-cmd-tab-c11" hidden="hidden">
                      <ta-copy class="hero-cmd__copy">
                        <pre>
                          <code>ta_tinyscript_run(realm, &amp;request, fuel);</code>
                        </pre>
                        <button class="hero-cmd__btn" type="button" data-copy-label="Copy" data-done="Copied" hidden="hidden">Copy</button>
                        <span class="copy__status" role="status"/>
                      </ta-copy>
                    </div>
                  </div>
                  <div class="hero-cmd__foot">
                    <div class="hero-cmd__tabs" role="tablist" aria-label="Install, run, compile, or embed">
                      <button class="hero-cmd__tab" type="button" role="tab" id="hero-cmd-tab-install" aria-controls="hero-cmd-install" aria-selected="true" tabindex="0">Install</button>
                      <button class="hero-cmd__tab" type="button" role="tab" id="hero-cmd-tab-cli" aria-controls="hero-cmd-cli" aria-selected="false" tabindex="-1">CLI</button>
                      <button class="hero-cmd__tab" type="button" role="tab" id="hero-cmd-tab-wasm" aria-controls="hero-cmd-wasm" aria-selected="false" tabindex="-1">WASM</button>
                      <button class="hero-cmd__tab" type="button" role="tab" id="hero-cmd-tab-c11" aria-controls="hero-cmd-c11" aria-selected="false" tabindex="-1">C11</button>
                    </div>
                    <a class="hero-cmd__source" href="/docs/install/">Install &amp; CLI docs →</a>
                  </div>
                </ta-tabs>
                <xsl:apply-templates select="s:actions"/>
              </div>
              <div class="hero__proof">
                <div class="hero-mark" aria-hidden="true">
                  <img class="hero-mark__logo" src="/assets/brand/logo-mark.svg" alt="" width="152" height="152" decoding="async"/>
                </div>
                <ta-tabs data-local="true" class="proof-card">
                  <div class="proof-card__tabs" role="tablist" aria-label="Measured real npm libraries and conformance">
                    <button class="proof-card__tab" type="button" role="tab" id="proof-tab-real" aria-controls="proof-panel-real" aria-selected="true" tabindex="0">vs quickjs-wasi</button>
                    <button class="proof-card__tab" type="button" role="tab" id="proof-tab-native" aria-controls="proof-panel-native" aria-selected="false" tabindex="-1">vs djs</button>
                    <button class="proof-card__tab" type="button" role="tab" id="proof-tab-memory" aria-controls="proof-panel-memory" aria-selected="false" tabindex="-1">Memory</button>
                    <button class="proof-card__tab" type="button" role="tab" id="proof-tab-t262" aria-controls="proof-panel-t262" aria-selected="false" tabindex="-1">test262</button>
                  </div>
                  <div class="proof-panel" id="proof-panel-real" role="tabpanel" aria-labelledby="proof-tab-real">
                    <div class="proof-panel__head">
                      <span class="proof-panel__title">Unmodified npm packages · ms (lower is better)</span>
                      <span class="proof-panel__legend">
                        <span class="proof-legend__item"><i class="proof-legend__swatch proof-legend__swatch--ts"/>tinyscript (native)</span>
                        <span class="proof-legend__item"><i class="proof-legend__swatch proof-legend__swatch--other"/>quickjs-wasi</span>
                      </span>
                    </div>
                    <ul class="proof-rows" role="list">
                      <xsl:for-each select="$hero-libs">
                        <xsl:variable name="id" select="."/>
                        <xsl:variable name="row" select="$real-data/b:row[@id = $id][1]"/>
                        <xsl:if test="exists($row)">
                          <xsl:variable name="ts" select="xs:double($row/b:value[1])"/>
                          <xsl:variable name="other" select="xs:double($row/b:value[2])"/>
                          <xsl:variable name="maxv" select="max(($ts, $other))"/>
                          <xsl:variable name="ratio" select="$other div $ts"/>
                          <li class="proof-row">
                            <div class="proof-row__top">
                              <span class="proof-row__label">{normalize-space($row/@label)}</span>
                              <span class="proof-row__verdict">{if ($ratio ge 1.05) then concat(format-number($ratio, '0.0'), '× faster') else 'matches V8'}</span>
                            </div>
                            <div class="proof-row__bars">
                              <div class="proof-bar-line">
                                <span class="proof-bar-track">
                                  <span class="proof-bar proof-bar--ts" style="width: {format-number(max((($ts div $maxv) * 100, 4)), '0.##')}%"/>
                                </span>
                                <span class="proof-bar-val proof-bar-val--ts">{format-number($ts, '0.0#')} ms</span>
                              </div>
                              <div class="proof-bar-line">
                                <span class="proof-bar-track">
                                  <span class="proof-bar proof-bar--other" style="width: {format-number(max((($other div $maxv) * 100, 4)), '0.##')}%"/>
                                </span>
                                <span class="proof-bar-val">{format-number($other, '0.0#')} ms</span>
                              </div>
                            </div>
                          </li>
                        </xsl:if>
                      </xsl:for-each>
                    </ul>
                    <div class="proof-panel__foot">
                      <button class="proof-card__replay" type="button">↻ Replay</button>
                      <a class="proof-card__link" href="#chess">Play XState + JSX chess ↓</a>
                    </div>
                  </div>
                  <div class="proof-panel" id="proof-panel-native" role="tabpanel" aria-labelledby="proof-tab-native" hidden="hidden">
                    <div class="proof-panel__head">
                      <span class="proof-panel__title">Unmodified npm packages vs djs · ms (lower is better)</span>
                      <span class="proof-panel__legend">
                        <span class="proof-legend__item"><i class="proof-legend__swatch proof-legend__swatch--ts"/>tinyscript</span>
                        <span class="proof-legend__item"><i class="proof-legend__swatch proof-legend__swatch--other"/>djs</span>
                      </span>
                    </div>
                    <ul class="proof-rows" role="list">
                      <xsl:for-each select="$hero-libs">
                        <xsl:variable name="id" select="."/>
                        <xsl:variable name="row" select="$real-data/b:row[@id = $id][1]"/>
                        <xsl:if test="exists($row)">
                          <xsl:variable name="ts" select="xs:double($row/b:value[1])"/>
                          <xsl:variable name="other" select="xs:double($row/b:value[3])"/>
                          <xsl:variable name="maxv" select="max(($ts, $other))"/>
                          <li class="proof-row">
                            <div class="proof-row__top">
                              <span class="proof-row__label">{normalize-space($row/@label)}</span>
                              <span class="proof-row__verdict">{if ($other gt $ts) then concat(format-number($other div $ts, '0.0'), '× faster') else concat(format-number($ts div $other, '0.0'), '× slower')}</span>
                            </div>
                            <div class="proof-row__bars">
                              <div class="proof-bar-line">
                                <span class="proof-bar-track">
                                  <span class="proof-bar proof-bar--ts" style="width: {format-number(max((($ts div $maxv) * 100, 4)), '0.##')}%"/>
                                </span>
                                <span class="proof-bar-val proof-bar-val--ts">{format-number($ts, '0.0#')} ms</span>
                              </div>
                              <div class="proof-bar-line">
                                <span class="proof-bar-track">
                                  <span class="proof-bar proof-bar--other" style="width: {format-number(max((($other div $maxv) * 100, 4)), '0.##')}%"/>
                                </span>
                                <span class="proof-bar-val">{format-number($other, '0.0#')} ms</span>
                              </div>
                            </div>
                          </li>
                        </xsl:if>
                      </xsl:for-each>
                    </ul>
                    <div class="proof-panel__foot">
                      <button class="proof-card__replay" type="button">↻ Replay</button>
                      <a class="proof-card__link" href="#wasm-aot">See all 7 libraries ↓</a>
                    </div>
                  </div>
                  <div class="proof-panel" id="proof-panel-memory" role="tabpanel" aria-labelledby="proof-tab-memory" hidden="hidden">
                    <div class="proof-panel__head">
                      <span class="proof-panel__title">Resident per-session and bundle memory</span>
                    </div>
                    <ul class="proof-rows" role="list">
                      <li class="proof-row">
                        <div class="proof-row__top">
                          <span class="proof-row__label">tinyscript idle session (caller buffer)</span>
                          <span class="proof-row__verdict">~1 KB</span>
                        </div>
                        <div class="proof-bar-line">
                          <span class="proof-bar-track">
                            <span class="proof-bar proof-bar--ts" style="width: 3%"/>
                          </span>
                          <span class="proof-bar-val proof-bar-val--ts">650–1,800 B</span>
                        </div>
                      </li>
                      <li class="proof-row">
                        <div class="proof-row__top">
                          <span class="proof-row__label">Shared prepared image (read-only)</span>
                          <span class="proof-row__verdict">37 KB</span>
                        </div>
                        <div class="proof-bar-line">
                          <span class="proof-bar-track">
                            <span class="proof-bar proof-bar--ts" style="width: 7%"/>
                          </span>
                          <span class="proof-bar-val proof-bar-val--ts">37 KB</span>
                        </div>
                      </li>
                      <li class="proof-row">
                        <div class="proof-row__top">
                          <span class="proof-row__label">djs WebAssembly sandbox</span>
                          <span class="proof-row__verdict">512 KB</span>
                        </div>
                        <div class="proof-bar-line">
                          <span class="proof-bar-track">
                            <span class="proof-bar proof-bar--other" style="width: 50%"/>
                          </span>
                          <span class="proof-bar-val">512 KB</span>
                        </div>
                      </li>
                      <li class="proof-row">
                        <div class="proof-row__top">
                          <span class="proof-row__label">Full WASM runtime (with eval, gzipped)</span>
                          <span class="proof-row__verdict">1.05 MB</span>
                        </div>
                        <div class="proof-bar-line">
                          <span class="proof-bar-track">
                            <span class="proof-bar proof-bar--other" style="width: 100%"/>
                          </span>
                          <span class="proof-bar-val">1.05 MB</span>
                        </div>
                      </li>
                    </ul>
                    <div class="proof-panel__foot">
                      <button class="proof-card__replay" type="button">↻ Replay</button>
                      <a class="proof-card__link" href="/architecture/">Read the memory model →</a>
                    </div>
                  </div>
                  <div class="proof-panel" id="proof-panel-t262" role="tabpanel" aria-labelledby="proof-tab-t262" hidden="hidden">
                    <div class="proof-panel__head">
                      <span class="proof-panel__title">In-scope strict-mode test262 + WASM parity</span>
                    </div>
                    <ul class="proof-rows" role="list">
                      <xsl:for-each select="$t262-data/b:row[@id = ('in-scope', 'in-scope-language', 'in-scope-built-ins')], $parity-data/b:row[@id = 'test262-parity']">
                        <xsl:variable name="done" select="xs:integer(@done)"/>
                        <xsl:variable name="of" select="xs:integer(@of)"/>
                        <xsl:variable name="pct" select="if ($of gt 0) then ($done * 100.0) div $of else 0"/>
                        <li class="proof-row">
                          <div class="proof-row__top">
                            <span class="proof-row__label">{normalize-space(@label)}</span>
                            <span class="proof-row__verdict">{format-number($pct, '0.0')}%</span>
                          </div>
                          <div class="proof-bar-line">
                            <span class="proof-bar-track">
                              <span class="proof-bar proof-bar--ts" style="width: {format-number($pct, '0.##')}%"/>
                            </span>
                            <span class="proof-bar-val">{format-number($done, '#,##0')} / {format-number($of, '#,##0')}</span>
                          </div>
                        </li>
                      </xsl:for-each>
                    </ul>
                    <div class="proof-panel__foot">
                      <button class="proof-card__replay" type="button">↻ Replay</button>
                      <a class="proof-card__link" href="/compatibility/">Browse all test262 →</a>
                    </div>
                  </div>
                </ta-tabs>
              </div>
            </div>
          </div>
        </div>
        <dl class="hero-strip" aria-label="Headline measurements">
          <div class="hero-strip__item">
            <dt class="hero-strip__val">{format-number((xs:double($t262-in-scope/@done) * 100) div xs:double($t262-in-scope/@of), '0.0')}%</dt>
            <dd class="hero-strip__label">{format-number(xs:integer($t262-in-scope/@done), '#,##0')} in-scope test262 passes</dd>
          </div>
          <div class="hero-strip__item">
            <dt class="hero-strip__val">11 / 11</dt>
            <dd class="hero-strip__label">unmodified npm libraries match V8</dd>
          </div>
          <div class="hero-strip__item">
            <dt class="hero-strip__val">~1 KB</dt>
            <dd class="hero-strip__label">resident per idle session</dd>
          </div>
          <div class="hero-strip__item">
            <dt class="hero-strip__val">{format-number((xs:double($t262-parity/@done) * 100) div xs:double($t262-parity/@of), '0')}%</dt>
            <dd class="hero-strip__label">{format-number(xs:integer($t262-parity/@done), '#,##0')} / {format-number(xs:integer($t262-parity/@of), '#,##0')} Node WASM parity</dd>
          </div>
        </dl>
      </div>
    </section>
    <xsl:apply-templates select="s:latest-post"/>
  </xsl:template>
  <xsl:template match="s:page[@id = 'home']" mode="head-after-styles">
    <script type="module" src="/assets/components/tabs.mjs?v={$version}"/>
  </xsl:template>
  <xsl:template match="s:section[parent::s:page[@id = 'home']]">
    <xsl:choose>
      <xsl:when test="@id = 'start'">
        <section id="{@id}" class="section home-section home-section--closing" aria-labelledby="{@id}-heading">
          <div class="wrap">
            <div class="ta-sheet ta-sheet--grid home-closing-sheet">
              <div class="home-closing">
                <div class="home-closing__copy">
                  <h2 id="{@id}-heading">
                    <a class="section__anchor" href="#{@id}">
                      <xsl:apply-templates select="s:heading/node()"/>
                    </a>
                  </h2>
                  <xsl:apply-templates select="s:p"/>
                </div>
                <div class="home-closing__actions">
                  <xsl:apply-templates select="s:actions"/>
                </div>
              </div>
            </div>
          </div>
        </section>
      </xsl:when>
      <xsl:when test="exists(s:playground)">
        <section id="{@id}" class="section home-section home-section--chess" aria-labelledby="{@id}-heading">
          <div class="wrap">
            <div class="home-band__head">
              <header class="section__head">
                <h2 id="{@id}-heading">
                  <a class="section__anchor" href="#{@id}">
                    <xsl:apply-templates select="s:heading/node()"/>
                  </a>
                </h2>
              </header>
              <div class="home-band__intro">
                <xsl:apply-templates select="s:p, s:actions"/>
              </div>
            </div>
            <div class="section__body">
              <xsl:apply-templates select="s:playground"/>
            </div>
          </div>
        </section>
      </xsl:when>
      <xsl:when test="exists(s:features)">
        <section id="{@id}" class="section home-section home-section--band" aria-labelledby="{@id}-heading">
          <div class="wrap">
            <div class="home-band__head">
              <header class="section__head">
                <h2 id="{@id}-heading">
                  <a class="section__anchor" href="#{@id}">
                    <xsl:apply-templates select="s:heading/node()"/>
                  </a>
                </h2>
              </header>
              <div class="home-band__intro">
                <xsl:apply-templates select="s:p, s:actions"/>
              </div>
            </div>
            <div class="section__body home-band__grid">
              <xsl:apply-templates select="* except (s:heading | s:p | s:actions)"/>
            </div>
          </div>
        </section>
      </xsl:when>
      <xsl:when test="exists(s:list)">
        <section id="{@id}" class="section home-section home-section--faq" aria-labelledby="{@id}-heading">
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
      </xsl:when>
      <xsl:when test="exists(s:comparison)">
        <section id="{@id}" class="section home-section home-section--split home-section--chart" aria-labelledby="{@id}-heading">
          <div class="wrap">
            <div class="home-split">
              <div class="home-split__copy">
                <header class="section__head">
                  <h2 id="{@id}-heading">
                    <a class="section__anchor" href="#{@id}">
                      <xsl:apply-templates select="s:heading/node()"/>
                    </a>
                  </h2>
                </header>
                <xsl:apply-templates select="s:p | s:code | s:actions"/>
              </div>
              <div class="home-split__media">
                <xsl:apply-templates select="s:comparison"/>
              </div>
            </div>
            <xsl:if test="exists(s:claims)">
              <div class="home-split__claims">
                <xsl:apply-templates select="s:claims"/>
              </div>
            </xsl:if>
          </div>
        </section>
      </xsl:when>
      <xsl:when test="count(s:progress) gt 1">
        <section id="{@id}" class="section home-section home-section--conformance" aria-labelledby="{@id}-heading">
          <div class="wrap">
            <div class="home-band__head">
              <header class="section__head">
                <h2 id="{@id}-heading">
                  <a class="section__anchor" href="#{@id}">
                    <xsl:apply-templates select="s:heading/node()"/>
                  </a>
                </h2>
                <xsl:apply-templates select="s:actions"/>
              </header>
              <div class="home-band__intro">
                <xsl:apply-templates select="s:p"/>
              </div>
            </div>
            <div class="conformance-grid">
              <xsl:for-each select="s:progress">
                <div class="conformance-card{if (position() = 1) then ' conformance-card--lead' else ' conformance-card--peer'}">
                  <div class="conformance-card__head">
                    <span class="conformance-card__name">{if (contains(@src, 'quickjs-wasi')) then 'quickjs-wasi' else if (contains(@src, 'djs')) then 'djs' else 'tinyscript'}</span>
                    <span class="conformance-card__meta">{if (contains(@src, 'quickjs-wasi')) then 'QuickJS-ng v0.18.0' else if (contains(@src, 'djs')) then 'Rust / WASM 0.3.1' else 'C11 / WASM'}</span>
                  </div>
                  <xsl:apply-templates select="."/>
                </div>
              </xsl:for-each>
            </div>
          </div>
        </section>
      </xsl:when>
      <xsl:when test="exists(s:claims | s:progress)">
        <section id="{@id}" class="section home-section home-section--split {if (@id = 'fuel') then 'home-section--flip' else ''}" aria-labelledby="{@id}-heading">
          <div class="wrap">
            <div class="home-split">
              <div class="home-split__copy">
                <header class="section__head">
                  <h2 id="{@id}-heading">
                    <a class="section__anchor" href="#{@id}">
                      <xsl:apply-templates select="s:heading/node()"/>
                    </a>
                  </h2>
                </header>
                <xsl:apply-templates select="s:p | s:code | s:actions"/>
              </div>
              <div class="home-split__media">
                <xsl:apply-templates select="s:progress | s:claims"/>
              </div>
            </div>
          </div>
        </section>
      </xsl:when>
      <xsl:otherwise>
        <section id="{@id}" class="section home-section home-section--editorial" aria-labelledby="{@id}-heading">
          <div class="wrap">
            <div class="home-editorial">
              <div class="home-editorial__head">
                <header class="section__head">
                  <h2 id="{@id}-heading">
                    <a class="section__anchor" href="#{@id}">
                      <xsl:apply-templates select="s:heading/node()"/>
                    </a>
                  </h2>
                </header>
                <xsl:apply-templates select="s:actions"/>
              </div>
              <div class="home-editorial__copy">
                <xsl:apply-templates select="* except (s:heading | s:actions)"/>
              </div>
            </div>
          </div>
        </section>
      </xsl:otherwise>
    </xsl:choose>
  </xsl:template>
  <xsl:template match="s:playground">
    <ta-playground xmlns:b="https://www.tinyactors.dev/ns/bars" class="playground{if (parent::s:hero) then ' hero__scene' else ''}" src="{f:url(@src)}?v={$version}">
      <p class="playground__description">
        <xsl:apply-templates select="s:description/node()"/>
      </p>
    </ta-playground>
  </xsl:template>
  <xsl:template xmlns:b="https://www.tinyactors.dev/ns/bars" match="s:page[@id = 'preview-home']" mode="head-after-styles">
    <script type="module" src="/assets/components/tabs.mjs?v={$version}"/>
    <script type="module" src="/assets/components/preview-home.mjs?v={$version}"/>
  </xsl:template>
  <xsl:template xmlns:b="https://www.tinyactors.dev/ns/bars" match="s:hero[parent::s:page[@id = 'preview-home']]" exclude-result-prefixes="b">
    <xsl:variable name="real-data" select="doc(resolve-uri('../data/real-libraries.xml', base-uri($site)))/b:comparison"/>
    <xsl:variable name="t262-data" select="doc(resolve-uri('../data/test262.xml', base-uri($site)))/b:progress"/>
    <xsl:variable name="parity-data" select="doc(resolve-uri('../data/parity.xml', base-uri($site)))/b:progress"/>
    <xsl:variable name="hero-libs" select="('zod', 'valibot', 'preact', 'diff')"/>
    <xsl:variable name="sha" select="replace(normalize-space(string($real-data/b:about)), '.*tinyscript ([0-9a-f]{7,12}).*', '$1')"/>
    <xsl:variable name="headline-text" select="normalize-space(string(s:headline))"/>
    <section class="hero hero--split zine-hero" aria-labelledby="title">
      <canvas id="preview-hero-shader" class="zine-hero__shader" aria-hidden="true"/>
      <div class="wrap zine-hero__wrap">
        <div class="zine-hero__grid">
          <div class="zine-hero__copy">
            <h1 id="title" class="zine-hero__headline">
              <xsl:choose>
                <xsl:when test="ends-with($headline-text, ' in your app')">
                  <xsl:value-of select="concat(substring-before($headline-text, ' in your app'), ' ')"/>
                  <em>in your app</em>
                </xsl:when>
                <xsl:otherwise>
                  <xsl:apply-templates select="s:headline/node()"/>
                </xsl:otherwise>
              </xsl:choose>
            </h1>
            <p class="zine-hero__lede">
              <xsl:apply-templates select="s:lede/node()"/>
            </p>
            <ta-tabs data-local="true" class="hero-cmd zine-cmd">
              <div class="hero-cmd__stage">
                <div class="hero-cmd__panel" id="zine-cmd-install" role="tabpanel" aria-labelledby="zine-cmd-tab-install">
                  <ta-copy class="hero-cmd__copy">
                    <pre>
                      <code><span class="hero-cmd__prompt" aria-hidden="true">$ </span>curl -fsSL https://tinyscript.tinyactors.dev/install.sh | sh</code>
                    </pre>
                    <button class="hero-cmd__btn" type="button" data-copy-label="Copy" data-done="Copied" hidden="hidden">Copy</button>
                    <span class="copy__status" role="status"/>
                  </ta-copy>
                </div>
                <div class="hero-cmd__panel" id="zine-cmd-cli" role="tabpanel" aria-labelledby="zine-cmd-tab-cli" hidden="hidden">
                  <ta-copy class="hero-cmd__copy">
                    <pre>
                      <code><span class="hero-cmd__prompt" aria-hidden="true">$ </span>tinyscript app.ts</code>
                    </pre>
                    <button class="hero-cmd__btn" type="button" data-copy-label="Copy" data-done="Copied" hidden="hidden">Copy</button>
                    <span class="copy__status" role="status"/>
                  </ta-copy>
                </div>
                <div class="hero-cmd__panel" id="zine-cmd-wasm" role="tabpanel" aria-labelledby="zine-cmd-tab-wasm" hidden="hidden">
                  <ta-copy class="hero-cmd__copy">
                    <pre>
                      <code><span class="hero-cmd__prompt" aria-hidden="true">$ </span>tinyscript build --target wasm app.ts</code>
                    </pre>
                    <button class="hero-cmd__btn" type="button" data-copy-label="Copy" data-done="Copied" hidden="hidden">Copy</button>
                    <span class="copy__status" role="status"/>
                  </ta-copy>
                </div>
                <div class="hero-cmd__panel" id="zine-cmd-c11" role="tabpanel" aria-labelledby="zine-cmd-tab-c11" hidden="hidden">
                  <ta-copy class="hero-cmd__copy">
                    <pre>
                      <code>ta_tinyscript_run(session, &amp;step, fuel);</code>
                    </pre>
                    <button class="hero-cmd__btn" type="button" data-copy-label="Copy" data-done="Copied" hidden="hidden">Copy</button>
                    <span class="copy__status" role="status"/>
                  </ta-copy>
                </div>
              </div>
              <div class="hero-cmd__foot">
                <div class="hero-cmd__tabs" role="tablist" aria-label="Install, run, compile, or embed">
                  <button class="hero-cmd__tab" type="button" role="tab" id="zine-cmd-tab-install" aria-controls="zine-cmd-install" aria-selected="true" tabindex="0">Install</button>
                  <button class="hero-cmd__tab" type="button" role="tab" id="zine-cmd-tab-cli" aria-controls="zine-cmd-cli" aria-selected="false" tabindex="-1">CLI</button>
                  <button class="hero-cmd__tab" type="button" role="tab" id="zine-cmd-tab-wasm" aria-controls="zine-cmd-wasm" aria-selected="false" tabindex="-1">WASM</button>
                  <button class="hero-cmd__tab" type="button" role="tab" id="zine-cmd-tab-c11" aria-controls="zine-cmd-c11" aria-selected="false" tabindex="-1">C11</button>
                </div>
                <a class="hero-cmd__source" href="/docs/install/">Install &amp; CLI docs →</a>
              </div>
            </ta-tabs>
            <div class="zine-hero__actions">
              <xsl:apply-templates select="s:actions"/>
            </div>
          </div>
          <div class="zine-hero__console">
            <div class="zine-hero__mark" aria-hidden="true">
              <img class="zine-hero__logo" src="/assets/brand/logo-mark.svg" alt="" width="116" height="116" decoding="async"/>
            </div>
            <ta-tabs data-local="true" class="proof-card zine-proof-dark">
              <div class="proof-card__tabs" role="tablist" aria-label="Measured real npm libraries and conformance">
                <button class="proof-card__tab" type="button" role="tab" id="zine-tab-real" aria-controls="zine-panel-real" aria-selected="true" tabindex="0">quickjs-wasi</button>
                <button class="proof-card__tab" type="button" role="tab" id="zine-tab-native" aria-controls="zine-panel-native" aria-selected="false" tabindex="-1">djs</button>
                <button class="proof-card__tab" type="button" role="tab" id="zine-tab-memory" aria-controls="zine-panel-memory" aria-selected="false" tabindex="-1">Memory</button>
                <button class="proof-card__tab" type="button" role="tab" id="zine-tab-t262" aria-controls="zine-panel-t262" aria-selected="false" tabindex="-1">test262</button>
              </div>
              <div class="proof-panel" id="zine-panel-real" role="tabpanel" aria-labelledby="zine-tab-real">
                <div class="proof-panel__head">
                  <span class="proof-panel__title">Unmodified npm packages · ms (lower is better)</span>
                  <span class="proof-panel__legend">
                    <span class="proof-legend__item"><i class="proof-legend__swatch proof-legend__swatch--ts"/>tinyscript</span>
                    <span class="proof-legend__item"><i class="proof-legend__swatch proof-legend__swatch--other"/>quickjs-wasi</span>
                  </span>
                </div>
                <ul class="proof-rows" role="list">
                  <xsl:for-each select="$hero-libs">
                    <xsl:variable name="id" select="."/>
                    <xsl:variable name="row" select="$real-data/b:row[@id = $id][1]"/>
                    <xsl:if test="exists($row)">
                      <xsl:variable name="ts" select="xs:double($row/b:value[1])"/>
                      <xsl:variable name="other" select="xs:double($row/b:value[2])"/>
                      <xsl:variable name="maxv" select="max(($ts, $other))"/>
                      <xsl:variable name="ratio" select="$other div $ts"/>
                      <li class="proof-row">
                        <div class="proof-row__top">
                          <span class="proof-row__label">
                            <xsl:value-of select="normalize-space($row/@label)"/>
                          </span>
                          <span class="proof-row__verdict">
                            <xsl:value-of select="if ($ratio ge 1.05) then concat(format-number($ratio, '0.0'), '× faster') else 'matches V8'"/>
                          </span>
                        </div>
                        <div class="proof-row__bars">
                          <div class="proof-bar-line">
                            <span class="proof-bar-track">
                              <span class="proof-bar proof-bar--ts" style="width: {format-number(max((($ts div $maxv) * 100, 4)), '0.##')}%"/>
                            </span>
                            <span class="proof-bar-val proof-bar-val--ts"><xsl:value-of select="format-number($ts, '0.0#')"/> ms</span>
                          </div>
                          <div class="proof-bar-line">
                            <span class="proof-bar-track">
                              <span class="proof-bar proof-bar--other" style="width: {format-number(max((($other div $maxv) * 100, 4)), '0.##')}%"/>
                            </span>
                            <span class="proof-bar-val"><xsl:value-of select="format-number($other, '0.0#')"/> ms</span>
                          </div>
                        </div>
                      </li>
                    </xsl:if>
                  </xsl:for-each>
                </ul>
                <div class="proof-panel__foot">
                  <span class="zine-console-meta">
                    <span class="zine-console-cond">Linux x64 (4-core Xeon) · median warm call · </span>
                    <a class="zine-console-sha" href="https://github.com/tinyactors-dev/tinyactors/tree/{$commit}/tinyscript/bench">
                      <xsl:text>reproduce @ </xsl:text>
                      <xsl:value-of select="$sha"/>
                    </a>
                  </span>
                  <a class="proof-card__link" href="#chess">Play Chess ↓</a>
                </div>
              </div>
              <div class="proof-panel" id="zine-panel-native" role="tabpanel" aria-labelledby="zine-tab-native" hidden="hidden">
                <div class="proof-panel__head">
                  <span class="proof-panel__title">Unmodified npm packages vs djs · ms (lower is better)</span>
                  <span class="proof-panel__legend">
                    <span class="proof-legend__item"><i class="proof-legend__swatch proof-legend__swatch--ts"/>tinyscript</span>
                    <span class="proof-legend__item"><i class="proof-legend__swatch proof-legend__swatch--other"/>djs</span>
                  </span>
                </div>
                <ul class="proof-rows" role="list">
                  <xsl:for-each select="$hero-libs">
                    <xsl:variable name="id" select="."/>
                    <xsl:variable name="row" select="$real-data/b:row[@id = $id][1]"/>
                    <xsl:if test="exists($row)">
                      <xsl:variable name="ts" select="xs:double($row/b:value[1])"/>
                      <xsl:variable name="other" select="xs:double($row/b:value[3])"/>
                      <xsl:variable name="maxv" select="max(($ts, $other))"/>
                      <li class="proof-row">
                        <div class="proof-row__top">
                          <span class="proof-row__label">
                            <xsl:value-of select="normalize-space($row/@label)"/>
                          </span>
                          <span class="proof-row__verdict">
                            <xsl:value-of select="if ($other gt $ts) then concat(format-number($other div $ts, '0.0#'), '× faster') else concat(format-number($ts div $other, '0.0#'), '× slower')"/>
                          </span>
                        </div>
                        <div class="proof-row__bars">
                          <div class="proof-bar-line">
                            <span class="proof-bar-track">
                              <span class="proof-bar proof-bar--ts" style="width: {format-number(max((($ts div $maxv) * 100, 4)), '0.##')}%"/>
                            </span>
                            <span class="proof-bar-val proof-bar-val--ts"><xsl:value-of select="format-number($ts, '0.0#')"/> ms</span>
                          </div>
                          <div class="proof-bar-line">
                            <span class="proof-bar-track">
                              <span class="proof-bar proof-bar--other" style="width: {format-number(max((($other div $maxv) * 100, 4)), '0.##')}%"/>
                            </span>
                            <span class="proof-bar-val"><xsl:value-of select="format-number($other, '0.0#')"/> ms</span>
                          </div>
                        </div>
                      </li>
                    </xsl:if>
                  </xsl:for-each>
                </ul>
                <div class="proof-panel__foot">
                  <span class="zine-console-meta">
                    <span class="zine-console-cond">Linux x64 (4-core Xeon) · median warm call · </span>
                    <a class="zine-console-sha" href="https://github.com/tinyactors-dev/tinyactors/tree/{$commit}/tinyscript/bench">
                      <xsl:text>reproduce @ </xsl:text>
                      <xsl:value-of select="$sha"/>
                    </a>
                  </span>
                  <a class="proof-card__link" href="#wasm-aot">See all 7 libraries ↓</a>
                </div>
              </div>
              <div class="proof-panel" id="zine-panel-memory" role="tabpanel" aria-labelledby="zine-tab-memory" hidden="hidden">
                <div class="proof-panel__head">
                  <span class="proof-panel__title">Resident per-session and bundle memory</span>
                </div>
                <ul class="proof-rows" role="list">
                  <li class="proof-row">
                    <div class="proof-row__top">
                      <span class="proof-row__label">tinyscript idle session (caller buffer)</span>
                      <span class="proof-row__verdict">~1 KB</span>
                    </div>
                    <div class="proof-bar-line">
                      <span class="proof-bar-track">
                        <span class="proof-bar proof-bar--ts" style="width: 3%"/>
                      </span>
                      <span class="proof-bar-val proof-bar-val--ts">650–1,800 B</span>
                    </div>
                  </li>
                  <li class="proof-row">
                    <div class="proof-row__top">
                      <span class="proof-row__label">Shared prepared image (read-only)</span>
                      <span class="proof-row__verdict">37 KB</span>
                    </div>
                    <div class="proof-bar-line">
                      <span class="proof-bar-track">
                        <span class="proof-bar proof-bar--ts" style="width: 7%"/>
                      </span>
                      <span class="proof-bar-val proof-bar-val--ts">37 KB</span>
                    </div>
                  </li>
                  <li class="proof-row">
                    <div class="proof-row__top">
                      <span class="proof-row__label">djs WebAssembly sandbox</span>
                      <span class="proof-row__verdict">512 KB</span>
                    </div>
                    <div class="proof-bar-line">
                      <span class="proof-bar-track">
                        <span class="proof-bar proof-bar--other" style="width: 50%"/>
                      </span>
                      <span class="proof-bar-val">512 KB</span>
                    </div>
                  </li>
                  <li class="proof-row">
                    <div class="proof-row__top">
                      <span class="proof-row__label">Full WASM runtime (with eval, gzipped)</span>
                      <span class="proof-row__verdict">1.05 MB</span>
                    </div>
                    <div class="proof-bar-line">
                      <span class="proof-bar-track">
                        <span class="proof-bar proof-bar--other" style="width: 100%"/>
                      </span>
                      <span class="proof-bar-val">1.05 MB</span>
                    </div>
                  </li>
                </ul>
                <div class="proof-panel__foot">
                  <span class="zine-console-meta">
                    <span class="zine-console-cond">Measured on C11 &amp; WASM builds · </span>
                    <a class="zine-console-sha" href="https://github.com/tinyactors-dev/tinyactors/commit/{$commit}">
                      <xsl:value-of select="$sha"/>
                    </a>
                  </span>
                  <a class="proof-card__link" href="/architecture/">Read the memory model →</a>
                </div>
              </div>
              <div class="proof-panel" id="zine-panel-t262" role="tabpanel" aria-labelledby="zine-tab-t262" hidden="hidden">
                <div class="proof-panel__head">
                  <span class="proof-panel__title">In-scope strict-mode test262 + WASM parity</span>
                </div>
                <ul class="proof-rows" role="list">
                  <xsl:for-each select="$t262-data/b:row[@id = ('in-scope', 'in-scope-language', 'in-scope-built-ins')], $parity-data/b:row[@id = 'test262-parity']">
                    <xsl:variable name="done" select="xs:integer(@done)"/>
                    <xsl:variable name="of" select="xs:integer(@of)"/>
                    <xsl:variable name="pct" select="if ($of gt 0) then ($done * 100.0) div $of else 0"/>
                    <li class="proof-row">
                      <div class="proof-row__top">
                        <span class="proof-row__label">
                          <xsl:value-of select="normalize-space(@label)"/>
                        </span>
                        <span class="proof-row__verdict"><xsl:value-of select="format-number($pct, '0.0#')"/>%</span>
                      </div>
                      <div class="proof-bar-line">
                        <span class="proof-bar-track">
                          <span class="proof-bar proof-bar--ts" style="width: {format-number($pct, '0.##')}%"/>
                        </span>
                        <span class="proof-bar-val"><xsl:value-of select="format-number($done, '#,##0')"/> / <xsl:value-of select="format-number($of, '#,##0')"/></span>
                      </div>
                    </li>
                  </xsl:for-each>
                </ul>
                <div class="proof-panel__foot">
                  <span class="zine-console-meta">
                    <span class="zine-console-cond">Strict-mode test262 · </span>
                    <a class="zine-console-sha" href="https://github.com/tinyactors-dev/tinyactors/blob/{$commit}/tinyscript/test262/expected-failures.txt">
                      <xsl:value-of select="$sha"/>
                    </a>
                  </span>
                  <a class="proof-card__link" href="/compatibility/">Browse all test262 →</a>
                </div>
              </div>
            </ta-tabs>
          </div>
        </div>
      </div>
    </section>
    <xsl:if test="exists(s:latest-post)">
      <div class="zine-latest">
        <xsl:apply-templates select="s:latest-post"/>
      </div>
    </xsl:if>
  </xsl:template>
  <xsl:template xmlns:b="https://www.tinyactors.dev/ns/bars" match="s:exhibit[ancestor::s:page[@id = 'preview-home']]">
    <div class="zine-stage" data-exhibit="{@kind}" data-title="{@title}">
      <noscript>
        <p class="zine-stage__fallback">
          <xsl:apply-templates select="s:p/node()"/>
        </p>
      </noscript>
    </div>
  </xsl:template>
  <xsl:template xmlns:b="https://www.tinyactors.dev/ns/bars" match="s:section[parent::s:page[@id = 'preview-home']]" exclude-result-prefixes="b">
    <xsl:variable name="t262-data" select="doc(resolve-uri('../data/test262.xml', base-uri($site)))/b:progress"/>
    <xsl:variable name="t262-in-scope" select="$t262-data/b:row[@id = 'in-scope'][1]"/>
    <xsl:choose>
      <xsl:when test="@id = 'fuel'">
        <xsl:variable name="cards" select="../s:section[@id = ('fuel', 'concurrency', 'effects', 'wasm-aot')]"/>
        <section id="guarantees" class="section zine-band zine-band--vellum zine-guarantees" aria-labelledby="guarantees-heading">
          <div class="wrap">
            <header class="zine-guarantees__head">
              <div class="zine-guarantees__head-copy">
                <h2 id="guarantees-heading">Four guarantees, live</h2>
                <p class="zine-guarantees__sub">Switch the baseline to compare every exhibit against another runtime.</p>
              </div>
              <div class="zine-comp-picker" role="group" aria-label="Compare tinyscript against">
                <span class="zine-comp-picker__label">Compare vs</span>
                <div class="zine-comp-picker__pills">
                  <button type="button" class="zine-comp-pill is-active" data-competitor-choice="quickjs-wasi" aria-pressed="true">quickjs-wasi</button>
                  <button type="button" class="zine-comp-pill" data-competitor-choice="djs" aria-pressed="false">djs</button>
                  <button type="button" class="zine-comp-pill" data-competitor-choice="isolates" aria-pressed="false">V8 isolates</button>
                  <button type="button" class="zine-comp-pill" data-competitor-choice="quickjs-ng" aria-pressed="false">QuickJS-ng</button>
                </div>
              </div>
            </header>
            <div class="zine-guarantees__layout">
              <nav class="zine-rail" aria-label="Four guarantees">
                <span class="zine-rail__progress" aria-hidden="true">
                  <span class="zine-rail__progress-fill"/>
                </span>
                <a class="zine-rail__link is-active" href="#fuel" data-rail-target="fuel">
                  <span class="zine-rail__num">01</span>
                  <span class="zine-rail__label">~1 KB &amp; offload</span>
                </a>
                <a class="zine-rail__link" href="#concurrency" data-rail-target="concurrency">
                  <span class="zine-rail__num">02</span>
                  <span class="zine-rail__label">Host event loop</span>
                </a>
                <a class="zine-rail__link" href="#effects" data-rail-target="effects">
                  <span class="zine-rail__num">03</span>
                  <span class="zine-rail__label">Zero ambient I/O</span>
                </a>
                <a class="zine-rail__link" href="#wasm-aot" data-rail-target="wasm-aot">
                  <span class="zine-rail__num">04</span>
                  <span class="zine-rail__label">WASM &amp; bytecode</span>
                </a>
              </nav>
              <div class="zine-cards">
                <xsl:for-each select="$cards">
                  <article id="{@id}" class="zine-card zine-card--stage zine-reveal" data-spotlight="" aria-labelledby="{@id}-heading">
                    <div class="zine-card__left">
                      <h3 id="{@id}-heading" class="zine-card__title">
                        <a class="section__anchor" href="#{@id}">
                          <xsl:apply-templates select="s:heading/node()"/>
                        </a>
                      </h3>
                      <div class="zine-card__prose">
                        <xsl:apply-templates select="s:p"/>
                      </div>
                      <xsl:if test="exists(s:code)">
                        <div class="zine-card__code">
                          <xsl:apply-templates select="s:code"/>
                        </div>
                      </xsl:if>
                      <xsl:for-each select="s:actions/s:action[1]">
                        <a class="zine-card__link" href="{f:href(., '')}">
                          <xsl:apply-templates select="." mode="text"/>
                          <span aria-hidden="true"> →</span>
                        </a>
                      </xsl:for-each>
                    </div>
                    <div class="zine-card__right">
                      <xsl:apply-templates select="s:exhibit | s:table | s:exchange | s:comparison | s:progress"/>
                    </div>
                  </article>
                </xsl:for-each>
              </div>
            </div>
          </div>
        </section>
      </xsl:when>
      <xsl:when test="@id = ('concurrency', 'effects', 'wasm-aot')"/>
      <xsl:when test="@id = 'start'">
        <section id="{@id}" class="section zine-band zine-band--yellow zine-closing-band zine-reveal" aria-labelledby="{@id}-heading">
          <div class="wrap zine-closing-band__inner">
            <div class="zine-closing-band__copy">
              <h2 id="{@id}-heading">
                <a class="section__anchor" href="#{@id}">
                  <xsl:apply-templates select="s:heading/node()"/>
                </a>
              </h2>
              <xsl:apply-templates select="s:p"/>
            </div>
            <div class="zine-closing-band__right">
              <div class="zine-closing-band__actions">
                <xsl:apply-templates select="s:actions"/>
              </div>
            </div>
          </div>
        </section>
      </xsl:when>
      <xsl:when test="exists(s:playground)">
        <section id="{@id}" class="section home-section home-section--chess zine-band zine-band--pine zine-reveal" aria-labelledby="{@id}-heading">
          <div class="wrap">
            <div class="home-band__head">
              <header class="section__head">
                <h2 id="{@id}-heading">
                  <a class="section__anchor" href="#{@id}">
                    <xsl:apply-templates select="s:heading/node()"/>
                  </a>
                </h2>
              </header>
              <div class="home-band__intro">
                <xsl:apply-templates select="s:p, s:actions"/>
              </div>
            </div>
            <div class="section__body">
              <xsl:apply-templates select="s:playground"/>
            </div>
          </div>
        </section>
      </xsl:when>
      <xsl:when test="count(s:progress) gt 1">
        <section id="{@id}" class="section home-section home-section--conformance zine-band zine-band--ink zine-reveal" data-bars-static-numbers="true" data-bars-fast="true" aria-labelledby="{@id}-heading">
          <div class="wrap">
            <div class="zine-conf-head">
              <div class="zine-conf-head__stat">
                <div class="zine-conf-giant"><xsl:value-of select="format-number((xs:double($t262-in-scope/@done) * 100) div xs:double($t262-in-scope/@of), '0.0')"/>%</div>
                <p class="zine-conf-sub">All in-scope strict test262 · zero feature skips</p>
              </div>
              <div class="zine-conf-head__copy">
                <h2 id="{@id}-heading">
                  <a class="section__anchor" href="#{@id}">
                    <xsl:apply-templates select="s:heading/node()"/>
                  </a>
                </h2>
                <xsl:apply-templates select="s:p"/>
                <xsl:apply-templates select="s:actions"/>
              </div>
            </div>
            <div class="conformance-grid">
              <xsl:for-each select="s:progress">
                <div class="conformance-card{if (position() = 1) then ' conformance-card--lead' else ' conformance-card--peer'}">
                  <div class="conformance-card__head">
                    <span class="conformance-card__name">
                      <xsl:value-of select="if (contains(@src, 'quickjs-wasi')) then 'quickjs-wasi' else if (contains(@src, 'djs')) then 'djs' else 'tinyscript'"/>
                    </span>
                    <span class="conformance-card__meta">
                      <xsl:value-of select="if (contains(@src, 'quickjs-wasi')) then 'QuickJS-ng v0.18.0' else if (contains(@src, 'djs')) then 'Rust / WASM 0.3.1' else 'C11 / WASM'"/>
                    </span>
                  </div>
                  <xsl:apply-templates select="."/>
                </div>
              </xsl:for-each>
            </div>
          </div>
        </section>
      </xsl:when>
      <xsl:when test="@id = 'fit'">
        <section id="{@id}" class="section home-section zine-band zine-band--vellum zine-fit zine-reveal" aria-labelledby="{@id}-heading">
          <div class="wrap">
            <div class="zine-fit__top">
              <h2 id="{@id}-heading">
                <a class="section__anchor" href="#{@id}">
                  <xsl:apply-templates select="s:heading/node()"/>
                </a>
              </h2>
              <xsl:apply-templates select="s:actions"/>
            </div>
            <div class="zine-fit__grid">
              <div class="zine-fit__col zine-fit__col--yes">
                <h3 class="zine-fit__colhead">
                  <xsl:apply-templates select="s:p[1]/node()"/>
                </h3>
                <xsl:apply-templates select="s:list[1]"/>
              </div>
              <div class="zine-fit__col zine-fit__col--no">
                <h3 class="zine-fit__colhead">
                  <xsl:apply-templates select="s:p[2]/node()"/>
                </h3>
                <xsl:apply-templates select="s:list[2]"/>
              </div>
            </div>
          </div>
        </section>
      </xsl:when>
      <xsl:when test="exists(s:list)">
        <section id="{@id}" class="section home-section home-section--faq zine-band zine-band--sand zine-reveal" aria-labelledby="{@id}-heading">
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
      </xsl:when>
      <xsl:otherwise>
        <section id="{@id}" class="section home-section home-section--editorial zine-band zine-band--vellum zine-reveal" aria-labelledby="{@id}-heading">
          <div class="wrap">
            <div class="home-editorial">
              <div class="home-editorial__head">
                <header class="section__head">
                  <h2 id="{@id}-heading">
                    <a class="section__anchor" href="#{@id}">
                      <xsl:apply-templates select="s:heading/node()"/>
                    </a>
                  </h2>
                </header>
                <xsl:apply-templates select="s:actions"/>
              </div>
              <div class="home-editorial__copy">
                <xsl:apply-templates select="* except (s:heading | s:actions)"/>
              </div>
            </div>
          </div>
        </section>
      </xsl:otherwise>
    </xsl:choose>
  </xsl:template>
  <xsl:template xmlns:b="https://www.tinyactors.dev/ns/bars" match="s:comparison[ancestor::s:page[@id = 'preview-home']]" exclude-result-prefixes="b">
    <xsl:variable name="data" select="f:bar-data(.)"/>
    <xsl:variable name="names" select="$data/b:competitor ! string()"/>
    <xsl:variable name="lower" select="$data/@better = 'lower'"/>
    <xsl:variable name="is-time" select="$data/@measure = 'time'"/>
    <figure class="comparison zine-comparison">
      <ul class="comparison__legend zine-comparison__legend" role="list">
        <xsl:for-each select="$names">
          <li class="comparison__key comparison__key--{position()}">
            <xsl:value-of select="."/>
          </li>
        </xsl:for-each>
      </ul>
      <ul class="comparison__rows zine-comparison__rows" role="list">
        <xsl:for-each select="f:bar-rows(.)">
          <xsl:variable name="values" select="b:value ! xs:double(.)"/>
          <xsl:variable name="max" select="max($values)"/>
          <xsl:variable name="change" select="1 - $values[1] div $values[2]"/>
          <xsl:variable name="wins" select="if ($lower) then $values[1] le $values[2] else $values[1] ge $values[2]"/>
          <xsl:variable name="times" select="$values[2] div $values[1]"/>
          <xsl:variable name="verdict" select="if ($is-time) then (if ($times ge 1.04) then concat(format-number($times, '0.0'), '× faster') else if ($times le 0.96) then concat(format-number(1 div $times, '0.0'), '× slower') else 'matched') else if ($lower) then concat(f:percent(abs($change)), if ($change ge 0) then ' fewer' else ' more') else concat(f:percent(abs($change)), if ($change le 0) then ' higher' else ' lower')"/>
          <li class="comparison__row zine-comparison__row{if ($wins) then '' else ' comparison__row--lost'}">
            <div class="zine-comparison__head">
              <span class="comparison__label">
                <xsl:value-of select="@label"/>
              </span>
              <span class="comparison__verdict">
                <xsl:value-of select="if ($verdict = 'matched') then concat('matches ', $names[2]) else concat($verdict, ' vs ', $names[2])"/>
              </span>
            </div>
            <div class="comparison__bars zine-comparison__bars">
              <xsl:for-each select="$values">
                <xsl:variable name="i" select="position()"/>
                <div class="zine-comparison__lane">
                  <span class="zine-comparison__track">
                    <span class="comparison__bar comparison__bar--{$i}" style="width: {format-number(max((100 * . div $max, 3)), '0.##')}%" role="img" aria-label="{$names[$i]}: {format-number(., '0.0#')}{if ($is-time) then ' ms' else ''}"/>
                  </span>
                  <span class="zine-comparison__val{if ($i = 1) then ' zine-comparison__val--lead' else ''}">
                    <xsl:value-of select="concat(format-number(., '0.0#'), if ($is-time) then ' ms' else '')"/>
                  </span>
                </div>
              </xsl:for-each>
            </div>
          </li>
        </xsl:for-each>
      </ul>
      <figcaption class="comparison__caption">
        <xsl:apply-templates select="s:caption/node()"/>
      </figcaption>
    </figure>
  </xsl:template>
  <xsl:template match="s:section[@id = 'what' and parent::s:page[starts-with(@id, 'compare-')]]">
    <xsl:variable name="comp" select="$compared[@id = substring-after(current()/../@id, 'compare-')]"/>
    <xsl:variable name="accent" select="($comp/@accent, '#2bb673')[1]"/>
    <section id="what" class="compare-band compare-band--competitor compare-page" aria-labelledby="what-heading" style="--compare-accent: {$accent}">
      <div class="wrap">
        <div class="compare-head compare-reveal">
          <h2 id="what-heading">
            <xsl:apply-templates select="s:heading/node()"/>
          </h2>
          <xsl:if test="s:problem">
            <p class="compare-thesis">
              <xsl:apply-templates select="s:problem[1]/node()"/>
            </p>
          </xsl:if>
        </div>
        <div class="compare-profile">
          <div class="compare-prose compare-reveal">
            <xsl:for-each select="s:passage | s:p">
              <p>
                <xsl:apply-templates select="node()"/>
              </p>
            </xsl:for-each>
          </div>
          <xsl:if test="s:claims">
            <aside class="compare-claims compare-reveal" aria-label="Sourced capabilities">
              <xsl:for-each select="s:claims/s:claim">
                <article class="compare-claim">
                  <h3 class="compare-claim__title">
                    <xsl:apply-templates select="s:statement/node()"/>
                  </h3>
                  <xsl:for-each select="s:p">
                    <p>
                      <xsl:apply-templates select="node()"/>
                    </p>
                  </xsl:for-each>
                  <div class="compare-claim__src">Source: <xsl:for-each select="s:source"><xsl:if test="position() > 1"> · </xsl:if><a href="{@href}"><xsl:apply-templates select="node()"/></a></xsl:for-each></div>
                </article>
              </xsl:for-each>
            </aside>
          </xsl:if>
        </div>
      </div>
    </section>
  </xsl:template>
  <xsl:template match="s:section[@id = 'differences' and parent::s:page[starts-with(@id, 'compare-')]]">
    <xsl:variable name="comp" select="$compared[@id = substring-after(current()/../@id, 'compare-')]"/>
    <xsl:variable name="accent" select="($comp/@accent, '#2bb673')[1]"/>
    <section id="differences" class="compare-band compare-band--sand compare-page" aria-labelledby="differences-heading" style="--compare-accent: {$accent}">
      <div class="wrap">
        <div class="compare-head compare-reveal">
          <h2 id="differences-heading">
            <xsl:apply-templates select="s:heading/node()"/>
          </h2>
          <xsl:if test="s:problem">
            <p class="compare-thesis">
              <xsl:apply-templates select="s:problem[1]/node()"/>
            </p>
          </xsl:if>
        </div>
        <xsl:apply-templates select="s:exhibit"/>
        <xsl:for-each select="s:table">
          <div class="compare-matrix compare-reveal">
            <xsl:apply-templates select="."/>
          </div>
        </xsl:for-each>
        <xsl:if test="s:diptych">
          <div class="compare-diptychs">
            <xsl:apply-templates select="s:diptych"/>
          </div>
        </xsl:if>
        <xsl:if test="not(s:diptych) and (s:passage or s:p)">
          <div class="compare-prose compare-reveal" style="margin-bottom: 2rem;">
            <xsl:for-each select="s:passage | s:p">
              <p>
                <xsl:apply-templates select="node()"/>
              </p>
            </xsl:for-each>
          </div>
        </xsl:if>
        <xsl:apply-templates select="s:comparison | s:progress"/>
      </div>
    </section>
  </xsl:template>
  <xsl:template match="s:section[@id = 'choose' and parent::s:page[starts-with(@id, 'compare-')]]">
    <xsl:variable name="comp" select="$compared[@id = substring-after(current()/../@id, 'compare-')]"/>
    <xsl:variable name="accent" select="($comp/@accent, '#2bb673')[1]"/>
    <section id="choose" class="compare-band compare-band--ink compare-page" aria-labelledby="choose-heading" style="--compare-accent: {$accent}">
      <div class="wrap">
        <div class="compare-head compare-head--ink compare-reveal">
          <h2 id="choose-heading">
            <xsl:apply-templates select="s:heading/node()"/>
          </h2>
          <xsl:if test="s:problem">
            <p class="compare-thesis compare-thesis--ink">
              <xsl:apply-templates select="s:problem[1]/node()"/>
            </p>
          </xsl:if>
        </div>
        <xsl:apply-templates select="s:verdict"/>
        <xsl:if test="not(s:verdict)">
          <xsl:apply-templates select="s:list | s:actions"/>
        </xsl:if>
        <nav class="compare-foot" aria-label="Compare navigation">
          <div class="compare-foot__slot compare-foot__slot--next">
            <a class="docs-pager__link docs-pager__link--next" href="/compare/">
              <span class="docs-pager__dir">All comparisons →</span>
              <span class="docs-pager__title">Compare all <xsl:value-of select="count($compared)"/> engines</span>
            </a>
          </div>
        </nav>
      </div>
    </section>
  </xsl:template>
  <xsl:template match="s:exhibit">
    <div class="compare-lab compare-reveal" id="lab" data-exhibit="{@kind}" data-title="{@title}">
      <xsl:if test="s:p">
        <p class="compare-lab__caption" style="padding: 1rem 1.25rem;">
          <xsl:apply-templates select="s:p/node()"/>
        </p>
      </xsl:if>
    </div>
  </xsl:template>
  <xsl:template match="s:diptych">
    <article class="compare-diptych compare-reveal" data-spotlight="">
      <div class="compare-diptych__head">
        <h3>
          <xsl:apply-templates select="s:heading/node()"/>
        </h3>
        <xsl:if test="s:source">
          <span class="compare-diptych__src">Sources: <xsl:for-each select="s:source"><xsl:if test="position() > 1"> · </xsl:if><a href="{@href}"><xsl:apply-templates select="node()"/></a></xsl:for-each></span>
        </xsl:if>
      </div>
      <div class="compare-diptych__cols">
        <xsl:for-each select="s:side">
          <div class="compare-diptych__col {if (@of = 'tinyscript') then 'compare-diptych__col--ts' else ''}">
            <span class="compare-diptych__who">
              <xsl:value-of select="@label"/>
            </span>
            <xsl:for-each select="s:p">
              <p>
                <xsl:apply-templates select="node()"/>
              </p>
            </xsl:for-each>
          </div>
        </xsl:for-each>
      </div>
    </article>
  </xsl:template>
  <xsl:template match="s:verdict">
    <div class="compare-verdict-grid">
      <xsl:for-each select="s:when">
        <div class="compare-verdict-card {if (@of = 'tinyscript') then 'compare-verdict-card--ts' else 'compare-verdict-card--comp'} compare-reveal" data-spotlight="" data-tilt="">
          <h3>
            <xsl:apply-templates select="s:heading/node()"/>
          </h3>
          <ul class="compare-verdict-list">
            <xsl:for-each select="s:item">
              <li>
                <xsl:apply-templates select="node()"/>
              </li>
            </xsl:for-each>
          </ul>
          <xsl:for-each select="s:action">
            <div class="compare-verdict-cta">
              <xsl:variable name="href" select="f:href(.)"/>
              <a class="compare-btn {if (../@of = 'tinyscript') then 'compare-btn--yellow' else 'compare-btn--ghost'}" href="{$href}"><xsl:apply-templates select="node()"/> →</a>
            </div>
          </xsl:for-each>
        </div>
      </xsl:for-each>
    </div>
  </xsl:template>
</xsl:stylesheet>
