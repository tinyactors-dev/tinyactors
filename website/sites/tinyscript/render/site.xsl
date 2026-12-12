<!--
  tinyscript.tinyactors.dev's own templates over the site kit's stylesheet
  (website/kit/render/site.xsl, which says what it writes): the reference,
  made from tinyscript's specification at the commit site.xml's <spec>
  pins, and the analytics beacon. Run as the kit's, with the
  specification (mise/site.rb reads it from git):

    sxml transform -\-result-directory=build/site -\-param=spec=file:///.../tinyscript.xml render/site.xsl content/site.xml
--><xsl:stylesheet xmlns:h="http://www.w3.org/1999/xhtml" xmlns:xsl="http://www.w3.org/1999/XSL/Transform" xmlns:xs="http://www.w3.org/2001/XMLSchema" xmlns:s="https://www.tinyactors.dev/ns/site" xmlns:f="https://www.tinyactors.dev/ns/site/functions" xmlns:r="https://www.tinyactors.dev/ns/research" xmlns:ps="https://tinyscript.tinyactors.dev/ns/psychoscript-support" xmlns:p="https://www.tinyactors.dev/ns/tinyscript/host-protocol" xmlns:c="https://tinyscript.tinyactors.dev/ns/compatibility" xmlns:a="https://www.tinyactors.dev/ns/tinyscript/api" xmlns:sm="https://tinyscript.tinyactors.dev/ns/session-memory" xmlns:map="http://www.w3.org/2005/xpath-functions/map" xmlns:ls="https://tinyscript.tinyactors.dev/ns/language-support" xmlns:rr="https://tinyscript.tinyactors.dev/ns/round-robin" xmlns:b="https://www.tinyactors.dev/ns/bars" version="4.0" expand-text="yes" exclude-result-prefixes="xs s f r ps p c a sm map h ls rr b">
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
  <xsl:param name="api" as="xs:string"/>
  <xsl:variable name="api-spec" select="doc($api)/a:api"/>
  <xsl:param name="cli" as="xs:string"/>
  <xsl:variable name="cli-spec" select="if (normalize-space($cli) != '') then doc($cli)/cli else ()"/>
  <xsl:param name="session-memory" as="xs:string"/>
  <xsl:variable name="session-memory-doc" select="doc($session-memory)/sm:session-memory"/>
  <xsl:param name="round-robin" as="xs:string"/>
  <xsl:variable name="round-robin-doc" select="doc($round-robin)/rr:round-robin"/>
  <xsl:param name="compatibility" as="xs:string" required="yes"/>
  <xsl:param name="language-support" as="xs:string" required="yes"/>
  <xsl:variable name="compat" select="doc($compatibility)/c:compatibility"/>
  <xsl:variable name="lang-support" select="doc($language-support)/ls:language-support"/>
  <xsl:variable name="proto" select="doc($protocol)/p:host-protocol"/>
  <!-- A file of tinyscript at the pinned commit. -->
  <xsl:function name="f:spec-href" as="xs:string">
    <xsl:param name="path" as="xs:string"/>
    <xsl:sequence select="$site/s:spec/@repository || '/blob/' || $commit || '/tinyscript/' || $path"/>
  </xsl:function>
  <!-- The feature areas, in the order the reference lists them, each with
       the name its page has. An area the specification has and this list
       does not stops the build. -->
  <xsl:variable name="areas" as="map(xs:string, xs:string)" select="map:merge((       map:entry('language', 'Language'),       map:entry('statements', 'Statements and declarations'),       map:entry('expressions', 'Expressions'),       map:entry('operators', 'Operators'),       map:entry('built-in', 'Built-in objects'),       map:entry('web-platform', 'Web platform APIs'),       map:entry('TypeScript', 'TypeScript')), map{'duplicates': 'reject'})"/>
  <xsl:variable name="area-order" as="xs:string*" select="('language', 'statements', 'expressions', 'operators', 'built-in', 'TypeScript')"/>
  <xsl:variable name="statuses" as="xs:string*" select="('implemented', 'partial', 'planned', 'excluded')"/>
  <xsl:function name="f:page-area" as="xs:string">
    <xsl:param name="area" as="xs:string"/>
    <xsl:sequence select="if ($area = 'web-platform') then 'built-in' else $area"/>
  </xsl:function>
  <xsl:function name="f:area-id" as="xs:string">
    <xsl:param name="area" as="xs:string"/>
    <xsl:sequence select="'reference-' || lower-case(f:page-area($area))"/>
  </xsl:function>
  <!-- The reference: an index of the areas, then a page for each, every
       feature with its status, what works and its tests. -->
  <xsl:function name="f:site-pages" as="element(s:page)*">
    <xsl:for-each select="distinct-values($features/@area)[not(. = ($area-order, 'web-platform'))]">
      <xsl:message terminate="yes">tinyscript: the specification has the feature area "{.}", which render/site.xsl does not list</xsl:message>
    </xsl:for-each>
    <s:page id="reference" path="/reference/">
      <s:title>Language support</s:title>
      <s:description>Live ECMAScript (ES2026 strict mode), ECMA-402 Intl, Web Platform API and TypeScript support in tinyscript.</s:description>
      <s:purpose kind="reference" for="script-author embedder" answers="script-author.coverage script-author.look-up embedder.subset"/>
      <s:reference>
        <s:headline>Language support</s:headline>
        <s:p>tinyscript passes <s:fact ref="test262.tinyscript.in-scope.done"/> of <s:fact ref="test262.tinyscript.in-scope.of"/> (<s:fact ref="test262.tinyscript.in-scope.pct"/>) in-scope strict-mode ES2026 test262 tests with zero failures, all <s:fact ref="test262.tinyscript.intl402.done"/> ECMA-402 Intl tests with zero bundled ICU, 21 Web Platform globals, and direct TypeScript compilation. <s:link to="compatibility">Run any test live in the explorer</s:link>.</s:p>
        <s:table>
          <s:caption>Support by area, measured from test262, Web Platform tests and TypeScript CLI cases.</s:caption>
          <s:head>
            <s:cell>Area</s:cell>
            <s:cell>Entries</s:cell>
            <s:cell>Passing / supported</s:cell>
            <s:cell>Partial</s:cell>
            <s:cell>Excluded</s:cell>
          </s:head>
          <xsl:for-each select="$lang-support/ls:area">
            <s:row>
              <s:cell>
                <s:link to="reference-{@id}">{@title}</s:link>
              </s:cell>
              <s:cell>{count(ls:group/ls:item)}</s:cell>
              <s:cell>{count(ls:group/ls:item[@status = ('passing', 'supported')])}</s:cell>
              <s:cell>{count(ls:group/ls:item[@status = 'partial'])}</s:cell>
              <s:cell>{count(ls:group/ls:item[@status = 'excluded'])}</s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
        <s:list>
          <xsl:for-each select="$lang-support/ls:exclusions/ls:item">
            <s:item>
              <s:text><s:strong>{@name} ({@category})</s:strong>: {normalize-space(.)}</s:text>
            </s:item>
          </xsl:for-each>
        </s:list>
      </s:reference>
    </s:page>
    <xsl:for-each select="$lang-support/ls:area">
      <xsl:variable name="area-el" select="."/>
      <s:page id="reference-{@id}" path="/reference/{@id}/">
        <s:title>{@title} · Language support</s:title>
        <s:description>{normalize-space(ls:lead)}</s:description>
        <s:purpose kind="reference" for="script-author embedder" answers="script-author.coverage"/>
        <s:reference>
          <s:headline>{@title}</s:headline>
          <s:p>{normalize-space(ls:lead)} Back to <s:link to="reference">all language areas</s:link> or <s:link to="compatibility">run tests live in the explorer</s:link>.</s:p>
          <s:table>
            <s:caption>{@title} support measured at tinyscript commit <s:code>{substring($lang-support/@tinyscript-commit, 1, 8)}</s:code>.</s:caption>
            <s:head>
              <s:cell>Feature</s:cell>
              <s:cell>Status</s:cell>
              <s:cell>Details</s:cell>
            </s:head>
            <xsl:for-each select="ls:group/ls:item">
              <s:row>
                <s:cell>{@name}</s:cell>
                <s:cell>{@status}</s:cell>
                <s:cell>{normalize-space(.)}</s:cell>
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
      <s:description>When to choose djs, Psychoscript, quickjs-wasi, V8 isolates, scriptc, Duktape, AssemblyScript Hermes or Ibex instead of tinyscript.</s:description>
      <s:purpose kind="reference" for="embedder agent-builder platform" answers="embedder.compare embedder.why-not-quickjs agent-builder.isolates platform.native"/>
      <s:reference>
        <s:headline>Compare engines</s:headline>
        <s:p>Every engine below owns a real job. Pick the one that fits yours to see where it beats tinyscript and where the tradeoffs split, researched {format-date(xs:date(doc($research)/r:research/@date), '[D] [MNn] [Y]')}.</s:p>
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
            <s:text><s:code>{string-join(sort($ts-only-globals/@name ! string(.)), ', ')}</s:code>. See <s:link to="reference-built-in">Built-in objects</s:link> for tinyscript's current status on each.</s:text>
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
    <s:page id="docs-api" path="/docs/api/">
      <s:title>C API reference · tinyscript</s:title>
      <s:description>C11 embedding API reference for include/tinyscript.h and datamodel/datamodel.h: 5 lifecycle objects, {count($api-spec/a:operations/a:operation)} operations, status codes and structs.</s:description>
      <s:purpose kind="reference" for="embedder agent-builder platform" answers="embedder.embed embedder.bounds embedder.snapshot"/>
      <s:hero>
        <s:headline>C embedding API reference</s:headline>
        <s:lede>Complete reference for include/tinyscript.h and datamodel/datamodel.h. Every function takes at most three parameters and allocates nothing on its own.</s:lede>
        <s:actions>
          <s:action to="docs-embedding">Embedding guide</s:action>
          <s:action to="docs-api" section="session">Session operations</s:action>
          <s:action to="docs-api" section="enums">Status codes</s:action>
        </s:actions>
      </s:hero>
      <s:section id="objects">
        <s:heading>Objects and threading</s:heading>
        <s:p>Five opaque handles define the entire embedding surface. Programs are immutable and shared; engines and sessions serialize calls one at a time; compilers stay separate so runtime-only hosts link no compiler.</s:p>
        <s:table>
          <s:caption>Lifecycle handles and threading contracts.</s:caption>
          <s:head>
            <s:cell>Object</s:cell>
            <s:cell>C type</s:cell>
            <s:cell>Threading</s:cell>
            <s:cell>Lifecycle</s:cell>
            <s:cell>Role</s:cell>
          </s:head>
          <xsl:for-each select="$api-spec/a:objects/a:object">
            <s:row>
              <s:cell>{@name}</s:cell>
              <s:cell>
                <s:code>{@type}</s:code>
              </s:cell>
              <s:cell>{@threading}</s:cell>
              <s:cell>
                <s:code>{@opens}{if (@closes) then ' → ' || @closes else ''}</s:code>
              </s:cell>
              <s:cell>
                <xsl:apply-templates select="node()" mode="h-to-s"/>
              </s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
      </s:section>
      <xsl:variable name="ops-all" select="$api-spec/a:operations/a:operation"/>
      <xsl:variable name="ops-program" select="$ops-all[@receiver = 'program' or @name = 'ta_tinyscript_program_open']"/>
      <xsl:variable name="ops-engine" select="$ops-all[@receiver = 'engine' or @name = 'ta_tinyscript_engine_open']"/>
      <xsl:variable name="ops-session" select="$ops-all[@receiver = 'session' or @name = ('ta_tinyscript_session_open', 'ta_tinyscript_session_reload')]"/>
      <xsl:variable name="ops-compiler" select="$ops-all[@receiver = ('compiler', 'compilation') or @name = ('ta_tinyscript_compile', 'ta_tinyscript_compiler_init', 'ta_tinyscript_compile_begin', 'ta_tinyscript_merge', 'ta_tinyscript_runtime_image')]"/>
      <xsl:variable name="ops-datamodel" select="$ops-all[starts-with(@name, 'ta_tinyscript_datamodel_')]"/>
      <xsl:variable name="ops-utilities" select="$ops-all[not(@name = ($ops-program/@name, $ops-engine/@name, $ops-session/@name, $ops-compiler/@name, $ops-datamodel/@name))]"/>
      <s:section id="program">
        <s:heading>Program</s:heading>
        <s:p>Open a compiled .tsb image once, share it across any number of sessions and engines, or disassemble its bytecode.</s:p>
        <s:table>
          <s:caption>Program operations ({count($ops-program)}).</s:caption>
          <s:head>
            <s:cell>Function</s:cell>
            <s:cell>Tier</s:cell>
            <s:cell>Signature</s:cell>
            <s:cell>Summary</s:cell>
          </s:head>
          <xsl:for-each select="$ops-program">
            <s:row>
              <s:cell>
                <s:code>{@name}</s:code>
              </s:cell>
              <s:cell>{@tier}</s:cell>
              <s:cell>
                <s:code>{@returns} {@name}({string-join(a:param ! (@type || (if (ends-with(@type, '*')) then '' else ' ') || @name), ', ')})</s:code>
              </s:cell>
              <s:cell>
                <xsl:apply-templates select="a:summary/node()" mode="h-to-s"/>
              </s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
      </s:section>
      <s:section id="engine">
        <s:heading>Engine</s:heading>
        <s:p>Open an engine over caller-owned buffers for run stacks, host protocol packets and scratch space shared by sessions on one thread.</s:p>
        <s:table>
          <s:caption>Engine operations ({count($ops-engine)}).</s:caption>
          <s:head>
            <s:cell>Function</s:cell>
            <s:cell>Tier</s:cell>
            <s:cell>Signature</s:cell>
            <s:cell>Summary</s:cell>
          </s:head>
          <xsl:for-each select="$ops-engine">
            <s:row>
              <s:cell>
                <s:code>{@name}</s:code>
              </s:cell>
              <s:cell>{@tier}</s:cell>
              <s:cell>
                <s:code>{@returns} {@name}({string-join(a:param ! (@type || (if (ends-with(@type, '*')) then '' else ' ') || @name), ', ')})</s:code>
              </s:cell>
              <s:cell>
                <xsl:apply-templates select="a:summary/node()" mode="h-to-s"/>
              </s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
      </s:section>
      <s:section id="session">
        <s:heading>Session</s:heading>
        <s:p>Start exported calls, step them under a fuel budget, exchange host protocol replies, collect memory and read or write CBOR values and globals.</s:p>
        <s:table>
          <s:caption>Session operations ({count($ops-session)}).</s:caption>
          <s:head>
            <s:cell>Function</s:cell>
            <s:cell>Tier</s:cell>
            <s:cell>Signature</s:cell>
            <s:cell>Summary</s:cell>
          </s:head>
          <xsl:for-each select="$ops-session">
            <s:row>
              <s:cell>
                <s:code>{@name}</s:code>
              </s:cell>
              <s:cell>{@tier}</s:cell>
              <s:cell>
                <s:code>{@returns} {@name}({string-join(a:param ! (@type || (if (ends-with(@type, '*')) then '' else ' ') || @name), ', ')})</s:code>
              </s:cell>
              <s:cell>
                <xsl:apply-templates select="a:summary/node()" mode="h-to-s"/>
              </s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
      </s:section>
      <s:section id="compiler">
        <s:heading>Compiler</s:heading>
        <s:p>Compile JavaScript and TypeScript to .tsb bytecode or WebAssembly ahead of time, check syntax, or stream multi-file imports via host protocol rounds.</s:p>
        <s:table>
          <s:caption>Compiler operations ({count($ops-compiler)}).</s:caption>
          <s:head>
            <s:cell>Function</s:cell>
            <s:cell>Tier</s:cell>
            <s:cell>Signature</s:cell>
            <s:cell>Summary</s:cell>
          </s:head>
          <xsl:for-each select="$ops-compiler">
            <s:row>
              <s:cell>
                <s:code>{@name}</s:code>
              </s:cell>
              <s:cell>{@tier}</s:cell>
              <s:cell>
                <s:code>{@returns} {@name}({string-join(a:param ! (@type || (if (ends-with(@type, '*')) then '' else ' ') || @name), ', ')})</s:code>
              </s:cell>
              <s:cell>
                <xsl:apply-templates select="a:summary/node()" mode="h-to-s"/>
              </s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
      </s:section>
      <s:section id="utilities">
        <s:heading>Utilities</s:heading>
        <s:p>Freestanding UTF-8, UTF-16 and CBOR helpers over caller buffers.</s:p>
        <s:table>
          <s:caption>Utility operations ({count($ops-utilities)}).</s:caption>
          <s:head>
            <s:cell>Function</s:cell>
            <s:cell>Tier</s:cell>
            <s:cell>Signature</s:cell>
            <s:cell>Summary</s:cell>
          </s:head>
          <xsl:for-each select="$ops-utilities">
            <s:row>
              <s:cell>
                <s:code>{@name}</s:code>
              </s:cell>
              <s:cell>{@tier}</s:cell>
              <s:cell>
                <s:code>{@returns} {@name}({string-join(a:param ! (@type || (if (ends-with(@type, '*')) then '' else ' ') || @name), ', ')})</s:code>
              </s:cell>
              <s:cell>
                <xsl:apply-templates select="a:summary/node()" mode="h-to-s"/>
              </s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
      </s:section>
      <s:section id="datamodel">
        <s:heading>Datamodel</s:heading>
        <s:p>Adapter for mounting tinyscript as an SCXML datamodel inside tinyactors-core via datamodel/datamodel.h. Standalone embedders can ignore this section.</s:p>
        <s:table>
          <s:caption>Datamodel operations ({count($ops-datamodel)}).</s:caption>
          <s:head>
            <s:cell>Function</s:cell>
            <s:cell>Tier</s:cell>
            <s:cell>Signature</s:cell>
            <s:cell>Summary</s:cell>
          </s:head>
          <xsl:for-each select="$ops-datamodel">
            <s:row>
              <s:cell>
                <s:code>{@name}</s:code>
              </s:cell>
              <s:cell>{@tier}</s:cell>
              <s:cell>
                <s:code>{@returns} {@name}({string-join(a:param ! (@type || (if (ends-with(@type, '*')) then '' else ' ') || @name), ', ')})</s:code>
              </s:cell>
              <s:cell>
                <xsl:apply-templates select="a:summary/node()" mode="h-to-s"/>
              </s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
      </s:section>
      <s:section id="enums">
        <s:heading>Status codes and enums</s:heading>
        <s:p>Exact enum constants, integer values and host protocol status meanings.</s:p>
        <xsl:for-each select="$api-spec/a:types/a:enum">
          <s:table>
            <s:caption>{@name}</s:caption>
            <s:head>
              <s:cell>Constant</s:cell>
              <s:cell>Value</s:cell>
              <s:cell>Meaning</s:cell>
            </s:head>
            <xsl:for-each select="a:constant">
              <xsl:variable name="ps" select="$proto/p:states/p:status[@c-name = current()/@name][1]"/>
              <s:row>
                <s:cell>
                  <s:code>{@name}</s:code>
                </s:cell>
                <s:cell>{@value}</s:cell>
                <s:cell>
                  <xsl:choose>
                    <xsl:when test="normalize-space(.) != ''">
                      <xsl:apply-templates select="node()" mode="h-to-s"/>
                    </xsl:when>
                    <xsl:when test="exists($ps)">
                      <xsl:apply-templates select="$ps/p:meaning/node()" mode="h-to-s"/>
                    </xsl:when>
                  </xsl:choose>
                </s:cell>
              </s:row>
            </xsl:for-each>
          </s:table>
        </xsl:for-each>
      </s:section>
      <s:section id="structs">
        <s:heading>Structs and request types</s:heading>
        <s:p>Caller-filled request structs, output structs and buffer views. Initialize request structs with C11 designated initializers so zero-filled fields take safe defaults.</s:p>
        <xsl:for-each select="$api-spec/a:types/a:record">
          <s:table>
            <s:caption>{@kind} {@name}</s:caption>
            <s:head>
              <s:cell>Field</s:cell>
              <s:cell>Type</s:cell>
              <s:cell>Meaning</s:cell>
            </s:head>
            <xsl:for-each select="a:field">
              <s:row>
                <s:cell>
                  <s:code>{@name}</s:code>
                </s:cell>
                <s:cell>
                  <s:code>{@type}</s:code>
                </s:cell>
                <s:cell>
                  <xsl:apply-templates select="node()" mode="h-to-s"/>
                </s:cell>
              </s:row>
            </xsl:for-each>
          </s:table>
        </xsl:for-each>
      </s:section>
    </s:page>
    <s:page id="docs-protocol" path="/docs/protocol/">
      <s:title>Host protocol · tinyscript</s:title>
      <s:description>Normative specification of tinyscript's host message boundary: frames, values, built-in methods, caller-owned buffers, state machine and conformance vectors.</s:description>
      <s:purpose kind="reference" for="embedder agent-builder platform" answers="embedder.embed embedder.no-io embedder.bounds embedder.snapshot agent-builder.sandbox"/>
      <s:hero>
        <s:headline>Host protocol</s:headline>
        <s:lede>One CBOR protocol carries every call between guest code and your host: sync requests, async requests, notifications, raw bytes and errors.</s:lede>
        <s:actions>
          <s:action to="docs-protocol" section="buffers">Read buffer rules</s:action>
          <s:action to="docs-protocol" section="conformance">Run conformance tests</s:action>
        </s:actions>
      </s:hero>
      <s:section id="frames">
        <s:heading>Request and reply frames</s:heading>
        <s:p>Definite-length CBOR arrays with frame kind 0 to 4 in slot 0.</s:p>
        <s:table>
          <s:caption>Host protocol frames ({$proto/@encoding}).</s:caption>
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
        <s:p>When a thrown reply carries a map, the engine reconstructs the named ECMAScript Error subclass, a WebIDL DOMException or an ordinary Error. Built-in classes: {string-join($proto/p:frames/p:error-mapping/p:class, ', ')}.</s:p>
        <s:list>
          <xsl:for-each select="$proto/p:frames/p:error-mapping/p:rule">
            <s:item>
              <s:text>{f:clean-spec-text(normalize-space(.))}</s:text>
            </s:item>
          </xsl:for-each>
        </s:list>
      </s:section>
      <xsl:if test="exists($proto/p:examples/p:interaction)">
        <s:section id="examples">
          <s:heading>Worked interactions</s:heading>
          <xsl:apply-templates select="$proto/p:examples/p:summary/node()" mode="h-to-s"/>
          <xsl:for-each select="$proto/p:examples/p:interaction">
            <s:p><s:strong>{p:title}</s:strong> (<s:code>{@pattern}</s:code>)</s:p>
            <xsl:apply-templates select="p:summary/node()" mode="h-to-s"/>
            <s:table>
              <s:caption>{p:title} sequence steps.</s:caption>
              <s:head>
                <s:cell>#</s:cell>
                <s:cell>Arrow</s:cell>
                <s:cell>Action / status</s:cell>
                <s:cell>CBOR payload</s:cell>
              </s:head>
              <xsl:for-each select="p:step">
                <s:row>
                  <s:cell>{position()}</s:cell>
                  <s:cell>
                    <s:code>{@from} → {@to}</s:code>
                  </s:cell>
                  <s:cell>{string-join((if (@call) then string(@call) else (), if (@status) then string(@status) else (), if (@method) then string(@method) else (), if (@note) then f:clean-spec-text(string(@note)) else ()), ' · ')}</s:cell>
                  <s:cell>{if (@payload) then string(@payload) else '—'}</s:cell>
                </s:row>
              </xsl:for-each>
            </s:table>
          </xsl:for-each>
        </s:section>
      </xsl:if>
      <s:section id="wire">
        <s:heading>Wire encoding and values</s:heading>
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
          <s:caption>JavaScript value encoding and decoding rules.</s:caption>
          <s:head>
            <s:cell>Value</s:cell>
            <s:cell>Wire type</s:cell>
            <s:cell>Encode</s:cell>
            <s:cell>Decode</s:cell>
          </s:head>
          <xsl:for-each select="$proto/p:wire/p:types/p:type">
            <s:row>
              <s:cell>{p:name}</s:cell>
              <s:cell>{f:clean-spec-text(string(p:cbor))}</s:cell>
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
              <s:cell>{f:clean-spec-text(@case)}</s:cell>
              <s:cell>
                <s:code>{@status}</s:code>
              </s:cell>
              <s:cell>{f:clean-spec-text(normalize-space(.))}</s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
      </s:section>
      <s:section id="methods">
        <s:heading>Built-in and custom service methods</s:heading>
        <s:p>Built-in synchronous requests, async requests, one-way notifications and custom host methods share one typed message lane without overloading frame tags.</s:p>
        <s:table>
          <s:caption>Service methods, delivery modes, reply constraints and buffer placement.</s:caption>
          <s:head>
            <s:cell>Method</s:cell>
            <s:cell>Mode</s:cell>
            <s:cell>Arguments</s:cell>
            <s:cell>Result and constraints</s:cell>
          </s:head>
          <xsl:for-each select="$proto/p:methods/p:method">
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
              <s:cell>{f:clean-spec-text(p:result)}. {f:clean-spec-text(normalize-space(p:constraints))} {f:clean-spec-text(normalize-space(p:buffers))}</s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
      </s:section>
      <s:section id="globals">
        <s:heading>Session slots and globals exchange</s:heading>
        <s:p>{normalize-space($proto/p:globals-exchange/p:summary)}</s:p>
        <s:table>
          <s:caption>Map keys for ta_tinyscript_read_globals and ta_tinyscript_write_globals.</s:caption>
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
              <s:text>{f:clean-spec-text(normalize-space(.))}</s:text>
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
              <s:cell>{f:clean-spec-text(normalize-space(p:owner))} {f:clean-spec-text(normalize-space(p:lifetime))} {f:clean-spec-text(normalize-space(p:disjoint-from))}</s:cell>
              <s:cell>{f:clean-spec-text(normalize-space(p:sizing))} {f:clean-spec-text(normalize-space(p:on-limit))}</s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
        <s:list>
          <xsl:for-each select="$proto/p:buffers/p:invariant">
            <s:item>
              <s:term>{@name}</s:term>
              <s:text>{f:clean-spec-text(normalize-space(.))}</s:text>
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
        <s:p>Normative machine-executable conformance vectors for the host protocol. Run with: mise run protocol.</s:p>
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
          <s:caption>Engine-side conformance vectors.</s:caption>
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
              <s:cell>{f:clean-spec-text(normalize-space(p:description))}</s:cell>
              <s:cell>
                <s:code>{p:expect-outcome/@status}</s:code>
              </s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
        <s:table>
          <s:caption>Host-side conformance vectors.</s:caption>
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
              <s:cell>{f:clean-spec-text(normalize-space(p:description))}</s:cell>
            </s:row>
          </xsl:for-each>
        </s:table>
        <s:actions>
          <s:action href="https://github.com/tinyactors-dev/tinyactors/blob/main/tinyscript/spec/host-protocol.xml">Read protocol XML spec</s:action>
          <s:action href="https://github.com/tinyactors-dev/tinyactors/blob/main/tinyscript/protocol/README.md">Read harness guide</s:action>
          <s:action to="docs-embedding">Read embedding guide</s:action>
        </s:actions>
      </s:section>
    </s:page>
    <xsl:variable name="t262-all" select="doc(resolve-uri('../data/test262.xml', base-uri($site)))/b:progress/b:row[@id = 'all'][1]"/>
    <xsl:variable name="strict-done" select="xs:integer($t262-all/@done)"/>
    <xsl:variable name="strict-of" select="xs:integer($t262-all/@of)"/>
    <xsl:variable name="strict-pct" select="format-number($strict-done * 100 div $strict-of, '0.0')"/>
    <xsl:variable name="strict-skip" select="$strict-of - $strict-done"/>
    <xsl:variable name="flag-skip" select="sum($compat/c:skips/c:skip[@selector-kind = 'flag']/@count ! xs:integer(.))"/>
    <xsl:variable name="dda-skip" select="sum($compat/c:skips/c:skip[@selector = 'IsHTMLDDA']/@count ! xs:integer(.))"/>
    <xsl:variable name="path-skip" select="sum($compat/c:skips/c:skip[@selector-kind = 'path' and xs:integer(@count) gt 0]/@count ! xs:integer(.))"/>
    <s:page id="compatibility" path="/compatibility/">
      <s:title>Compatibility · tinyscript</s:title>
      <s:description>{$strict-pct}% of strict-mode test262 passes ({format-number($strict-done, '#,##0')} of {format-number($strict-of, '#,##0')}, 0 failures). Browse all {format-number($compat/c:summary/@total, '#,##0')} pinned tests and run any one live in four engines.</s:description>
      <s:purpose kind="reference" for="embedder script-author agent-builder" answers="embedder.subset script-author.coverage"/>
      <s:hero>
        <s:headline>Every test262 test, live in four engines</s:headline>
        <s:lede>{$strict-pct}% of strict-mode test262 passes ({format-number($strict-done, '#,##0')} of {format-number($strict-of, '#,##0')}, 0 failures). Pick any of {format-number($compat/c:summary/@total, '#,##0')} pinned tests and run it across four browser workers.</s:lede>
        <s:actions>
          <s:action to="compatibility" section="catalogue">Browse the catalogue</s:action>
          <s:action to="compatibility" section="method">Method</s:action>
          <s:action to="compatibility" section="skips">Skipped scope</s:action>
        </s:actions>
      </s:hero>
      <s:section id="catalogue">
        <s:heading>Browse and run test262</s:heading>
        <s:p>Search all {format-number($compat/c:summary/@total, '#,##0')} pinned tests by path, feature, or status, or walk the directory tree. Selecting a test runs it across four dedicated Web Workers.</s:p>
        <s:playground src="../../examples/compatibility/page.mjs">
          <s:description>Interactive test262 explorer with directory browser, search by path, feature and status, curated quick-picks, four live engine verdict cards, and full highlighted test source.</s:description>
        </s:playground>
      </s:section>
      <s:section id="method">
        <s:heading>Method and pinned engines</s:heading>
        <s:p>Every engine runs the same test bytes and harness files from static site assets at commit <s:link href="{$compat/@test262-repository}/tree/{$compat/@test262-commit}"><s:code>{substring($compat/@test262-commit, 1, 8)}</s:code></s:link>. Nothing fetches from GitHub at run time.</s:p>
        <s:list>
          <s:item>
            <s:term>Isolation and timeouts</s:term>
            <s:text>Each engine runs in its own dedicated Web Worker with an execution bound. A test that hangs terminates and respawns that worker.</s:text>
          </s:item>
          <s:item>
            <s:term>Timing</s:term>
            <s:text>After one warm-up, each engine runs 10 timed iterations in the same worker. Cards show compile and run separately where the engine splits them.</s:text>
          </s:item>
          <s:item>
            <s:term>Refused vs failed</s:term>
            <s:text>An engine that rejects a construct outside its profile is marked Refused rather than Failed. That separates profile boundaries from semantic bugs.</s:text>
          </s:item>
          <s:item>
            <s:term>Psychoscript runtime</s:term>
            <s:text>Psychoscript publishes no browser wasm32 package on npm. This page runs its pinned TypeScript VM on your browser engine and labels it so.</s:text>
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
        <s:p>Of {format-number($strict-of, '#,##0')} strict-mode tests, {format-number($strict-done, '#,##0')} pass ({$strict-pct}%), 0 fail, and {format-number($strict-skip, '#,##0')} are skipped by policy. The explorer also indexes {format-number($flag-skip, '#,##0')} non-strict and raw tests so every file stays browsable.</s:p>
        <s:table>
          <s:caption>All {format-number($compat/c:summary/@skip, '#,##0')} policy skips in the indexed catalogue at tinyscript commit {substring($compat/@tinyscript-commit, 1, 8)}.</s:caption>
          <s:head>
            <s:cell>Bucket</s:cell>
            <s:cell>Tests</s:cell>
            <s:cell>Why skipped</s:cell>
          </s:head>
          <s:row>
            <s:cell>Strict-mode only</s:cell>
            <s:cell>{format-number($flag-skip, '#,##0')}</s:cell>
            <s:cell>tinyscript parses and runs strict-mode JavaScript only. Non-strict and raw tests sit outside the strict-mode suite.</s:cell>
          </s:row>
          <s:row>
            <s:cell>Browser document.all</s:cell>
            <s:cell>{format-number($dda-skip, '#,##0')}</s:cell>
            <s:cell>Annex B's undetectable document.all host hook exists only for web browsers. tinyscript exposes no DOM.</s:cell>
          </s:row>
          <s:row>
            <s:cell>Sloppy-mode eval and Function</s:cell>
            <s:cell>{format-number($path-skip, '#,##0')}</s:cell>
            <s:cell>Tests that construct non-strict code dynamically through eval, Function, or ShadowRealm. tinyscript compiles dynamic code strict too.</s:cell>
          </s:row>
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
  <xsl:template match="s:playground">
    <ta-playground class="playground{if (parent::s:hero) then ' hero__scene' else ''}" src="{f:url(@src)}?v={$version}">
      <p class="playground__description">
        <xsl:apply-templates select="s:description/node()"/>
      </p>
    </ta-playground>
  </xsl:template>
  <xsl:template match="s:page[@id = 'home']" mode="head-after-styles">
    <script type="module" src="/assets/components/tabs.mjs?v={$version}"/>
    <script type="module" src="/assets/components/home.mjs?v={$version}"/>
  </xsl:template>
  <xsl:template match="s:hero[parent::s:page[@id = 'home']]" exclude-result-prefixes="b">
    <xsl:variable name="real-data" select="doc(resolve-uri('../data/real-libraries.xml', base-uri($site)))/b:comparison"/>
    <xsl:variable name="t262-data" select="doc(resolve-uri('../data/test262.xml', base-uri($site)))/b:progress"/>
    <xsl:variable name="parity-data" select="doc(resolve-uri('../data/parity.xml', base-uri($site)))/b:progress"/>
    <xsl:variable name="hero-libs" select="('zod', 'react', 'xstate', 'diff')"/>
    <xsl:variable name="sha" select="substring($commit, 1, 8)"/>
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
                <div class="hero-cmd__panel" id="zine-cmd-npm" role="tabpanel" aria-labelledby="zine-cmd-tab-npm" hidden="hidden">
                  <ta-copy class="hero-cmd__copy">
                    <pre>
                      <code><span class="hero-cmd__prompt" aria-hidden="true">$ </span>npm install @tinyactors/tinyscript</code>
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
                  <button class="hero-cmd__tab" type="button" role="tab" id="zine-cmd-tab-npm" aria-controls="zine-cmd-npm" aria-selected="false" tabindex="-1">npm</button>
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
                        <div class="proof-row__top"><span class="proof-row__head"><span class="proof-row__label"><xsl:value-of select="normalize-space($row/@label)"/></span><xsl:if test="normalize-space($row/@source) != ''"><a class="proof-row__code" href="https://github.com/tinyactors-dev/tinyactors/blob/main/website/sites/tinyscript/{$row/@source}" data-source-popover="" data-source-src="/{$row/@source}" data-source-file="{tokenize($row/@source, '/')[last()]}" data-source-note="{normalize-space($row/@label)} benchmark" aria-label="View {normalize-space($row/@label)} benchmark code" title="View benchmark code"><svg class="code-icon" width="14" height="14" viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><polyline points="5.5 4.5 2 8 5.5 11.5"/><polyline points="10.5 4.5 14 8 10.5 11.5"/><line x1="9" y1="3.5" x2="7" y2="12.5"/></svg></a></xsl:if></span><span class="proof-row__verdict">
                            <xsl:value-of select="if ($ratio ge 1.05) then concat(format-number($ratio, '0.0'), '× faster') else 'matches V8'"/>
                          </span></div>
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
                    <span class="zine-console-cond">tinyscript (native C11) vs quickjs-wasi (WASM on Node.js) · Linux x64 · median warm call · </span>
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
                        <div class="proof-row__top"><span class="proof-row__head"><span class="proof-row__label"><xsl:value-of select="normalize-space($row/@label)"/></span><xsl:if test="normalize-space($row/@source) != ''"><a class="proof-row__code" href="https://github.com/tinyactors-dev/tinyactors/blob/main/website/sites/tinyscript/{$row/@source}" data-source-popover="" data-source-src="/{$row/@source}" data-source-file="{tokenize($row/@source, '/')[last()]}" data-source-note="{normalize-space($row/@label)} benchmark" aria-label="View {normalize-space($row/@label)} benchmark code" title="View benchmark code"><svg class="code-icon" width="14" height="14" viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><polyline points="5.5 4.5 2 8 5.5 11.5"/><polyline points="10.5 4.5 14 8 10.5 11.5"/><line x1="9" y1="3.5" x2="7" y2="12.5"/></svg></a></xsl:if></span><span class="proof-row__verdict">
                            <xsl:value-of select="if ($other gt $ts) then concat(format-number($other div $ts, '0.0'), '× faster') else concat(format-number($ts div $other, '0.0'), '× slower')"/>
                          </span></div>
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
                    <span class="zine-console-cond">tinyscript (native C11) vs djs (WASM on Node.js) · Linux x64 · median warm call · </span>
                    <a class="zine-console-sha" href="https://github.com/tinyactors-dev/tinyactors/tree/{$commit}/tinyscript/bench">
                      <xsl:text>reproduce @ </xsl:text>
                      <xsl:value-of select="$sha"/>
                    </a>
                  </span>
                  <a class="proof-card__link" href="/why/#hard-to-beat">See all {count($real-data/b:row)} libraries →</a>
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
                      <span class="proof-row__verdict">{f:fact-by-id('memory.session.idle')}</span>
                    </div>
                    <div class="proof-bar-line">
                      <span class="proof-bar-track">
                        <span class="proof-bar proof-bar--ts" style="width: 3%"/>
                      </span>
                      <span class="proof-bar-val proof-bar-val--ts">{f:fact-by-id('memory.session.idle')}</span>
                    </div>
                  </li>
                  <li class="proof-row">
                    <div class="proof-row__top">
                      <span class="proof-row__label">Shared prepared image (read-only)</span>
                      <span class="proof-row__verdict">{f:fact-by-id('memory.program.baseline')}</span>
                    </div>
                    <div class="proof-bar-line">
                      <span class="proof-bar-track">
                        <span class="proof-bar proof-bar--ts" style="width: 7%"/>
                      </span>
                      <span class="proof-bar-val proof-bar-val--ts">{f:fact-by-id('memory.program.baseline')}</span>
                    </div>
                  </li>
                  <li class="proof-row">
                    <div class="proof-row__top">
                      <span class="proof-row__label">djs WebAssembly sandbox</span>
                      <span class="proof-row__verdict">{f:fact-by-id('memory.djs.idle')}</span>
                    </div>
                    <div class="proof-bar-line">
                      <span class="proof-bar-track">
                        <span class="proof-bar proof-bar--other" style="width: 54%"/>
                      </span>
                      <span class="proof-bar-val">{f:fact-by-id('memory.djs.idle')}</span>
                    </div>
                  </li>
                  <li class="proof-row">
                    <div class="proof-row__top">
                      <span class="proof-row__label">Full WASM runtime (with eval, gzipped)</span>
                      <span class="proof-row__verdict">{f:fact-by-id('wasm.runtime.full.gz')}</span>
                    </div>
                    <div class="proof-bar-line">
                      <span class="proof-bar-track">
                        <span class="proof-bar proof-bar--other" style="width: 100%"/>
                      </span>
                      <span class="proof-bar-val">{f:fact-by-id('wasm.runtime.full.gz')}</span>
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
                  <span class="proof-panel__title">Strict-mode test262 (0 failures) + WASM parity</span>
                </div>
                <ul class="proof-rows" role="list">
                  <xsl:for-each select="$t262-data/b:row[@id = ('all', 'language', 'built-ins')], $parity-data/b:row[@id = 'test262-parity']">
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
  <xsl:template match="s:exhibit[ancestor::s:page[@id = 'home']]">
    <div class="zine-stage" data-exhibit="{@kind}" data-title="{@title}">
      <xsl:if test="@kind = 'home-obelisk' and exists($round-robin-doc) and exists($session-memory-doc)">
        <script type="application/json" data-round-robin="true">
          <xsl:value-of disable-output-escaping="no" select="serialize(map {           'commit': string($round-robin-doc/@commit),           'measuredOn': string($session-memory-doc/@measured-on),           'hostRamGB': xs:integer($round-robin-doc/@host-ram-gb),           'about': normalize-space($session-memory-doc/sm:about),           'workload': normalize-space($round-robin-doc/rr:workload),           'workloadFile': string($round-robin-doc/rr:workload/@file),           'engines': array {             for $id in ('tinyscript', 'djs', 'quickjs-wasi', 'isolates')             let $sm := $session-memory-doc/sm:engines/sm:engine[@id = $id]             let $idle := $sm/sm:run[@scenario = 'idle-100'][1]             let $rr := $round-robin-doc/rr:engines/rr:engine[@id = $id][1]             let $base := if (exists($idle)) then xs:integer($idle/@base-bytes) else xs:integer(round(xs:double($sm/sm:model/@base-kib) * 1024))             let $per := if (exists($idle)) then xs:double($idle/@live-bytes) div xs:double($idle/@sessions) else xs:double($sm/sm:model/@idle-kib) * 1024.0             let $measured := exists($rr) and ($sm/@measured = 'true')             return map {               'id': $id,               'name': string($sm/@name),               'isolation': if (exists($rr)) then string($rr/@isolation) else 'isolated V8 isolate (~3 MiB Cloudflare empty-isolate baseline)',               'version': string($sm/@version),               'note': normalize-space($sm/sm:note),               'measured': $measured,               'baseBytes': $base,               'bytesPerInstance': $per,               'ramMeasuredSessions': if (exists($idle)) then xs:integer($idle/@sessions) else 0,               'usPerEvent': if (exists($rr)) then xs:double($rr/rr:model/@us-per-event) else (),               'eventsPerSec': if (exists($rr)) then xs:integer($rr/rr:model/@events-per-sec) else (),               'measuredMaxInstances': if (exists($rr)) then xs:integer($rr/rr:model/@measured-max-instances) else 0,               'projectedAt1M': if (exists($rr)) then ($rr/rr:model/@projected-at-1m = 'true') else true()             }           }         }, map { 'method': 'json' })"/>
        </script>
      </xsl:if>
      <noscript>
        <p class="zine-stage__fallback">
          <xsl:apply-templates select="s:p/node()"/>
        </p>
      </noscript>
    </div>
  </xsl:template>
  <xsl:template match="s:section[parent::s:page[@id = 'home']]" exclude-result-prefixes="b">
    <xsl:variable name="t262-data" select="doc(resolve-uri('../data/test262.xml', base-uri($site)))/b:progress"/>
    <xsl:variable name="t262-all" select="$t262-data/b:row[@id = 'all'][1]"/>
    <xsl:choose>
      <xsl:when test="@id = 'fuel'">
        <xsl:variable name="cards" select="../s:section[@id = ('fuel', 'concurrency', 'effects', 'wasm-aot')]"/>
        <section id="guarantees" class="section zine-band zine-band--vellum zine-guarantees" aria-labelledby="guarantees-heading">
          <div class="wrap">
            <xsl:call-template name="emit-exhibit-facts-json"/>
            <header class="zine-guarantees__head">
              <div class="zine-guarantees__head-copy">
                <h2 id="guarantees-heading">See how tinyscript compares</h2>
              </div>
              <div class="zine-comp-picker" role="group" aria-label="Compare tinyscript against">
                <span class="zine-comp-picker__label">Compare vs</span>
                <div class="zine-comp-picker__pills">
                  <button type="button" class="zine-comp-pill is-active" data-competitor-choice="quickjs-wasi" aria-pressed="true">quickjs-wasi</button>
                  <button type="button" class="zine-comp-pill" data-competitor-choice="djs" aria-pressed="false">djs</button>
                  <button type="button" class="zine-comp-pill" data-competitor-choice="isolates" aria-pressed="false">V8 isolates</button>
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
                  <span class="zine-rail__label">1M realms</span>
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
                        <xsl:apply-templates select="s:p[not(preceding-sibling::s:code)]"/>
                      </div>
                      <xsl:if test="exists(s:code)">
                        <div class="zine-card__code">
                          <xsl:apply-templates select="s:code"/>
                        </div>
                      </xsl:if>
                      <xsl:if test="exists(s:p[preceding-sibling::s:code])">
                        <div class="zine-card__prose">
                          <xsl:apply-templates select="s:p[preceding-sibling::s:code]"/>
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
                <div class="zine-conf-giant"><xsl:value-of select="format-number((xs:double($t262-all/@done) * 100) div xs:double($t262-all/@of), '0.0')"/>%</div>
                <p class="zine-conf-sub"><xsl:value-of select="format-number(xs:integer($t262-all/@done), '#,##0')"/> of <xsl:value-of select="format-number(xs:integer($t262-all/@of), '#,##0')"/> strict-mode test262 · 0 failures</p>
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
  <xsl:template match="s:comparison[ancestor::s:page[@id = ('home', 'why', 'playground') or starts-with(@id, 'compare-')]]" exclude-result-prefixes="b">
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
            <div class="zine-comparison__head"><span class="zine-comparison__title"><span class="comparison__label"><xsl:value-of select="@label"/></span><xsl:if test="normalize-space(@source) != ''"><a class="comparison__code" href="https://github.com/tinyactors-dev/tinyactors/blob/main/website/sites/tinyscript/{@source}" data-source-popover="" data-source-src="/{@source}" data-source-file="{tokenize(@source, '/')[last()]}" data-source-note="{@label} benchmark" aria-label="View {@label} benchmark code" title="View benchmark code"><svg class="code-icon" width="14" height="14" viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><polyline points="5.5 4.5 2 8 5.5 11.5"/><polyline points="10.5 4.5 14 8 10.5 11.5"/><line x1="9" y1="3.5" x2="7" y2="12.5"/></svg></a></xsl:if></span><span class="comparison__verdict">
                <xsl:value-of select="if ($verdict = 'matched') then concat('matches ', $names[2]) else concat($verdict, ' vs ', $names[2])"/>
              </span></div>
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
        <xsl:choose><xsl:when test="s:claims"><div class="compare-profile">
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
        </div></xsl:when><xsl:otherwise><div class="compare-prose compare-prose--balanced compare-reveal"><xsl:for-each select="s:passage | s:p"><p><xsl:apply-templates select="node()"/></p></xsl:for-each></div></xsl:otherwise></xsl:choose><xsl:apply-templates select="s:comparison | s:exhibit"/>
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
        <xsl:if test="s:diptych and (s:passage or s:p)"><div class="compare-prose compare-prose--balanced compare-reveal"><xsl:for-each select="s:passage | s:p"><p><xsl:apply-templates select="node()"/></p></xsl:for-each></div></xsl:if><xsl:apply-templates select="s:exhibit"/>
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
        <xsl:if test="not(s:diptych) and (s:passage or s:p or s:claims)">
          <xsl:choose>
            <xsl:when test="s:claims/s:claim">
              <div class="compare-profile compare-diff-grid">
                <div class="compare-prose compare-reveal">
                  <xsl:for-each select="s:passage | s:p">
                    <p>
                      <xsl:apply-templates select="node()"/>
                    </p>
                  </xsl:for-each>
                </div>
                <aside class="compare-claims compare-reveal" aria-label="Sourced differences">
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
              </div>
            </xsl:when>
            <xsl:otherwise>
              <div class="compare-prose compare-prose--balanced compare-reveal">
                <xsl:for-each select="s:passage | s:p">
                  <p>
                    <xsl:apply-templates select="node()"/>
                  </p>
                </xsl:for-each>
              </div>
            </xsl:otherwise>
          </xsl:choose>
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
    <div class="compare-lab compare-reveal" data-exhibit="{@kind}" data-title="{@title}">
      <xsl:attribute name="id" select="if (not(preceding::s:exhibit)) then 'lab' else concat('lab-', @kind)"/>
      <xsl:call-template name="emit-exhibit-facts-json"/>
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
  <xsl:template match="s:reference[parent::s:page[@id = 'compare']]" priority="5">
    <section class="section compare-index" aria-labelledby="title">
      <div class="wrap">
        <header class="compare-index__head">
          <h1 id="title" class="compare-index__title">
            <xsl:apply-templates select="s:headline/node()"/>
          </h1>
          <div class="compare-index__lede">
            <xsl:apply-templates select="s:p"/>
          </div>
        </header>
        <div class="compare-grid" role="list">
          <xsl:for-each select="$compared">
            <xsl:variable name="role" select="                 if (@id = 'djs') then 'JS-host agent sandbox'                 else if (@id = 'psychoscript') then 'Resumable agent runtime'                 else if (@id = 'quickjs-wasi') then 'WASM-sandboxed QuickJS'                 else if (@id = 'isolates') then 'Full-speed JIT isolates'                 else if (@id = 'scriptc') then 'Native AOT TypeScript'                 else if (@id = 'duktape') then 'Embedded C89 for MCUs'                 else if (@id = 'assemblyscript') then 'WASM from TS-like syntax'                 else if (@id = 'hermes') then 'Mobile &amp; React Native VM'                 else if (@id = 'ibex') then 'Rust-paired TS VM'                 else ''"/>
            <a class="compare-card" role="listitem" href="/compare/{@id}/">
              <div class="compare-card__top">
                <span class="compare-card__icon" aria-hidden="true">
                  <img src="/assets/logos/{substring-after(r:logo/@file, 'logos/')}" alt="" width="44" height="44" loading="lazy" decoding="async"/>
                </span>
                <div class="compare-card__meta">
                  <h2 class="compare-card__name">
                    <xsl:value-of select="r:name"/>
                  </h2>
                  <xsl:if test="$role != ''">
                    <span class="compare-card__role">
                      <xsl:value-of select="$role"/>
                    </span>
                  </xsl:if>
                </div>
              </div>
              <p class="compare-card__reason">
                <xsl:value-of select="normalize-space(r:use-when[@choose = 'competitor'][1])"/>
              </p>
              <span class="compare-card__cta">
                <span>Read full comparison</span>
                <span class="compare-card__arrow" aria-hidden="true">→</span>
              </span>
            </a>
          </xsl:for-each>
        </div>
      </div>
    </section>
  </xsl:template>
  <xsl:template match="s:page[@id = 'docs-embedding']" mode="docs-rail">
    <div class="doc-diagram">
      <div class="doc-diagram__title">Host-driven fuel loop</div>
      <svg class="doc-diagram__svg" viewBox="0 0 320 210" role="img" aria-label="Host calls ta_tinyscript_run with a fuel budget, VM steps until YIELD, EFFECT, WAITING, or DONE, then returns control to the host loop.">
        <rect x="14" y="16" width="112" height="46" rx="6" class="dd-box dd-box--pine"/>
        <text x="70" y="36" text-anchor="middle" class="dd-lbl dd-lbl--inv">YOUR HOST</text>
        <text x="70" y="51" text-anchor="middle" class="dd-sub dd-sub--inv">event loop</text>
        <rect x="194" y="16" width="112" height="46" rx="6" class="dd-box dd-box--ink"/>
        <text x="250" y="36" text-anchor="middle" class="dd-lbl dd-lbl--gold">TINYSCRIPT</text>
        <text x="250" y="51" text-anchor="middle" class="dd-sub dd-sub--inv">guest session</text>
        <path d="M126 32 H190" class="dd-arrow dd-arrow--flow"/>
        <polygon points="190,28 197,32 190,36" class="dd-head"/>
        <text x="160" y="24" text-anchor="middle" class="dd-mono">run(fuel)</text>
        <path d="M250 62 V114 Q250 124 240 124 H80 Q70 124 70 114 V66" class="dd-arrow dd-arrow--ret"/>
        <polygon points="66,68 70,61 74,68" class="dd-head dd-head--pine"/>
        <rect x="26" y="142" width="60" height="24" rx="4" class="dd-pill dd-pill--gold"/>
        <text x="56" y="158" text-anchor="middle" class="dd-pill-t">YIELD</text>
        <rect x="94" y="142" width="66" height="24" rx="4" class="dd-pill dd-pill--pine"/>
        <text x="127" y="158" text-anchor="middle" class="dd-pill-t dd-pill-t--inv">EFFECT</text>
        <rect x="168" y="142" width="68" height="24" rx="4" class="dd-pill"/>
        <text x="202" y="158" text-anchor="middle" class="dd-pill-t">WAITING</text>
        <rect x="244" y="142" width="52" height="24" rx="4" class="dd-pill"/>
        <text x="270" y="158" text-anchor="middle" class="dd-pill-t">DONE</text>
        <text x="160" y="192" text-anchor="middle" class="dd-cap">Zero re-entrant callbacks · host keeps the thread</text>
      </svg>
    </div>
    <div class="doc-rail-card">
      <div class="doc-rail-card__head">
        <span>C11 HOST LOOP</span>
        <a href="#example">Full example ↓</a>
      </div>
      <pre class="doc-rail-card__code">
        <code data-language="c">
          <xsl:text expand-text="no">for (;;) {
  ta_tinyscript_status st =
      ta_tinyscript_run(session, fuel, &amp;step);
  if (st == TA_TINYSCRIPT_EFFECT) {
    /* decode step.message, encode reply */
    ta_tinyscript_reply(session, reply);
    continue;
  }
  if (st == TA_TINYSCRIPT_NOTIFY ||
      st == TA_TINYSCRIPT_YIELD)
    continue; /* handle frame or refuel */
  break;      /* DONE / WAITING / ERR */
}</xsl:text>
        </code>
      </pre>
    </div>
    <xsl:variable name="rail-toc" select="f:page-toc(.)"/>
    <xsl:if test="exists($rail-toc)">
      <nav class="doc-rail-toc" aria-label="On this page">
        <p class="doc-rail-toc__title">On this page</p>
        <xsl:call-template name="docs-toc-list">
          <xsl:with-param name="items" select="$rail-toc"/>
        </xsl:call-template>
      </nav>
    </xsl:if>
  </xsl:template>
  <xsl:template match="s:page[@id = 'docs-memory']" mode="docs-rail">
    <div class="doc-diagram">
      <div class="doc-diagram__title">Shared budget across sessions</div>
      <svg class="doc-diagram__svg" viewBox="0 0 320 220" role="img" aria-label="One host ta_tinyscript_allocator enforces a shared byte ceiling across Program, Engine, and N dynamic sessions that open at 1 KiB and compact when parked.">
        <rect x="16" y="14" width="288" height="44" rx="6" class="dd-box dd-box--pine"/>
        <text x="160" y="33" text-anchor="middle" class="dd-lbl dd-lbl--inv">YOUR ALLOCATOR (≤ 1 GiB)</text>
        <text x="160" y="48" text-anchor="middle" class="dd-sub dd-sub--inv">atomic counter · returns NULL at ceiling</text>
        <path d="M72 58 V92" class="dd-arrow dd-arrow--flow"/>
        <polygon points="68,90 72,97 76,90" class="dd-head"/>
        <path d="M160 58 V92" class="dd-arrow dd-arrow--flow"/>
        <polygon points="156,90 160,97 164,90" class="dd-head"/>
        <path d="M248 58 V92" class="dd-arrow dd-arrow--flow"/>
        <polygon points="244,90 248,97 252,90" class="dd-head"/>
        <rect x="16" y="100" width="90" height="58" rx="6" class="dd-box dd-box--ink"/>
        <text x="61" y="121" text-anchor="middle" class="dd-lbl dd-lbl--gold">IDLE</text>
        <text x="61" y="137" text-anchor="middle" class="dd-sub dd-sub--inv">{f:fact-by-id('memory.session.idle')}/sess</text>
        <text x="61" y="150" text-anchor="middle" class="dd-sub dd-sub--inv">packed</text>
        <rect x="115" y="100" width="90" height="58" rx="6" class="dd-box dd-box--ink"/>
        <text x="160" y="121" text-anchor="middle" class="dd-lbl dd-lbl--gold">ACTIVE</text>
        <text x="160" y="137" text-anchor="middle" class="dd-sub dd-sub--inv">1 KiB → cap</text>
        <text x="160" y="150" text-anchor="middle" class="dd-sub dd-sub--inv">auto-GC</text>
        <rect x="214" y="100" width="90" height="58" rx="6" class="dd-box"/>
        <text x="259" y="121" text-anchor="middle" class="dd-lbl">AT LIMIT</text>
        <text x="259" y="137" text-anchor="middle" class="dd-sub">compact in place</text>
        <text x="259" y="150" text-anchor="middle" class="dd-sub">→ LIMIT</text>
        <rect x="16" y="172" width="288" height="34" rx="5" class="dd-box"/>
        <text x="160" y="193" text-anchor="middle" class="dd-cap">Zero malloc inside tinyscript · host owns every byte</text>
      </svg>
    </div>
    <div class="doc-rail-card">
      <div class="doc-rail-card__head">
        <span>ALLOCATOR CONTRACT</span>
        <a href="#shared-budget">1 GiB recipe ↓</a>
      </div>
      <pre class="doc-rail-card__code">
        <code class="language-c" data-language="c">
          <xsl:text expand-text="no">ta_tinyscript_allocator alloc = {
  .context  = &amp;budget,
  .allocate = budget_alloc,
  .release  = budget_release,
};
/* Session grows 1 KiB -&gt; cap */
sreq.workspace = (ta_tinyscript_buffer){
  NULL, cap, 0
};</xsl:text>
        </code>
      </pre>
    </div>
    <xsl:variable name="rail-toc" select="f:page-toc(.)"/>
    <xsl:if test="exists($rail-toc)">
      <nav class="doc-rail-toc" aria-label="On this page">
        <p class="doc-rail-toc__title">On this page</p>
        <xsl:call-template name="docs-toc-list">
          <xsl:with-param name="items" select="$rail-toc"/>
        </xsl:call-template>
      </nav>
    </xsl:if>
  </xsl:template>
  <xsl:template match="s:section[@id = 'path' and parent::s:page[@id = 'architecture']]" priority="5">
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
          <xsl:apply-templates select="s:problem"/>
          <xsl:apply-templates select="s:passage | s:p"/>
          <figure class="doc-figure-band" aria-label="One compiler, two backends diagram">
            <div class="doc-diagram doc-diagram--band">
              <div class="doc-diagram__title">One typed IR · two backends</div>
              <svg class="doc-diagram__svg" viewBox="0 0 320 218" role="img" aria-label="JS and TS source compiles through one parser and typed IR into either 8-byte C11 register bytecode or a standalone WebAssembly module.">
                <rect x="86" y="12" width="148" height="32" rx="5" class="dd-box"/>
                <text x="160" y="32" text-anchor="middle" class="dd-mono">JS / TS source</text>
                <path d="M160 44 V62" class="dd-arrow dd-arrow--flow"/>
                <rect x="66" y="64" width="188" height="36" rx="6" class="dd-box dd-box--ink"/>
                <text x="160" y="86" text-anchor="middle" class="dd-lbl dd-lbl--gold">TYPED IR + OPTIMIZER</text>
                <path d="M116 100 V120 H78 V136" class="dd-arrow dd-arrow--flow"/>
                <path d="M204 100 V120 H242 V136" class="dd-arrow dd-arrow--ret"/>
                <rect x="14" y="138" width="132" height="58" rx="6" class="dd-box dd-box--pine"/>
                <text x="80" y="158" text-anchor="middle" class="dd-lbl dd-lbl--inv" style="font-size: 9px; letter-spacing: 0.02em">TINYSCRIPT BYTECODE</text>
                <text x="80" y="174" text-anchor="middle" class="dd-sub dd-sub--inv">8-byte C11 · no JIT</text>
                <text x="80" y="187" text-anchor="middle" class="dd-sub dd-sub--inv">{f:fact-by-id('memory.session.idle')} / idle session</text>
                <rect x="174" y="138" width="132" height="58" rx="6" class="dd-box"/>
                <text x="240" y="158" text-anchor="middle" class="dd-lbl">WASM</text>
                <text x="240" y="174" text-anchor="middle" class="dd-cap">--target wasm</text>
                <text x="240" y="187" text-anchor="middle" class="dd-cap">Node · Wasmtime</text>
              </svg>
            </div>
          </figure>
          <xsl:apply-templates select="s:table | s:claims"/>
        </div>
      </div>
    </section>
  </xsl:template>
  <xsl:template match="s:hero[parent::s:page[@id = 'why']]" priority="5"><xsl:param name="docs-base" as="xs:string" select="''" tunnel="yes"/><section class="why-hero" aria-labelledby="title"><div class="wrap why-col"><h1 id="title" class="why-hero__headline"><xsl:apply-templates select="s:headline/node()"/></h1><xsl:apply-templates select="s:author"/><p class="why-hero__lede"><xsl:apply-templates select="s:lede/node()"/></p><xsl:if test="exists(s:stats)"><dl class="why-strip" aria-label="Measured on v0.1.0"><xsl:for-each select="s:stats/s:stat"><a class="why-strip__cell" href="{f:href(., $docs-base)}"><dt class="why-strip__val"><xsl:apply-templates select="s:value/node()"/></dt><dd class="why-strip__label">{normalize-space(s:label)}</dd></a></xsl:for-each></dl></xsl:if></div></section></xsl:template>
  <xsl:template match="s:section[@id = 'fits' and parent::s:page[@id = 'why']]" priority="5"><section id="{@id}" class="section why-band why-band--vellum" aria-labelledby="{@id}-heading"><div class="wrap why-col"><h2 id="{@id}-heading" class="why-title"><a class="section__anchor" href="#{@id}"><xsl:apply-templates select="s:heading/node()"/></a></h2><div class="why-prose"><xsl:apply-templates select="s:problem | s:passage | s:p"/></div><figure class="why-site-card"><a class="why-site-card__link" href="https://www.tinyactors.dev/"><img class="why-site-card__img" src="/assets/images/tinyactors-home.webp" alt="The tinyactors.dev homepage: statechart actors with verifiable logic, ~197 B per actor and 4 million actors in one process" width="1600" height="1038" loading="lazy" decoding="async"/></a><figcaption class="why-site-card__cap"><a href="https://www.tinyactors.dev/">tinyactors.dev ↗</a>: statechart actors for C, Node.js, Python and WebAssembly that run millions of deterministic, inspectable instances in one process.
            </figcaption></figure></div></section></xsl:template>
  <xsl:template match="s:section[@id = 'others' and parent::s:page[@id = 'why']]" priority="5"><section id="{@id}" class="section why-band why-band--sand" aria-labelledby="{@id}-heading"><div class="wrap why-col"><h2 id="{@id}-heading" class="why-title"><a class="section__anchor" href="#{@id}"><xsl:apply-templates select="s:heading/node()"/></a></h2><div class="why-prose"><xsl:apply-templates select="s:problem | s:passage[1]"/></div><div class="why-others__cards"><xsl:for-each select="s:table/s:row"><article class="why-alt-card"><h3 class="why-alt-card__title"><xsl:apply-templates select="s:cell[1]/node()"/></h3><dl class="why-alt-card__facts"><div class="why-alt-card__row"><dt>What it does well</dt><dd><xsl:apply-templates select="s:cell[2]/node()"/></dd></div><div class="why-alt-card__row why-alt-card__row--wall"><dt>What you give up</dt><dd><xsl:apply-templates select="s:cell[3]/node()"/></dd></div></dl></article></xsl:for-each></div><figure class="why-memory-plate" aria-label="Shared program image versus per-VM engine heaps"><svg class="why-memory-plate__svg" viewBox="0 0 640 168" role="img" aria-label="tinyscript shares one {f:fact-by-id('memory.program.baseline')} image across {f:fact-by-id('memory.session.idle')} realms while per-VM engines allocate {f:fact-by-id('memory.quickjs-wasi.idle')} per tenant."><rect x="8" y="8" width="300" height="152" rx="4" fill="#1a140f" stroke="#f0db4f" stroke-opacity="0.5" stroke-width="1"/><text x="24" y="34" fill="#f0db4f" font-family="IBM Plex Mono, monospace" font-size="12" font-weight="700">tinyscript</text><text x="292" y="34" text-anchor="end" fill="#cbbba2" font-family="IBM Plex Mono, monospace" font-size="11">{f:fact-by-id('memory.session.idle')} / realm</text><rect x="24" y="48" width="268" height="28" rx="3" fill="#194d3d" stroke="#3ea882" stroke-width="1"/><text x="158" y="66" text-anchor="middle" fill="#faf6ee" font-family="IBM Plex Mono, monospace" font-size="11.5" font-weight="600">Shared image · {f:fact-by-id('memory.program.baseline')}</text><g fill="#f0db4f"><rect x="24" y="88" width="18" height="18" rx="2"/><rect x="47" y="88" width="18" height="18" rx="2"/><rect x="70" y="88" width="18" height="18" rx="2"/><rect x="93" y="88" width="18" height="18" rx="2"/><rect x="116" y="88" width="18" height="18" rx="2"/><rect x="139" y="88" width="18" height="18" rx="2"/><rect x="162" y="88" width="18" height="18" rx="2"/><rect x="185" y="88" width="18" height="18" rx="2"/><rect x="208" y="88" width="18" height="18" rx="2"/><rect x="231" y="88" width="18" height="18" rx="2"/><rect x="254" y="88" width="18" height="18" rx="2"/><rect x="277" y="88" width="15" height="18" rx="2" fill-opacity="0.5"/><rect x="24" y="112" width="18" height="18" rx="2"/><rect x="47" y="112" width="18" height="18" rx="2"/><rect x="70" y="112" width="18" height="18" rx="2"/><rect x="93" y="112" width="18" height="18" rx="2"/><rect x="116" y="112" width="18" height="18" rx="2"/><rect x="139" y="112" width="18" height="18" rx="2"/><rect x="162" y="112" width="18" height="18" rx="2"/><rect x="185" y="112" width="18" height="18" rx="2"/><rect x="208" y="112" width="18" height="18" rx="2"/><rect x="231" y="112" width="18" height="18" rx="2"/><rect x="254" y="112" width="18" height="18" rx="2"/><rect x="277" y="112" width="15" height="18" rx="2" fill-opacity="0.5"/></g><text x="24" y="148" fill="#a89b88" font-family="IBM Plex Sans, sans-serif" font-size="11">Isolated realms · 0 B offloaded</text><rect x="332" y="8" width="300" height="152" rx="4" fill="#1a140f" stroke="#cbbba2" stroke-opacity="0.28" stroke-width="1"/><text x="348" y="34" fill="#e5d9c6" font-family="IBM Plex Mono, monospace" font-size="12" font-weight="700">Per-VM engines</text><text x="616" y="34" text-anchor="end" fill="#e09a63" font-family="IBM Plex Mono, monospace" font-size="11">{f:fact-by-id('memory.quickjs-wasi.idle')} / VM</text><rect x="348" y="48" width="126" height="82" rx="3" fill="#2c2520" stroke="#7d7268" stroke-width="1"/><text x="411" y="94" text-anchor="middle" fill="#faf6ee" font-family="IBM Plex Mono, monospace" font-size="12" font-weight="600">VM 1</text><rect x="490" y="48" width="126" height="82" rx="3" fill="#2c2520" stroke="#7d7268" stroke-width="1"/><text x="553" y="94" text-anchor="middle" fill="#faf6ee" font-family="IBM Plex Mono, monospace" font-size="12" font-weight="600">VM 2</text><text x="348" y="148" fill="#a89b88" font-family="IBM Plex Sans, sans-serif" font-size="11">Full runtime + heap per tenant</text></svg></figure><div class="why-others__foot"><xsl:apply-templates select="s:passage[position() gt 1]"/></div></div></section></xsl:template>
  <xsl:template match="s:section[@id = 'hard-to-beat' and parent::s:page[@id = 'why']]" priority="5"><section id="{@id}" class="section why-band why-band--ink" aria-labelledby="{@id}-heading"><div class="wrap why-col"><h2 id="{@id}-heading" class="why-title why-title--ink"><a class="section__anchor" href="#{@id}"><xsl:apply-templates select="s:heading/node()"/></a></h2><div class="why-prose why-prose--ink"><xsl:apply-templates select="s:problem | s:passage | s:p"/></div><div class="why-bench-stage"><xsl:apply-templates select="s:comparison"/></div></div></section></xsl:template>
  <xsl:template match="s:section[@id = 'safe' and parent::s:page[@id = 'why']]" priority="5"><section id="{@id}" class="section why-band why-band--vellum" aria-labelledby="{@id}-heading"><div class="wrap why-col"><h2 id="{@id}-heading" class="why-title"><a class="section__anchor" href="#{@id}"><xsl:apply-templates select="s:heading/node()"/></a></h2><div class="why-prose"><xsl:apply-templates select="s:problem | s:passage | s:p"/></div><div class="why-code-block"><xsl:apply-templates select="s:code"/></div></div></section></xsl:template>
  <xsl:template match="s:section[@id = 'density' and parent::s:page[@id = 'why']]" priority="5"><section id="{@id}" class="section why-band why-band--sand" aria-labelledby="{@id}-heading"><div class="wrap why-col"><h2 id="{@id}-heading" class="why-title"><a class="section__anchor" href="#{@id}"><xsl:apply-templates select="s:heading/node()"/></a></h2><div class="why-prose"><xsl:apply-templates select="s:problem | s:passage | s:p"/></div><dl class="why-strip why-strip--budget" aria-label="Measured session budget"><div class="why-strip__cell"><dt class="why-strip__val">{f:fact-by-id('memory.session.idle')}</dt><dd class="why-strip__label">empty isolated realm</dd></div><div class="why-strip__cell"><dt class="why-strip__val">{f:fact-by-id('memory.tinyscript.idle-1m')}</dt><dd class="why-strip__label">1,000,000 empty realms</dd></div><div class="why-strip__cell"><dt class="why-strip__val">{f:fact-by-id('round-robin.tinyscript.us')}</dt><dd class="why-strip__label">round-robin switch</dd></div><div class="why-strip__cell"><dt class="why-strip__val">0 B</dt><dd class="why-strip__label">RAM once offloaded</dd></div></dl></div></section></xsl:template>
  <xsl:template match="s:section[@id = 'early-days' and parent::s:page[@id = 'why']]" priority="5"><section id="{@id}" class="section why-band why-band--ink why-band--closing" aria-labelledby="{@id}-heading"><div class="wrap why-col"><h2 id="{@id}-heading" class="why-title why-title--ink"><a class="section__anchor" href="#{@id}"><xsl:apply-templates select="s:heading/node()"/></a></h2><div class="why-prose why-prose--ink"><xsl:apply-templates select="s:problem | s:passage | s:p"/></div><div class="why-t262-stage"><xsl:apply-templates select="s:progress"/></div><div class="why-closing-actions"><xsl:apply-templates select="s:actions"/></div></div></section></xsl:template>
  <!-- Full-width standalone tool layout for /compatibility/ (no 3-column docs shell or right TOC). -->
  <xsl:template match="s:page[@id = 'compatibility']" mode="main-content">
    <xsl:variable name="t262-all" select="doc(resolve-uri('../data/test262.xml', base-uri($site)))/b:progress/b:row[@id = 'all'][1]"/>
    <xsl:variable name="strict-done" select="xs:integer($t262-all/@done)"/>
    <xsl:variable name="strict-of" select="xs:integer($t262-all/@of)"/>
    <xsl:variable name="strict-pct" select="format-number($strict-done * 100 div $strict-of, '0.0')"/>
    <xsl:variable name="strict-skip" select="$strict-of - $strict-done"/>
    <xsl:variable name="no-strict-count" select="sum($compat/c:skips/c:skip[@selector = 'noStrict']/@count ! xs:integer(.))"/>
    <xsl:variable name="raw-count" select="sum($compat/c:skips/c:skip[@selector = 'raw']/@count ! xs:integer(.))"/>
    <xsl:variable name="flag-skip" select="$no-strict-count + $raw-count"/>
    <xsl:variable name="dda-skip" select="sum($compat/c:skips/c:skip[@selector = 'IsHTMLDDA']/@count ! xs:integer(.))"/>
    <xsl:variable name="path-skips" select="$compat/c:skips/c:skip[@selector-kind = 'path' and xs:integer(@count) gt 0]"/>
    <xsl:variable name="path-skip" select="sum($path-skips/@count ! xs:integer(.))"/>
    <xsl:call-template name="docs-wide-shell">
      <xsl:with-param name="body">
        <div class="compat-page">
          <header class="compat-hero" aria-labelledby="title">
            <div class="compat-hero__lead">
              <h1 id="title" class="compat-hero__title">{normalize-space(s:hero/s:headline)}</h1>
              <p class="compat-hero__sub"><strong>{$strict-pct}%</strong> of strict-mode test262 passes ({format-number($strict-done, '#,##0')} of {format-number($strict-of, '#,##0')}, 0 failures). Pick any of {format-number($compat/c:summary/@total, '#,##0')} pinned tests to run it live across four browser workers.
              </p>
            </div>
            <nav class="compat-hero__meta" aria-label="Compatibility page sections">
              <span class="compat-hero__chip compat-hero__chip--pass"><span class="compat-hero__dot" aria-hidden="true"/>
                {$strict-pct}% strict · 0 fail
              </span>
              <a class="compat-hero__anchor" href="#method">Method</a>
              <a class="compat-hero__anchor" href="#skips">Skipped ({format-number($compat/c:summary/@skip, '#,##0')})</a>
            </nav>
          </header>
          <section id="catalogue" class="compat-stage" aria-label="Interactive test262 explorer">
            <xsl:apply-templates select="s:section[@id = 'catalogue']/s:playground"/>
          </section>
          <div class="compat-ref">
            <section id="method" class="compat-ref__section" aria-labelledby="method-heading">
              <div class="compat-ref__head">
                <h2 id="method-heading">Method and pinned engines</h2>
                <p>
                  Every engine runs identical pinned bytes and harness helpers from static site assets at test262 commit
                  <a href="{$compat/@test262-repository}/tree/{$compat/@test262-commit}"><code>{substring($compat/@test262-commit, 1, 8)}</code></a>.
                  Nothing fetches from GitHub at run time.
                </p>
              </div>
              <dl class="compat-method-grid">
                <xsl:for-each select="s:section[@id = 'method']/s:list/s:item">
                  <div class="compat-method-card">
                    <dt>{normalize-space(s:term)}</dt>
                    <dd>{normalize-space(s:text)}</dd>
                  </div>
                </xsl:for-each>
              </dl>
              <div class="compat-table-wrap">
                <table class="compat-table">
                  <caption>Pinned engine versions loaded into dedicated Web Workers on this page.</caption>
                  <thead>
                    <tr>
                      <th scope="col">Engine</th>
                      <th scope="col">Version</th>
                      <th scope="col">Runtime</th>
                      <th scope="col">Timing split</th>
                      <th scope="col">Notes</th>
                    </tr>
                  </thead>
                  <tbody>
                    <xsl:for-each select="$compat/c:engines/c:engine">
                      <tr>
                        <td>
                          <strong>{@name}</strong>
                        </td>
                        <td>
                          <code>{@version}</code>
                        </td>
                        <td>{@runtime}</td>
                        <td>{if (@separates-compile = 'true') then 'Compile + run' else 'Combined'}</td>
                        <td>{normalize-space(.)}</td>
                      </tr>
                    </xsl:for-each>
                  </tbody>
                </table>
              </div>
            </section>
            <section id="skips" class="compat-ref__section" aria-labelledby="skips-heading">
              <div class="compat-ref__head">
                <h2 id="skips-heading">Skipped tests and scope</h2>
                <p>
                  The homepage reports <strong>{$strict-pct}%</strong> across {format-number($strict-of, '#,##0')} strict-mode tests ({format-number($strict-done, '#,##0')} passing, 0 failing, {format-number($strict-skip, '#,##0')} policy skips).
                  This catalogue indexes all {format-number($compat/c:summary/@total, '#,##0')} test262 files, including {format-number($flag-skip, '#,##0')} non-strict and raw tests, so every file stays inspectable and runnable.
                </p>
              </div>
              <div class="compat-skips-grid">
                <article class="compat-skip-bucket">
                  <div class="compat-skip-bucket__head">
                    <h3>Strict-mode only</h3>
                    <span class="compat-skip-bucket__count">{format-number($flag-skip, '#,##0')} tests</span>
                  </div>
                  <p>
                    tinyscript parses and executes strict-mode JavaScript only. The {format-number($no-strict-count, '#,##0')} <code>noStrict</code> and {format-number($raw-count, '#,##0')} <code>raw</code> tests check sloppy-mode behavior and are excluded from the strict-mode count.
                  </p>
                </article>
                <article class="compat-skip-bucket">
                  <div class="compat-skip-bucket__head">
                    <h3>Browser <code>document.all</code></h3>
                    <span class="compat-skip-bucket__count">{format-number($dda-skip, '#,##0')} tests</span>
                  </div>
                  <p>
                    Annex B's undetectable <code>document.all</code> host hook (<code>IsHTMLDDA</code>) exists only for legacy web browsers. tinyscript does not expose a DOM.
                  </p>
                </article>
                <article class="compat-skip-bucket">
                  <div class="compat-skip-bucket__head">
                    <h3>Sloppy-mode <code>eval</code> &amp; <code>Function</code></h3>
                    <span class="compat-skip-bucket__count">{format-number($path-skip, '#,##0')} tests</span>
                  </div>
                  <p>
                    Tests that construct non-strict code dynamically via indirect <code>eval</code>, <code>new Function</code>, or <code>ShadowRealm</code>. tinyscript compiles dynamic code in strict mode too.
                  </p>
                </article>
              </div>
              <details class="compat-skips-details">
                <summary>Inspect all {format-number($path-skip, '#,##0')} sloppy-mode test paths</summary>
                <ul class="compat-skips-paths" role="list">
                  <xsl:for-each select="$path-skips">
                    <li>
                      <button type="button" class="compat-skips-paths__link" data-skip-test="{@selector}">
                        <code>{@selector}</code>
                      </button>
                    </li>
                  </xsl:for-each>
                </ul>
                <p class="compat-skips-source">
                  Full machine-readable skip rules live in
                  <a href="https://github.com/tinyactors-dev/tinyactors/blob/{$compat/@tinyscript-commit}/tinyscript/test262/skips.xml"><code>tinyscript/test262/skips.xml</code></a>
                  at commit <code>{substring($compat/@tinyscript-commit, 1, 8)}</code>.
                </p>
              </details>
            </section>
          </div>
        </div>
      </xsl:with-param>
    </xsl:call-template>
  </xsl:template>
  <xsl:template match="s:page[@id = 'docs-anatomy']" mode="main-content">
    <xsl:param name="docs-base" as="xs:string" select="''" tunnel="yes"/>
    <xsl:variable name="region-count" select="count(f:bar-data(s:section[@id = 'regions']/s:layout)/*:region)"/>
    <xsl:variable name="docs-prefix" select="if ($docs-base != '') then $docs-base else '/docs'"/>
    <xsl:call-template name="docs-wide-shell">
      <xsl:with-param name="body">
        <div class="anatomy-page">
          <header class="anatomy-hero" aria-labelledby="title">
            <div class="anatomy-hero__lead">
              <h1 id="title" class="anatomy-hero__title">{normalize-space(s:hero/s:headline)}</h1>
              <p class="anatomy-hero__sub">
              One compiled image holds direct register bytecode (<code>tinyscript.bc</code>) alongside standard WebAssembly sections. Pick an image below to inspect every byte field and the C that writes and reads it.
            </p>
            </div>
            <nav class="anatomy-hero__meta" aria-label="Image anatomy sections">
              <a class="anatomy-hero__anchor" href="#regions">All {$region-count} regions</a>
              <a class="anatomy-hero__anchor" href="#imports">Imports</a>
              <a class="anatomy-hero__anchor" href="#debug">Debug info</a>
            </nav>
          </header>
          <section id="browser" class="anatomy-stage" aria-label="Interactive compiled image browser">
            <xsl:apply-templates select="s:section[@id = 'browser']/s:playground"/>
          </section>
          <div class="anatomy-ref">
            <section id="regions" class="anatomy-ref__section" aria-labelledby="regions-heading">
              <div class="anatomy-ref__head">
                <h2 id="regions-heading">
                  <xsl:apply-templates select="s:section[@id = 'regions']/s:heading/node()"/>
                </h2>
                <div class="anatomy-ref__copy">
                  <xsl:apply-templates select="s:section[@id = 'regions']/s:passage"/>
                </div>
              </div>
              <div class="anatomy-layout-card">
                <xsl:apply-templates select="s:section[@id = 'regions']/s:layout"/>
              </div>
            </section>
            <div class="anatomy-cards">
              <section id="imports" class="anatomy-card" aria-labelledby="imports-heading">
                <h2 id="imports-heading">
                  <xsl:apply-templates select="s:section[@id = 'imports']/s:heading/node()"/>
                </h2>
                <xsl:apply-templates select="s:section[@id = 'imports']/s:passage"/>
              </section>
              <section id="debug" class="anatomy-card" aria-labelledby="debug-heading">
                <h2 id="debug-heading">
                  <xsl:apply-templates select="s:section[@id = 'debug']/s:heading/node()"/>
                </h2>
                <xsl:apply-templates select="s:section[@id = 'debug']/s:passage"/>
              </section>
            </div>
            <nav class="anatomy-footer" aria-label="Related documentation">
              <a class="anatomy-footer__link" href="/architecture/#image">How images run</a>
              <a class="anatomy-footer__link" href="{$docs-prefix}/api/">C API reference</a>
              <a class="anatomy-footer__link" href="{$docs-prefix}/protocol/">Host protocol</a>
              <a class="anatomy-footer__link" href="/glossary/">Glossary</a>
            </nav>
          </div>
        </div>
      </xsl:with-param>
    </xsl:call-template>
  </xsl:template>
  <!-- Rich C API reference rendering for /docs/api/ generated directly from tinyscript/spec/api.xml. -->
  <xsl:template match="s:page[@id = 'docs-api']" mode="docs-rail">
    <div class="doc-rail-card">
      <div class="doc-rail-card__head">
        <span>MINIMAL 5-CALL HOST · C11</span>
      </div>
      <pre class="doc-rail-card__code">
        <code class="language-c" data-language="c">
          <xsl:text expand-text="no">ta_tinyscript_program_open(&amp;p_req, &amp;prog, &amp;d);
ta_tinyscript_engine_open(&amp;e_req, &amp;eng);
ta_tinyscript_session_open(&amp;s_req, &amp;sess);
ta_tinyscript_call(sess, &amp;call_req);
ta_tinyscript_run(sess, fuel, &amp;step);</xsl:text>
        </code>
      </pre>
      <div class="doc-rail-card__foot">Zero heap allocation when workspaces are caller-owned</div>
    </div>
    <div class="api-rail-legend">
      <p class="api-rail-legend__title">Threading &amp; lifetimes</p>
      <dl class="api-rail-legend__list">
        <div>
          <dt>
            <span class="api-thread-pill api-thread-pill--shared">shared</span>
          </dt>
          <dd>Immutable; read concurrently from any thread.</dd>
        </div>
        <div>
          <dt>
            <span class="api-thread-pill api-thread-pill--serialized">serialized</span>
          </dt>
          <dd>One host call at a time across the engine and its sessions.</dd>
        </div>
        <div>
          <dt>
            <span class="api-thread-pill api-thread-pill--single-caller">single-caller</span>
          </dt>
          <dd>Owned and stepped by one caller at a time.</dd>
        </div>
      </dl>
      <dl class="api-rail-legend__lifetimes">
        <div>
          <dt>
            <code>for-call</code>
          </dt>
          <dd>Valid until the call returns</dd>
        </div>
        <div>
          <dt>
            <code>until-next-engine-call</code>
          </dt>
          <dd>Invalidated by next engine call</dd>
        </div>
        <div>
          <dt>
            <code>for-owner-life</code>
          </dt>
          <dd>Must outlive the owning handle</dd>
        </div>
        <div>
          <dt>
            <code>owned</code>
          </dt>
          <dd>Ownership transferred</dd>
        </div>
      </dl>
    </div>
    <xsl:variable name="rail-toc" select="f:page-toc(.)"/>
    <xsl:if test="exists($rail-toc)">
      <nav class="doc-rail-toc" aria-label="On this page">
        <p class="doc-rail-toc__title">On this page</p>
        <xsl:call-template name="docs-toc-list">
          <xsl:with-param name="items" select="$rail-toc"/>
        </xsl:call-template>
      </nav>
    </xsl:if>
  </xsl:template>
  <xsl:template match="s:section[@id = 'objects' and parent::s:page[@id = 'docs-api']]">
    <xsl:variable name="ops-all" select="$api-spec/a:operations/a:operation"/>
    <xsl:variable name="rt-objs" select="$api-spec/a:objects/a:object[@phase = 'runtime' or not(@phase)]"/>
    <xsl:variable name="bt-objs" select="$api-spec/a:objects/a:object[@phase = 'build-time']"/>
    <section class="section api-section" id="objects" aria-labelledby="objects-heading">
      <div class="api-section__head">
        <h2 id="objects-heading">
          <xsl:value-of select="normalize-space(s:heading)"/>
        </h2>
        <span class="api-section__count">{count($api-spec/a:objects/a:object)} handles · {count($ops-all[@tier = 'core'])} core / {count($ops-all[@tier != 'core'])} low-level ops</span>
      </div>
      <p class="api-section__lede">
        <xsl:value-of select="normalize-space(s:p[1])"/>
      </p>
      <figure class="api-diagram" aria-label="Object lifecycle and ownership graph">
        <figcaption class="api-diagram__cap">Handle ownership and lifetimes. Build-time handles are optional when you run precompiled images.</figcaption>
        <svg class="api-diagram__svg" viewBox="0 0 740 288" role="img" aria-label="Build-time handles Compiler and Compilation produce an image opened by Program. Runtime handles Program and Engine both outlive Session.">
          <rect x="8" y="8" width="724" height="84" rx="10" class="ad-zone ad-zone--build"/>
          <text x="22" y="25" class="ad-zone-lbl">BUILD TIME · OPTIONAL ({count($bt-objs)} HANDLES)</text>
          <xsl:for-each select="$bt-objs">
            <xsl:variable name="x" select="22 + (position() - 1) * 280"/>
            <rect x="{$x}" y="34" width="244" height="48" rx="7" class="ad-node ad-node--slate"/>
            <text x="{$x + 12}" y="54" class="ad-title">{upper-case(substring(@name, 1, 1))}{substring(@name, 2)}</text>
            <text x="{$x + 232}" y="53" text-anchor="end" class="ad-edge-lbl">{@threading}</text>
            <text x="{$x + 12}" y="71" class="ad-sub">{@opens}{if (@closes) then ' → ' || substring-after(@closes, 'ta_tinyscript_') else ''}</text>
            <xsl:if test="position() lt last()">
              <path d="M{$x + 244} 58 H{$x + 272}" class="ad-arrow ad-arrow--dash"/>
              <polygon points="{$x + 272},54 {$x + 279},58 {$x + 272},62" class="ad-head"/>
            </xsl:if>
          </xsl:for-each>
          <rect x="582" y="34" width="136" height="48" rx="7" class="ad-node ad-node--ink"/>
          <text x="650" y="54" text-anchor="middle" class="ad-title ad-title--inv">Image bytes</text>
          <text x="650" y="71" text-anchor="middle" class="ad-sub ad-sub--gold">.tsb / .wasm</text>
          <path d="M546 58 H575" class="ad-arrow"/>
          <polygon points="575,54 582,58 575,62" class="ad-head"/>
          <rect x="8" y="106" width="724" height="174" rx="10" class="ad-zone ad-zone--run"/>
          <text x="22" y="123" class="ad-zone-lbl ad-zone-lbl--pine">RUNTIME · ZERO-COMPILER EMBEDDING ({count($rt-objs)} HANDLES)</text>
          <xsl:for-each select="$rt-objs[@outlived-by]">
            <xsl:variable name="x" select="22 + (position() - 1) * 356"/>
            <xsl:variable name="cx" select="$x + 170"/>
            <xsl:variable name="tone" select="if (@threading = 'shared') then 'pine' else 'amber'"/>
            <rect x="{$x}" y="134" width="340" height="54" rx="8" class="ad-node ad-node--{$tone}"/>
            <text x="{$x + 14}" y="156" class="ad-title">{upper-case(substring(@name, 1, 1))}{substring(@name, 2)}</text>
            <text x="{$x + 326}" y="155" text-anchor="end" class="ad-edge-lbl">{@threading}</text>
            <text x="{$x + 14}" y="174" class="ad-sub">{@opens} → {substring-after(@closes, 'ta_tinyscript_')}</text>
            <path d="M{$cx} 188 V215" class="ad-arrow ad-arrow--{$tone}"/>
            <polygon points="{$cx - 4},214 {$cx},221 {$cx + 4},214" class="ad-head ad-head--{$tone}"/>
            <text x="{$cx + 8}" y="206" class="ad-edge-lbl">outlives {@outlived-by}</text>
          </xsl:for-each>
          <xsl:for-each select="$rt-objs[not(@outlived-by)][1]">
            <rect x="86" y="222" width="568" height="46" rx="8" class="ad-node ad-node--session"/>
            <text x="104" y="242" class="ad-title">{upper-case(substring(@name, 1, 1))}{substring(@name, 2)}</text>
            <text x="638" y="241" text-anchor="end" class="ad-edge-lbl">{@threading}</text>
            <text x="104" y="258" class="ad-sub">{@opens} → {substring-after(@closes, 'ta_tinyscript_')}</text>
          </xsl:for-each>
        </svg>
      </figure>
      <div class="api-obj-grid api-obj-grid--compact">
        <xsl:for-each select="$api-spec/a:objects/a:object">
          <xsl:variable name="sec-id" select="if (@phase = 'build-time') then 'compiler' else string(@name)"/>
          <xsl:variable name="my-ops" select="$ops-all[@receiver = current()/@name or @name = current()/@opens or (current()/@name = 'session' and @name = 'ta_tinyscript_session_reload')]"/>
          <article class="api-obj-card api-obj-card--{@threading}{if (@phase = 'build-time') then ' api-obj-card--build' else ''}" id="obj-{@name}">
            <header class="api-obj-card__head">
              <h3>
                <a href="#{$sec-id}">{upper-case(substring(@name, 1, 1))}{substring(@name, 2)}</a>
              </h3>
              <span class="api-thread-pill api-thread-pill--{@threading}">{@threading}</span>
            </header>
            <p class="api-obj-card__type"><code>{@type}</code> · <span>{count($my-ops[@tier = 'core'])} core</span><xsl:if test="count($my-ops[@tier != 'core']) gt 0"> · <span>{count($my-ops[@tier != 'core'])} low-level</span></xsl:if></p>
            <p class="api-obj-card__desc">
              <xsl:apply-templates select="node()" mode="h-to-html">
                <xsl:with-param name="link-api-symbols" select="true()" tunnel="yes"/>
              </xsl:apply-templates>
            </p>
            <p class="api-obj-card__life">
              <a href="#op-{@opens}">
                <code>{@opens}</code>
              </a>
              <xsl:if test="@closes">
                <span> → </span>
                <a href="#op-{@closes}">
                  <code>{@closes}</code>
                </a>
              </xsl:if>
            </p>
          </article>
        </xsl:for-each>
      </div>
    </section>
  </xsl:template>
  <xsl:template name="render-api-op-card">
    <xsl:variable name="one-param" select="if (count(a:param) eq 1) then a:param[1]/@type || (if (ends-with(a:param[1]/@type, '*')) then '' else ' ') || a:param[1]/@name else ''"/>
    <xsl:variable name="sig" select="if (count(a:param) gt 1 or (count(a:param) eq 1 and string-length(@returns || ' ' || @name || '(' || $one-param || ');') gt 62)) then '&#xA;  ' || string-join(a:param ! (@type || (if (ends-with(@type, '*')) then '' else ' ') || @name), ',&#xA;  ') || '&#xA;' else if (count(a:param) eq 1) then $one-param else 'void'"/>
    <article class="api-op api-op--{@tier}" id="op-{@name}">
      <header class="api-op__head">
        <h4 class="api-op__name">
          <a href="#op-{@name}">
            <code>{@name}</code>
          </a>
        </h4>
        <div class="api-op__badges">
          <span class="api-tier api-tier--{@tier}">{if (@tier = 'core') then 'core' else 'low-level'}</span>
          <xsl:if test="@call">
            <a class="api-proto-link" href="/docs/protocol/#states">state table →</a>
          </xsl:if>
          <xsl:if test="@name = ('ta_tinyscript_program_open', 'ta_tinyscript_engine_open', 'ta_tinyscript_session_open', 'ta_tinyscript_session_reload', 'ta_tinyscript_collect')">
            <a class="api-proto-link" href="/docs/memory/">memory guide →</a>
          </xsl:if>
        </div>
      </header>
      <p class="api-op__summary">
        <xsl:apply-templates select="a:summary/node()" mode="h-to-html">
          <xsl:with-param name="link-api-symbols" select="true()" tunnel="yes"/>
        </xsl:apply-templates>
      </p>
      <pre class="api-op__sig" data-language="c">
        <code class="language-c" data-language="c">{@returns} {@name}({$sig});</code>
      </pre>
      <xsl:if test="exists(a:param)">
        <dl class="api-op__params">
          <xsl:for-each select="a:param">
            <div class="api-param-row">
              <dt class="api-param-row__meta">
                <code class="api-param-row__name">{@name}</code>
                <code class="api-param-row__type">{@type}</code>
                <xsl:if test="@direction = 'out'">
                  <span class="api-dir api-dir--out">out</span>
                </xsl:if>
                <xsl:if test="@lifetime and @lifetime != 'for-call'">
                  <span class="api-life">{@lifetime}</span>
                </xsl:if>
              </dt>
              <xsl:if test="normalize-space(.) != ''">
                <dd class="api-param-row__desc">
                  <xsl:apply-templates select="node()" mode="h-to-html">
                    <xsl:with-param name="link-api-symbols" select="true()" tunnel="yes"/>
                  </xsl:apply-templates>
                </dd>
              </xsl:if>
            </div>
          </xsl:for-each>
        </dl>
      </xsl:if>
      <xsl:if test="exists(a:details)">
        <details class="api-op-more">
          <summary class="api-op-more__summary">Details<xsl:if test="exists(a:details/a:status)"> &amp; status returns ({count(a:details/a:status)})</xsl:if></summary>
          <div class="api-op__details">
            <xsl:for-each select="a:details/(* except a:status)">
              <xsl:choose>
                <xsl:when test="self::a:note">
                  <div class="api-op__note" role="note">
                    <span class="api-op__note-k">Note</span>
                    <span>
                      <xsl:apply-templates select="node()" mode="h-to-html">
                        <xsl:with-param name="link-api-symbols" select="true()" tunnel="yes"/>
                      </xsl:apply-templates>
                    </span>
                  </div>
                </xsl:when>
                <xsl:otherwise>
                  <xsl:apply-templates select="." mode="h-to-html">
                    <xsl:with-param name="link-api-symbols" select="true()" tunnel="yes"/>
                  </xsl:apply-templates>
                </xsl:otherwise>
              </xsl:choose>
            </xsl:for-each>
            <xsl:if test="exists(a:details/a:status)">
              <div class="api-op__statuses">
                <p class="api-op__statuses-title">Notable status returns</p>
                <dl class="api-status-list">
                  <xsl:for-each select="a:details/a:status">
                    <div class="api-status-row">
                      <dt>
                        <a class="api-sym-link" href="#type-ta_tinyscript_status">
                          <code class="api-status-badge api-status-badge--{lower-case(substring-after(@code, 'TA_TINYSCRIPT_'))}">{@code}</code>
                        </a>
                      </dt>
                      <dd>
                        <xsl:apply-templates select="node()" mode="h-to-html">
                          <xsl:with-param name="link-api-symbols" select="true()" tunnel="yes"/>
                        </xsl:apply-templates>
                      </dd>
                    </div>
                  </xsl:for-each>
                </dl>
              </div>
            </xsl:if>
          </div>
        </details>
      </xsl:if>
    </article>
  </xsl:template>
  <xsl:template name="render-api-ops">
    <xsl:param name="ops" as="element(a:operation)*"/>
    <xsl:variable name="core-ops" select="$ops[@tier = 'core']"/>
    <xsl:variable name="low-ops" select="$ops[@tier != 'core']"/>
    <xsl:if test="exists($core-ops)">
      <div class="api-op-list">
        <xsl:for-each select="$core-ops">
          <xsl:call-template name="render-api-op-card"/>
        </xsl:for-each>
      </div>
    </xsl:if>
    <xsl:if test="exists($low-ops)">
      <details class="api-group-drawer">
        <summary class="api-group-drawer__summary">
          <span>Low-level operations</span>
          <span class="api-group-drawer__count">{count($low-ops)} {if (count($low-ops) eq 1) then 'function' else 'functions'}</span>
        </summary>
        <div class="api-group-drawer__body">
          <div class="api-op-list">
            <xsl:for-each select="$low-ops">
              <xsl:call-template name="render-api-op-card"/>
            </xsl:for-each>
          </div>
        </div>
      </details>
    </xsl:if>
  </xsl:template>
  <xsl:template match="s:section[@id = ('program', 'engine', 'session', 'compiler', 'utilities', 'datamodel') and parent::s:page[@id = 'docs-api']]">
    <xsl:variable name="ops-all" select="$api-spec/a:operations/a:operation"/>
    <xsl:variable name="ops-program" select="$ops-all[@receiver = 'program' or @name = 'ta_tinyscript_program_open']"/>
    <xsl:variable name="ops-engine" select="$ops-all[@receiver = 'engine' or @name = 'ta_tinyscript_engine_open']"/>
    <xsl:variable name="ops-session" select="$ops-all[@receiver = 'session' or @name = ('ta_tinyscript_session_open', 'ta_tinyscript_session_reload')]"/>
    <xsl:variable name="ops-compiler" select="$ops-all[@receiver = ('compiler', 'compilation') or @name = ('ta_tinyscript_compile', 'ta_tinyscript_compiler_init', 'ta_tinyscript_compile_begin', 'ta_tinyscript_merge', 'ta_tinyscript_runtime_image')]"/>
    <xsl:variable name="ops-datamodel" select="$ops-all[starts-with(@name, 'ta_tinyscript_datamodel_')]"/>
    <xsl:variable name="ops-utilities" select="$ops-all[not(@name = ($ops-program/@name, $ops-engine/@name, $ops-session/@name, $ops-compiler/@name, $ops-datamodel/@name))]"/>
    <xsl:variable name="ops" select="if (@id = 'program') then $ops-program else if (@id = 'engine') then $ops-engine else if (@id = 'session') then $ops-session else if (@id = 'compiler') then $ops-compiler else if (@id = 'datamodel') then $ops-datamodel else $ops-utilities"/>
    <section class="section api-section" id="{@id}" aria-labelledby="{@id}-heading">
      <div class="api-section__head">
        <h2 id="{@id}-heading">
          <xsl:value-of select="normalize-space(s:heading)"/>
        </h2>
        <span class="api-section__count">{count($ops[@tier = 'core'])} core<xsl:if test="count($ops[@tier != 'core']) gt 0"> · {count($ops[@tier != 'core'])} low-level</xsl:if></span>
      </div>
      <p class="api-section__lede">
        <xsl:value-of select="normalize-space(s:p[1])"/>
      </p>
      <xsl:choose>
        <xsl:when test="@id = 'utilities'">
          <details class="api-group-drawer" id="util-utf8">
            <summary class="api-group-drawer__summary">
              <span>UTF-8 / UTF-16LE transcoding</span>
              <span class="api-group-drawer__count">{count($ops[@group = 'utf8'])} functions</span>
            </summary>
            <div class="api-group-drawer__body">
              <div class="api-op-list">
                <xsl:for-each select="$ops[@group = 'utf8']">
                  <xsl:call-template name="render-api-op-card"/>
                </xsl:for-each>
              </div>
            </div>
          </details>
          <details class="api-group-drawer" id="util-cbor-read">
            <summary class="api-group-drawer__summary">
              <span>CBOR reader &amp; frame decoder</span>
              <span class="api-group-drawer__count">{count($ops[@group = 'cbor-read'])} functions</span>
            </summary>
            <div class="api-group-drawer__body">
              <div class="api-op-list">
                <xsl:for-each select="$ops[@group = 'cbor-read']">
                  <xsl:call-template name="render-api-op-card"/>
                </xsl:for-each>
              </div>
            </div>
          </details>
          <details class="api-group-drawer" id="util-cbor-write">
            <summary class="api-group-drawer__summary">
              <span>CBOR writer &amp; frame encoder</span>
              <span class="api-group-drawer__count">{count($ops[@group = 'cbor-write'])} functions</span>
            </summary>
            <div class="api-group-drawer__body">
              <div class="api-op-list">
                <xsl:for-each select="$ops[@group = 'cbor-write']">
                  <xsl:call-template name="render-api-op-card"/>
                </xsl:for-each>
              </div>
            </div>
          </details>
        </xsl:when>
        <xsl:otherwise>
          <xsl:call-template name="render-api-ops">
            <xsl:with-param name="ops" select="$ops"/>
          </xsl:call-template>
        </xsl:otherwise>
      </xsl:choose>
    </section>
  </xsl:template>
  <xsl:template match="s:section[@id = 'enums' and parent::s:page[@id = 'docs-api']]">
    <section class="section api-section" id="enums" aria-labelledby="enums-heading">
      <div class="api-section__head">
        <h2 id="enums-heading">
          <xsl:value-of select="normalize-space(s:heading)"/>
        </h2>
        <span class="api-section__count">{count($api-spec/a:types/a:enum)} enums</span>
      </div>
      <p class="api-section__lede">
        <xsl:value-of select="normalize-space(s:p[1])"/>
      </p>
      <xsl:for-each select="$api-spec/a:types/a:enum[@name = 'ta_tinyscript_status']">
        <article class="api-enum-card api-enum-card--wide" id="type-{@name}">
          <h3 class="api-enum-card__name">
            <code>{@name}</code>
          </h3>
          <div class="table-wrap">
            <table class="api-enum-table api-enum-table--status">
              <thead>
                <tr>
                  <th scope="col">Constant</th>
                  <th scope="col">Val</th>
                  <th scope="col">Meaning</th>
                  <th scope="col">Host action</th>
                </tr>
              </thead>
              <tbody>
                <xsl:for-each select="a:constant">
                  <xsl:variable name="ps" select="$proto/p:states/p:status[@c-name = current()/@name][1]"/>
                  <tr>
                    <td>
                      <code>
                        <xsl:for-each select="tokenize(@name, '_')">
                          <xsl:if test="position() gt 1">_<wbr/></xsl:if>
                          <xsl:value-of select="."/>
                        </xsl:for-each>
                      </code>
                    </td>
                    <td>
                      <code>{@value}</code>
                    </td>
                    <td>
                      <xsl:choose>
                        <xsl:when test="normalize-space(.) != ''">
                          <xsl:apply-templates select="node()" mode="h-to-html">
                            <xsl:with-param name="link-api-symbols" select="true()" tunnel="yes"/>
                          </xsl:apply-templates>
                        </xsl:when>
                        <xsl:when test="exists($ps)">
                          <xsl:apply-templates select="$ps/p:meaning/node()" mode="h-to-html">
                            <xsl:with-param name="link-api-symbols" select="true()" tunnel="yes"/>
                          </xsl:apply-templates>
                        </xsl:when>
                      </xsl:choose>
                    </td>
                    <td>
                      <xsl:if test="exists($ps/p:host-action)">
                        <xsl:apply-templates select="$ps/p:host-action/node()" mode="h-to-html">
                          <xsl:with-param name="link-api-symbols" select="true()" tunnel="yes"/>
                        </xsl:apply-templates>
                      </xsl:if>
                    </td>
                  </tr>
                </xsl:for-each>
              </tbody>
            </table>
          </div>
        </article>
      </xsl:for-each>
      <div class="api-enum-drawers">
        <xsl:for-each select="$api-spec/a:types/a:enum[@name != 'ta_tinyscript_status']">
          <details class="api-struct" id="type-{@name}">
            <summary class="api-struct__summary">
              <code>enum {@name}</code>
              <span class="api-struct__count">{count(a:constant)} values</span>
            </summary>
            <div class="table-wrap">
              <table class="api-enum-table">
                <thead>
                  <tr>
                    <th scope="col">Constant</th>
                    <th scope="col">Val</th>
                    <th scope="col">Meaning</th>
                  </tr>
                </thead>
                <tbody>
                  <xsl:for-each select="a:constant">
                    <tr>
                      <td>
                        <code>
                          <xsl:for-each select="tokenize(@name, '_')">
                            <xsl:if test="position() gt 1">_<wbr/></xsl:if>
                            <xsl:value-of select="."/>
                          </xsl:for-each>
                        </code>
                      </td>
                      <td>
                        <code>{@value}</code>
                      </td>
                      <td>
                        <xsl:apply-templates select="node()" mode="h-to-html">
                          <xsl:with-param name="link-api-symbols" select="true()" tunnel="yes"/>
                        </xsl:apply-templates>
                      </td>
                    </tr>
                  </xsl:for-each>
                </tbody>
              </table>
            </div>
          </details>
        </xsl:for-each>
      </div>
    </section>
  </xsl:template>
  <xsl:template match="s:section[@id = 'structs' and parent::s:page[@id = 'docs-api']]">
    <xsl:variable name="key-structs" select="()"/>
    <section class="section api-section" id="structs" aria-labelledby="structs-heading">
      <div class="api-section__head">
        <h2 id="structs-heading">
          <xsl:value-of select="normalize-space(s:heading)"/>
        </h2>
        <span class="api-section__count">{count($api-spec/a:types/a:record)} structs</span>
      </div>
      <p class="api-section__lede">
        <xsl:value-of select="normalize-space(s:p[1])"/>
      </p>
      <div class="api-struct-list">
        <xsl:for-each select="$api-spec/a:types/a:record">
          <details class="api-struct" id="type-{@name}">
            <xsl:if test="@name = $key-structs">
              <xsl:attribute name="open">open</xsl:attribute>
            </xsl:if>
            <summary class="api-struct__summary">
              <code>{@kind} {@name}</code>
              <span class="api-struct__count">{count(a:field)} fields</span>
              <xsl:if test="@name = 'ta_tinyscript_allocator'">
                <a class="api-proto-link" href="/docs/memory/#allocator">memory guide →</a>
              </xsl:if>
            </summary>
            <div class="table-wrap">
              <table class="api-enum-table api-field-table">
                <thead>
                  <tr>
                    <th scope="col">Field</th>
                    <th scope="col">Type</th>
                    <th scope="col">Meaning</th>
                  </tr>
                </thead>
                <tbody>
                  <xsl:for-each select="a:field">
                    <tr>
                      <td>
                        <code>{@name}</code>
                      </td>
                      <td>
                        <code>{@type}</code>
                        <xsl:if test="@lifetime and @lifetime != 'for-call'">
                          <span class="api-life">{@lifetime}</span>
                        </xsl:if>
                      </td>
                      <td>
                        <xsl:apply-templates select="node()" mode="h-to-html">
                          <xsl:with-param name="link-api-symbols" select="true()" tunnel="yes"/>
                        </xsl:apply-templates>
                      </td>
                    </tr>
                  </xsl:for-each>
                </tbody>
              </table>
            </div>
          </details>
        </xsl:for-each>
      </div>
    </section>
  </xsl:template>
  <xsl:template match="s:section[@id = 'frames' and parent::s:page[@id = 'docs-protocol']]" priority="3">
    <section id="frames" class="section proto-section" aria-labelledby="frames-heading">
      <div class="wrap">
        <header class="section__head">
          <h2 id="frames-heading">
            <a class="section__anchor" href="#frames">Request and reply frames</a>
          </h2>
        </header>
        <p class="proto-lead">Definite-length CBOR arrays with frame kind 0 to 4 in slot 0.</p>
        <div class="table-wrap">
          <table class="table proto-table proto-kv-table proto-frames-table">
            <thead>
              <tr>
                <th scope="col">Frame</th>
                <th scope="col">Syntax &amp; meaning</th>
              </tr>
            </thead>
            <tbody>
              <xsl:for-each select="$proto/p:frames/p:frame">
                <tr>
                  <td class="proto-kv-key">
                    <div class="proto-kv-head">
                      <span class="proto-pill proto-pill--tag">{@tag}</span>
                      <strong>{p:name}</strong>
                    </div>
                    <span class="proto-pill proto-pill--{@direction}">{if (@direction = 'engine-to-host') then 'engine → host' else 'host → engine'}</span>
                  </td>
                  <td class="proto-kv-val">
                    <div class="proto-kv-sig">
                      <code>{p:syntax}</code>
                    </div>
                    <p class="proto-kv-desc">
                      <xsl:apply-templates select="p:description/node()" mode="h-to-html"/>
                    </p>
                  </td>
                </tr>
              </xsl:for-each>
            </tbody>
          </table>
        </div>
        <details class="proto-disclosure">
          <summary class="proto-disclosure__summary">
            <span>Error reconstruction rules</span>
            <span class="proto-disclosure__count">{count($proto/p:frames/p:error-mapping/p:class)} classes · {count($proto/p:frames/p:error-mapping/p:rule)} rules</span>
          </summary>
          <div class="proto-disclosure__body">
            <p class="proto-inline-classes">
              <strong>Built-in classes: </strong>
              <xsl:for-each select="$proto/p:frames/p:error-mapping/p:class">
                <code>{.}</code>
                <xsl:if test="position() != last()"/>
              </xsl:for-each>
            </p>
            <ul class="proto-rules">
              <xsl:for-each select="$proto/p:frames/p:error-mapping/p:rule">
                <li>
                  <xsl:apply-templates select="node()" mode="h-to-html"/>
                </li>
              </xsl:for-each>
            </ul>
          </div>
        </details>
      </div>
    </section>
  </xsl:template>
  <xsl:template match="s:section[@id = 'wire' and parent::s:page[@id = 'docs-protocol']]" priority="3">
    <section id="wire" class="section proto-section" aria-labelledby="wire-heading">
      <div class="wrap">
        <header class="section__head">
          <h2 id="wire-heading">
            <a class="section__anchor" href="#wire">Wire encoding and values</a>
          </h2>
        </header>
        <p class="proto-lead">Definite-length CBOR (RFC 8949) with minimal encodings. Click any type for encode and decode rules.</p>
        <div class="wire-grid">
          <xsl:for-each select="$proto/p:wire/p:types/p:type">
            <xsl:variable name="short-name" select="                 if (@id = 'safe-integer') then 'Safe integer'                 else if (@id = 'float') then 'Float (−0, ±∞, NaN)'                 else if (@id = 'object') then 'Plain object'                 else if (@id = 'bytes') then 'Uint8Array'                 else if (@id = 'shared') then 'SharedArrayBuffer'                 else string(p:name)"/>
            <xsl:variable name="short-wire" select="                 if (@id = 'safe-integer') then 'Major 0 / 1'                 else if (@id = 'float') then '0xfb (f64)'                 else if (@id = 'bigint') then 'Tag 2 / 3 + bytes'                 else if (@id = 'string') then 'Major 3 (UTF-8)'                 else if (@id = 'boolean') then '0xf4 / 0xf5'                 else if (@id = 'null') then '0xf6'                 else if (@id = 'undefined') then '0xf7'                 else if (@id = 'array') then 'Major 4 (array)'                 else if (@id = 'object') then 'Major 5 (map)'                 else if (@id = 'bytes') then 'Major 2 (bytes)'                 else if (@id = 'shared') then 'Tag 42000 [id]'                 else f:clean-spec-text(string(p:cbor))"/>
            <details class="wire-card">
              <summary class="wire-card__summary">
                <span class="wire-card__name">
                  <xsl:value-of select="$short-name"/>
                </span>
                <code class="wire-card__tag">
                  <xsl:value-of select="$short-wire"/>
                </code>
              </summary>
              <div class="wire-card__body">
                <div class="wire-card__row">
                  <strong>CBOR</strong>
                  <p>
                    <xsl:value-of select="f:clean-spec-text(string(p:cbor))"/>
                  </p>
                </div>
                <div class="wire-card__row">
                  <strong>Encode</strong>
                  <p>
                    <xsl:apply-templates select="p:encode/node()" mode="h-to-html"/>
                  </p>
                </div>
                <div class="wire-card__row">
                  <strong>Decode</strong>
                  <p>
                    <xsl:apply-templates select="p:decode/node()" mode="h-to-html"/>
                  </p>
                </div>
              </div>
            </details>
          </xsl:for-each>
        </div>
        <details class="proto-disclosure">
          <summary class="proto-disclosure__summary">
            <span>Wire invariants</span>
            <span class="proto-disclosure__count">
              <xsl:value-of select="concat(count($proto/p:wire/p:rule), ' rules')"/>
            </span>
          </summary>
          <div class="proto-disclosure__body">
            <dl class="proto-inv-list">
              <xsl:for-each select="$proto/p:wire/p:rule">
                <div class="proto-inv-item">
                  <dt>
                    <code>
                      <xsl:value-of select="@name"/>
                    </code>
                  </dt>
                  <dd>
                    <xsl:apply-templates select="node()" mode="h-to-html"/>
                  </dd>
                </div>
              </xsl:for-each>
            </dl>
          </div>
        </details>
        <details class="proto-disclosure">
          <summary class="proto-disclosure__summary">
            <span>Rejected wire inputs</span>
            <span class="proto-disclosure__count">
              <xsl:value-of select="concat(count($proto/p:wire/p:rejected/p:item), ' cases')"/>
            </span>
          </summary>
          <div class="proto-disclosure__body">
            <div class="proto-stack proto-stack--tight">
              <xsl:for-each select="$proto/p:wire/p:rejected/p:item">
                <div class="proto-rejected">
                  <div class="proto-rejected__head">
                    <strong>
                      <xsl:value-of select="f:clean-spec-text(@case)"/>
                    </strong>
                    <code class="proto-status-chip">
                      <xsl:value-of select="@status"/>
                    </code>
                  </div>
                  <p>
                    <xsl:apply-templates select="node()" mode="h-to-html"/>
                  </p>
                </div>
              </xsl:for-each>
            </div>
          </div>
        </details>
      </div>
    </section>
  </xsl:template>
  <xsl:template match="s:section[@id = 'methods' and parent::s:page[@id = 'docs-protocol']]" priority="3">
    <section id="methods" class="section proto-section" aria-labelledby="methods-heading">
      <div class="wrap">
        <header class="section__head">
          <h2 id="methods-heading">
            <a class="section__anchor" href="#methods">Built-in and custom service methods</a>
          </h2>
        </header>
        <div class="proto-lead proto-prose">
          <xsl:apply-templates select="$proto/p:methods/p:summary/node()" mode="h-to-html"/>
        </div>
        <div class="table-wrap">
          <table class="table proto-table proto-kv-table proto-methods-table">
            <thead>
              <tr>
                <th scope="col">Method</th>
                <th scope="col">Signature &amp; behavior</th>
              </tr>
            </thead>
            <tbody>
              <xsl:for-each select="$proto/p:methods/p:method">
                <tr>
                  <td class="proto-kv-key">
                    <div class="proto-kv-head">
                      <code class="proto-method-name">{@name}</code>
                    </div>
                    <span class="proto-pill proto-pill--mode-{@mode}">{@mode}</span>
                  </td>
                  <td class="proto-kv-val">
                    <div class="proto-kv-sig">
                      <code>{p:arguments}</code>
                      <span class="proto-kv-arrow" aria-hidden="true"> → </span>
                      <span class="proto-kv-ret">{p:result}</span>
                    </div>
                    <xsl:if test="normalize-space(p:description) != ''">
                      <p class="proto-kv-desc">
                        <xsl:apply-templates select="p:description/node()" mode="h-to-html"/>
                      </p>
                    </xsl:if>
                    <details class="ref-note-more">
                      <summary>Constraints &amp; buffers</summary>
                      <div class="proto-method-detail">
                        <div class="proto-method-detail__block">
                          <strong>Constraints:</strong>
                          <xsl:apply-templates select="p:constraints/node()" mode="h-to-html"/>
                        </div>
                        <div class="proto-method-detail__block">
                          <strong>Buffers:</strong>
                          <xsl:apply-templates select="p:buffers/node()" mode="h-to-html"/>
                        </div>
                      </div>
                    </details>
                  </td>
                </tr>
              </xsl:for-each>
            </tbody>
          </table>
        </div>
      </div>
    </section>
  </xsl:template>
  <xsl:template match="s:section[@id = 'globals' and parent::s:page[@id = 'docs-protocol']]" priority="3">
    <section id="globals" class="section proto-section" aria-labelledby="globals-heading">
      <div class="wrap">
        <header class="section__head">
          <h2 id="globals-heading">
            <a class="section__anchor" href="#globals">Session slots and globals exchange</a>
          </h2>
        </header>
        <p class="proto-lead">
          <xsl:apply-templates select="$proto/p:globals-exchange/p:summary/node()" mode="h-to-html"/>
        </p>
        <div class="table-wrap">
          <table class="table proto-table proto-globals-table">
            <thead>
              <tr>
                <th scope="col">Key</th>
                <th scope="col">Shape</th>
                <th scope="col">Meaning</th>
              </tr>
            </thead>
            <tbody>
              <xsl:for-each select="$proto/p:globals-exchange/p:entry">
                <tr>
                  <td>
                    <code>"{@key}"</code>
                  </td>
                  <td>
                    <code class="proto-shape-code">{@shape}</code>
                  </td>
                  <td>
                    <xsl:apply-templates select="node()" mode="h-to-html"/>
                  </td>
                </tr>
              </xsl:for-each>
            </tbody>
          </table>
        </div>
        <details class="proto-disclosure">
          <summary class="proto-disclosure__summary">
            <span>Globals exchange rules</span>
            <span class="proto-disclosure__count">{count($proto/p:globals-exchange/p:rule)} rules</span>
          </summary>
          <div class="proto-disclosure__body">
            <ul class="proto-rules">
              <xsl:for-each select="$proto/p:globals-exchange/p:rule">
                <li>
                  <xsl:apply-templates select="node()" mode="h-to-html"/>
                </li>
              </xsl:for-each>
            </ul>
          </div>
        </details>
      </div>
    </section>
  </xsl:template>
  <xsl:template match="s:section[@id = 'buffers' and parent::s:page[@id = 'docs-protocol']]" priority="3">
    <section id="buffers" class="section proto-section" aria-labelledby="buffers-heading">
      <div class="wrap">
        <header class="section__head">
          <h2 id="buffers-heading">
            <a class="section__anchor" href="#buffers">Buffer ownership, lifetimes and sizing</a>
          </h2>
        </header>
        <p class="proto-lead">
          <xsl:apply-templates select="$proto/p:buffers/p:summary/node()" mode="h-to-html"/>
        </p>
        <div class="table-wrap">
          <table class="table proto-table proto-kv-table proto-buffers-table">
            <thead>
              <tr>
                <th scope="col">Buffer</th>
                <th scope="col">Ownership &amp; sizing</th>
              </tr>
            </thead>
            <tbody>
              <xsl:for-each select="$proto/p:buffers/p:buffer">
                <tr>
                  <td class="proto-kv-key">
                    <div class="proto-kv-head">
                      <strong>{p:name}</strong>
                    </div>
                    <span class="proto-pill">{@sharing}</span>
                  </td>
                  <td class="proto-kv-val">
                    <xsl:if test="normalize-space(p:api) != ''">
                      <div class="proto-kv-sig">
                        <code class="proto-api-sub">{p:api}</code>
                      </div>
                    </xsl:if>
                    <p class="proto-kv-desc">
                      <xsl:apply-templates select="p:owner/node()" mode="h-to-html"/>
                    </p>
                    <details class="ref-note-more">
                      <summary>Lifetime &amp; limits</summary>
                      <div class="proto-method-detail">
                        <div class="proto-method-detail__block">
                          <strong>Lifetime:</strong>
                          <xsl:apply-templates select="p:lifetime/node()" mode="h-to-html"/>
                          <xsl:apply-templates select="p:disjoint-from/node()" mode="h-to-html"/>
                        </div>
                        <div class="proto-method-detail__block">
                          <strong>Sizing:</strong>
                          <xsl:apply-templates select="p:sizing/node()" mode="h-to-html"/>
                          <xsl:apply-templates select="p:on-limit/node()" mode="h-to-html"/>
                        </div>
                      </div>
                    </details>
                  </td>
                </tr>
              </xsl:for-each>
            </tbody>
          </table>
        </div>
        <details class="proto-disclosure">
          <summary class="proto-disclosure__summary">
            <span>Buffer invariants</span>
            <span class="proto-disclosure__count">{count($proto/p:buffers/p:invariant)} invariants</span>
          </summary>
          <div class="proto-disclosure__body">
            <dl class="proto-inv-list">
              <xsl:for-each select="$proto/p:buffers/p:invariant">
                <div class="proto-inv-item">
                  <dt>
                    <code>{@name}</code>
                  </dt>
                  <dd>
                    <xsl:apply-templates select="node()" mode="h-to-html"/>
                  </dd>
                </div>
              </xsl:for-each>
            </dl>
          </div>
        </details>
      </div>
    </section>
  </xsl:template>
  <xsl:template match="s:section[@id = 'states' and parent::s:page[@id = 'docs-protocol']]" priority="3">
    <xsl:variable name="trs" select="$proto/p:states/p:transitions/p:transition"/>
    <xsl:variable name="parked" select="$proto/p:states/p:status[@kind = 'parked']"/>
    <xsl:variable name="terminal" select="$proto/p:states/p:status[@kind = 'terminal']"/>
    <xsl:variable name="errors" select="$proto/p:states/p:status[@kind = 'error']"/>
    <section id="states" class="section proto-section" aria-labelledby="states-heading">
      <div class="wrap">
        <header class="section__head">
          <h2 id="states-heading">
            <a class="section__anchor" href="#states">Invocation states and transitions</a>
          </h2>
        </header>
        <p class="proto-lead">
          <xsl:apply-templates select="$proto/p:states/p:summary/node()" mode="h-to-html"/>
        </p>
        <figure class="api-diagram proto-state-diagram" aria-label="Host protocol state machine">
          <figcaption class="api-diagram__cap">Session state machine ({count($proto/p:states/p:status)} states, {count($trs)} transitions): every parked state returns to <code>OK</code> via <code>run</code>, <code>reply</code> or <code>resume</code>.</figcaption>
          <svg class="api-diagram__svg" viewBox="0 0 760 286" role="img" aria-label="State machine diagram from OK (running) to five parked states (YIELD, EFFECT, NOTIFY, WAITING, SUSPENDED), two terminal states (DONE, THROWN), and four error states (INVALID, UNSUPPORTED, LIMIT, TRAP).">
            <text x="86" y="20" text-anchor="middle" class="ad-zone-lbl ad-zone-lbl--pine">RUNNING</text>
            <text x="336" y="20" text-anchor="middle" class="ad-zone-lbl">PARKED ({count($parked)})</text>
            <text x="626" y="20" text-anchor="middle" class="ad-zone-lbl">TERMINAL &amp; ERROR</text>
            <rect x="16" y="106" width="140" height="72" rx="10" class="ad-node ad-node--pine"/>
            <text x="86" y="136" text-anchor="middle" class="ad-title">OK</text>
            <text x="86" y="154" text-anchor="middle" class="ad-sub">run(fuel)</text>
            <text x="86" y="169" text-anchor="middle" class="ad-edge-lbl">{count($trs[@from = 'OK'])} edges out</text>
            <path d="M156 142 H198" class="ad-arrow ad-arrow--pine"/>
            <path d="M198 52 V252" class="ad-arrow"/>
            <xsl:for-each select="$parked">
              <xsl:variable name="y" select="32 + (position() - 1) * 49"/>
              <xsl:variable name="cy" select="$y + 20"/>
              <xsl:variable name="out-n" select="count($trs[@from = current()/@name])"/>
              <xsl:variable name="back-call" select="if (@name = ('EFFECT', 'WAITING')) then 'reply → run' else if (@name = 'SUSPENDED') then 'resume → run' else 'run()'"/>
              <path d="M198 {$cy} H222" class="ad-arrow"/>
              <polygon points="222,{$cy - 4} 229,{$cy} 222,{$cy + 4}" class="ad-head"/>
              <rect x="230" y="{$y}" width="214" height="40" rx="7" class="ad-node ad-node--amber"/>
              <text x="242" y="{$y + 18}" class="ad-branch-tag ad-branch-tag--amber">{@name}</text>
              <text x="434" y="{$y + 18}" text-anchor="end" class="ad-edge-lbl">{$out-n} edges</text>
              <text x="242" y="{$y + 33}" class="ad-sub">{$back-call}</text>
            </xsl:for-each>
            <path d="M444 142 H486" class="ad-arrow ad-arrow--dash"/>
            <path d="M486 58 V246" class="ad-arrow ad-arrow--dash"/>
            <xsl:for-each select="$terminal">
              <xsl:variable name="y" select="34 + (position() - 1) * 54"/>
              <xsl:variable name="cy" select="$y + 22"/>
              <xsl:variable name="cls" select="if (@name = 'DONE') then 'pine' else 'rust'"/>
              <path d="M486 {$cy} H506" class="ad-arrow ad-arrow--{$cls}"/>
              <polygon points="506,{$cy - 4} 513,{$cy} 506,{$cy + 4}" class="ad-head ad-head--{$cls}"/>
              <rect x="514" y="{$y}" width="230" height="44" rx="7" class="ad-node ad-node--{$cls}"/>
              <text x="528" y="{$y + 20}" class="ad-branch-tag ad-branch-tag--{$cls}">{@name}</text>
              <text x="732" y="{$y + 20}" text-anchor="end" class="ad-edge-lbl">{count($trs[@from = current()/@name])} edges</text>
              <text x="528" y="{$y + 35}" class="ad-sub">{if (@name = 'DONE') then 'read result · end_job / call' else 'read exception · end_job / call'}</text>
            </xsl:for-each>
            <path d="M486 212 H506" class="ad-arrow ad-arrow--rust"/>
            <polygon points="506,208 513,212 506,216" class="ad-head ad-head--rust"/>
            <rect x="514" y="152" width="230" height="120" rx="8" class="ad-node ad-node--neutral"/>
            <text x="528" y="172" class="ad-zone-lbl">ERROR STATUSES ({count($errors)})</text>
            <xsl:for-each select="$errors">
              <xsl:variable name="ey" select="194 + (position() - 1) * 21"/>
              <text x="528" y="{$ey}" class="ad-branch-tag ad-branch-tag--rust">{@name}</text>
              <text x="732" y="{$ey}" text-anchor="end" class="ad-edge-lbl">={@value} · {count($trs[@to = current()/@name])} in</text>
            </xsl:for-each>
          </svg>
        </figure>
        <div class="table-wrap">
          <table class="table proto-table proto-states-table">
            <thead>
              <tr>
                <th scope="col">Status</th>
                <th scope="col">Meaning &amp; host action</th>
              </tr>
            </thead>
            <tbody>
              <xsl:for-each select="$proto/p:states/p:status">
                <tr>
                  <td class="proto-state-cell">
                    <div class="proto-state-name">
                      <code>{if (@c-name) then @c-name else @name}</code>
                      <xsl:if test="@value">
                        <xsl:value-of select="' '"/>
                        <xsl:value-of select="@value"/>
                      </xsl:if>
                    </div>
                    <span class="proto-pill proto-pill--kind-{@kind}">{@kind}</span>
                  </td>
                  <td class="proto-state-desc">
                    <p class="proto-state-meaning">
                      <xsl:apply-templates select="p:meaning/node()" mode="h-to-html"/>
                    </p>
                    <p class="proto-state-action">
                      <strong>Host action: </strong>
                      <xsl:apply-templates select="p:host-action/node()" mode="h-to-html"/>
                    </p>
                  </td>
                </tr>
              </xsl:for-each>
            </tbody>
          </table>
        </div>
        <details class="proto-disclosure">
          <summary class="proto-disclosure__summary">
            <span>State transition matrix</span>
            <span class="proto-disclosure__count">{count($trs)} transitions · {count(distinct-values($trs/@from))} states</span>
          </summary>
          <div class="proto-disclosure__body">
            <xsl:for-each-group select="$trs" group-by="@from">
              <div class="proto-tr-group">
                <h3 class="proto-tr-group__title">From <code>{current-grouping-key()}</code><span class="proto-tr-group__count">{count(current-group())}</span></h3>
                <ul class="proto-tr-list" role="list">
                  <xsl:for-each-group select="current-group()" group-by="concat(@call, '|', normalize-space(.))">
                    <li class="proto-tr-item">
                      <div class="proto-tr-item__sig">
                        <code>{current-group()[1]/@call}</code>
                        <span class="proto-tr-arrow" aria-hidden="true">→</span>
                        <xsl:for-each select="current-group()">
                          <code class="proto-status-chip">{@to}</code>
                        </xsl:for-each>
                      </div>
                      <p class="proto-tr-item__rule">
                        <xsl:apply-templates select="current-group()[1]/node()" mode="h-to-html"/>
                      </p>
                    </li>
                  </xsl:for-each-group>
                </ul>
              </div>
            </xsl:for-each-group>
          </div>
        </details>
      </div>
    </section>
  </xsl:template>
  <xsl:template match="s:section[@id = 'conformance' and parent::s:page[@id = 'docs-protocol']]" priority="3">
    <section id="conformance" class="section proto-section" aria-labelledby="conformance-heading">
      <div class="wrap">
        <header class="section__head">
          <h2 id="conformance-heading">
            <a class="section__anchor" href="#conformance">Independent conformance harnesses</a>
          </h2>
        </header>
        <p class="proto-lead">{f:clean-spec-text(normalize-space($proto/p:vectors/p:summary))}</p>
        <p class="proto-counts">
          <span><strong>{count($proto/p:vectors/p:engine/p:vector)}</strong> engine vectors</span>
          <span><strong>{count($proto/p:vectors/p:buffer-checks/p:check)}</strong> buffer checks</span>
          <span><strong>{count($proto/p:vectors/p:host/p:vector)}</strong> host vectors</span>
        </p>
        <xsl:apply-templates select="s:code"/>
        <details class="proto-disclosure">
          <summary class="proto-disclosure__summary">
            <span>Engine-side conformance vectors</span>
            <span class="proto-disclosure__count">{count($proto/p:vectors/p:engine/p:vector)} vectors</span>
          </summary>
          <div class="proto-disclosure__body">
            <div class="proto-stack proto-stack--tight">
              <xsl:for-each select="$proto/p:vectors/p:engine/p:vector">
                <div class="proto-vec">
                  <div class="proto-vec__head">
                    <code>{@id}</code>
                    <span class="proto-pill">{@category}</span>
                    <code class="proto-status-chip">{p:expect-outcome/@status}</code>
                  </div>
                  <p>{f:clean-spec-text(normalize-space(p:description))}</p>
                </div>
              </xsl:for-each>
            </div>
          </div>
        </details>
        <details class="proto-disclosure">
          <summary class="proto-disclosure__summary">
            <span>Buffer-contract checks</span>
            <span class="proto-disclosure__count">{count($proto/p:vectors/p:buffer-checks/p:check)} checks</span>
          </summary>
          <div class="proto-disclosure__body">
            <div class="proto-stack proto-stack--tight">
              <xsl:for-each select="$proto/p:vectors/p:buffer-checks/p:check">
                <div class="proto-vec">
                  <div class="proto-vec__head">
                    <code>{@id}</code>
                    <code class="proto-status-chip">{@expect}</code>
                  </div>
                  <p>{f:clean-spec-text(normalize-space(.))}</p>
                </div>
              </xsl:for-each>
            </div>
          </div>
        </details>
        <details class="proto-disclosure">
          <summary class="proto-disclosure__summary">
            <span>Host-side conformance vectors</span>
            <span class="proto-disclosure__count">{count($proto/p:vectors/p:host/p:vector)} vectors</span>
          </summary>
          <div class="proto-disclosure__body">
            <div class="proto-stack proto-stack--tight">
              <xsl:for-each select="$proto/p:vectors/p:host/p:vector">
                <div class="proto-vec">
                  <div class="proto-vec__head">
                    <code>{@id}</code>
                    <span class="proto-pill">{@category}</span>
                    <span class="proto-pill proto-pill--{if (p:expect/@accept = 'true') then 'accept' else 'reject'}">{if (p:expect/@accept = 'true') then 'accept' else 'reject'}</span>
                  </div>
                  <p>{f:clean-spec-text(normalize-space(p:description))}</p>
                </div>
              </xsl:for-each>
            </div>
          </div>
        </details>
        <xsl:apply-templates select="s:actions"/>
      </div>
    </section>
  </xsl:template>
  <!-- Slim 3-group Docs sidebar (Start, Reference, Concepts), keeping /reference/* and /compatibility/ inside docs-layout. -->
  <xsl:function name="f:docs-nav-groups" as="element(s:group)*">
    <xsl:sequence select="$site/s:nav/s:group[@label = 'Docs']"/>
  </xsl:function>
  <xsl:function name="f:docs-page-ids" as="xs:string*">
    <xsl:sequence select="distinct-values(($site/s:nav/s:group[@label = 'Docs']//s:link/@to ! string(), $area-order ! f:area-id(.)))"/>
  </xsl:function>
  <xsl:function name="f:is-docs-page" as="xs:boolean">
    <xsl:param name="page" as="element(s:page)"/>
    <xsl:sequence select="$page/@id = f:docs-page-ids() and empty($page/s:command-nav) and empty($page/s:app) and (empty($page//s:playground) or $page/@id = ('compatibility', 'docs-anatomy'))"/>
  </xsl:function>
  <xsl:function name="f:page-toc" as="map(*)*">
    <xsl:param name="page" as="element(s:page)"/>
    <xsl:if test="not($page/@id = 'compatibility')">
      <xsl:for-each select="$page/s:section[@id][s:heading]">
        <xsl:variable name="heading-text" as="xs:string*">
          <xsl:apply-templates select="s:heading/node()" mode="text"/>
        </xsl:variable>
        <xsl:sequence select="map { 'id': string(@id), 'label': normalize-space(string-join($heading-text, '')), 'children': () }"/>
      </xsl:for-each>
      <xsl:for-each select="$page/s:reference/s:glossary/s:term[@id]">
        <xsl:sequence select="map { 'id': string(@id), 'label': normalize-space(s:name), 'children': () }"/>
      </xsl:for-each>
    </xsl:if>
  </xsl:function>
  <xsl:template name="docs-sidebar-nav">
    <xsl:param name="current" as="element(s:page)"/>
    <xsl:param name="groups" as="element(s:group)*"/>
    <xsl:param name="docs-base" as="xs:string" select="''" tunnel="yes"/>
    <nav class="docs-nav" aria-label="Documentation sections">
      <xsl:for-each select="$groups">
        <xsl:if test="exists(s:link)">
          <div class="docs-nav__group">
            <p class="docs-nav__heading">
              <xsl:value-of select="if (@label = 'Docs') then 'Start' else normalize-space(@label)"/>
            </p>
            <ul class="docs-nav__list" role="list">
              <xsl:for-each select="s:link">
                <xsl:variable name="active" select="@to = $current/@id or (@to = 'reference' and starts-with($current/@id, 'reference-'))"/>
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
          </div>
        </xsl:if>
        <xsl:for-each select="s:group">
          <div class="docs-nav__group">
            <p class="docs-nav__heading">
              <xsl:value-of select="normalize-space(@label)"/>
            </p>
            <ul class="docs-nav__list" role="list">
              <xsl:for-each select="s:link">
                <xsl:variable name="active" select="@to = $current/@id or (@to = 'reference' and starts-with($current/@id, 'reference-'))"/>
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
          </div>
        </xsl:for-each>
      </xsl:for-each>
    </nav>
  </xsl:template>
  <xsl:template name="docs-wide-shell">
    <xsl:param name="body" as="node()*"/>
    <xsl:variable name="groups" select="f:docs-nav-groups()"/>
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
              <xsl:with-param name="current" select="."/>
              <xsl:with-param name="groups" select="$groups"/>
            </xsl:call-template>
          </div>
        </details>
      </div>
    </div>
    <div class="docs-shell docs-shell--no-toc">
      <aside class="docs-sidebar" aria-label="Documentation">
        <div class="docs-sidebar__inner">
          <xsl:call-template name="docs-sidebar-nav">
            <xsl:with-param name="current" select="."/>
            <xsl:with-param name="groups" select="$groups"/>
          </xsl:call-template>
        </div>
      </aside>
      <div class="docs-article docs-article--wide docs-article--interactive">
        <xsl:sequence select="$body"/>
      </div>
    </div>
  </xsl:template>
  <!-- Packet 7: Generated CLI tables, built-in capability grid, memory visuals, architecture pipeline, and glossary A-Z jump bar. -->
  <xsl:template match="s:page[@id = 'docs-install']" mode="head-after-styles">
    <script type="module" src="/assets/components/tabs.mjs?v={$version}"/>
  </xsl:template>
  <xsl:template match="s:code[parent::s:section[@id = 'binary' and parent::s:page[@id = 'docs-install']]]" priority="4">
    <ta-tabs data-local="true" class="hero-cmd zine-cmd docs-install-cmd">
      <div class="hero-cmd__stage">
        <div class="hero-cmd__panel" id="docs-install-curl" role="tabpanel" aria-labelledby="docs-install-tab-curl">
          <ta-copy class="hero-cmd__copy">
            <pre>
              <code data-copy-text=""><span class="hero-cmd__prompt" aria-hidden="true">$ </span>curl -fsSL https://tinyscript.tinyactors.dev/install.sh | sh</code>
            </pre>
            <button class="hero-cmd__btn" type="button" data-copy-label="Copy" data-done="Copied" hidden="hidden">Copy</button>
            <span class="copy__status" role="status"/>
          </ta-copy>
        </div>
        <div class="hero-cmd__panel" id="docs-install-npm" role="tabpanel" aria-labelledby="docs-install-tab-npm" hidden="hidden">
          <ta-copy class="hero-cmd__copy">
            <pre>
              <code data-copy-text=""><span class="hero-cmd__prompt" aria-hidden="true">$ </span>npm install @tinyactors/tinyscript</code>
            </pre>
            <button class="hero-cmd__btn" type="button" data-copy-label="Copy" data-done="Copied" hidden="hidden">Copy</button>
            <span class="copy__status" role="status"/>
          </ta-copy>
        </div>
        <div class="hero-cmd__panel" id="docs-install-mise" role="tabpanel" aria-labelledby="docs-install-tab-mise" hidden="hidden">
          <ta-copy class="hero-cmd__copy">
            <pre>
              <code data-copy-text=""><span class="hero-cmd__prompt" aria-hidden="true">$ </span>mise use -g github:tinyactors-dev/tinyscript</code>
            </pre>
            <button class="hero-cmd__btn" type="button" data-copy-label="Copy" data-done="Copied" hidden="hidden">Copy</button>
            <span class="copy__status" role="status"/>
          </ta-copy>
        </div>
      </div>
      <div class="hero-cmd__foot">
        <div class="hero-cmd__tabs" role="tablist" aria-label="Install method">
          <button class="hero-cmd__tab" type="button" role="tab" id="docs-install-tab-curl" aria-controls="docs-install-curl" aria-selected="true" tabindex="0">curl</button>
          <button class="hero-cmd__tab" type="button" role="tab" id="docs-install-tab-npm" aria-controls="docs-install-npm" aria-selected="false" tabindex="-1">npm</button>
          <button class="hero-cmd__tab" type="button" role="tab" id="docs-install-tab-mise" aria-controls="docs-install-mise" aria-selected="false" tabindex="-1">mise</button>
        </div>
        <a class="hero-cmd__source" href="https://github.com/tinyactors-dev/tinyscript/releases/tag/v0.1.0">GitHub Releases →</a>
      </div>
    </ta-tabs>
  </xsl:template>
  <xsl:template match="s:section[@id = 'commands' and parent::s:page[@id = 'docs-install']]" priority="3">
    <section id="commands" class="section" aria-labelledby="commands-heading">
      <div class="wrap">
        <header class="section__head">
          <h2 id="commands-heading">
            <a class="section__anchor" href="#commands">
              <xsl:value-of select="normalize-space(s:heading)"/>
            </a>
          </h2>
        </header>
        <xsl:apply-templates select="s:p"/>
        <xsl:if test="exists($cli-spec)">
          <div class="table-wrap">
            <table class="table">
              <thead>
                <tr>
                  <th scope="col">Command</th>
                  <th scope="col">What it does</th>
                </tr>
              </thead>
              <tbody>
                <xsl:for-each select="$cli-spec/commands/command[@name = 'run']">
                  <tr>
                    <td>
                      <code>tinyscript [flags] <xsl:value-of select="operands/@usage"/></code>
                    </td>
                    <td>
                      <xsl:value-of select="normalize-space(summary)"/>
                    </td>
                  </tr>
                </xsl:for-each>
                <xsl:for-each select="$cli-spec/commands/command[not(@hidden = 'true')]">
                  <tr>
                    <td>
                      <code>tinyscript <xsl:value-of select="@name"/><xsl:if test="exists(operands/@usage)"><xsl:value-of select="' '"/><xsl:value-of select="operands/@usage"/></xsl:if></code>
                    </td>
                    <td>
                      <xsl:value-of select="normalize-space(summary)"/>
                    </td>
                  </tr>
                </xsl:for-each>
              </tbody>
            </table>
          </div>
          <p class="cli-subhead">Flags</p>
          <div class="table-wrap">
            <table class="table">
              <thead>
                <tr>
                  <th scope="col">Flag</th>
                  <th scope="col">What it does</th>
                </tr>
              </thead>
              <tbody>
                <xsl:for-each select="$cli-spec/options/option[not(@hidden = 'true')]">
                  <tr>
                    <td>
                      <code><xsl:if test="@short">-<xsl:value-of select="@short"/>, </xsl:if>--<xsl:value-of select="@name"/><xsl:if test="@value"><xsl:value-of select="' '"/><xsl:value-of select="@value"/></xsl:if></code>
                    </td>
                    <td>
                      <xsl:variable name="s" select="normalize-space(summary)"/>
                      <xsl:value-of select="concat(upper-case(substring($s, 1, 1)), substring($s, 2))"/>
                    </td>
                  </tr>
                </xsl:for-each>
              </tbody>
            </table>
          </div>
        </xsl:if>
        <xsl:apply-templates select="s:actions"/>
      </div>
    </section>
  </xsl:template>
  <xsl:template match="s:section[@id = 'builtins' and parent::s:page[@id = 'docs-embedding']]" priority="3">
    <section id="builtins" class="section" aria-labelledby="builtins-heading">
      <div class="wrap">
        <header class="section__head">
          <h2 id="builtins-heading">
            <a class="section__anchor" href="#builtins">
              <xsl:value-of select="normalize-space(s:heading)"/>
            </a>
          </h2>
        </header>
        <xsl:apply-templates select="s:p"/>
        <div class="cap-grid" role="region" aria-label="Built-in host protocol capabilities">
          <xsl:for-each-group select="$proto/p:methods/p:method[contains(@name, '.')]" group-by="substring-before(@name, '.')">
            <article class="cap-card">
              <header class="cap-card__head">
                <h3 class="cap-card__title">
                  <xsl:value-of select="current-grouping-key()"/>
                </h3>
                <span class="cap-card__count">
                  <xsl:value-of select="count(current-group())"/>
                </span>
              </header>
              <ul class="cap-card__methods" role="list">
                <xsl:for-each select="current-group()">
                  <li>
                    <code>
                      <xsl:value-of select="@name"/>
                    </code>
                    <span class="proto-pill proto-pill--mode-{@mode}">
                      <xsl:value-of select="@mode"/>
                    </span>
                  </li>
                </xsl:for-each>
              </ul>
            </article>
          </xsl:for-each-group>
        </div>
        <p class="cap-foot">Exact argument and reply shapes live in <a href="/docs/protocol/#methods">Host protocol service methods</a>.</p>
      </div>
    </section>
  </xsl:template>
  <xsl:template match="s:section[@id = 'profiles' and parent::s:page[@id = 'docs-memory']]" priority="3">
    <section id="profiles" class="section" aria-labelledby="profiles-heading">
      <div class="wrap">
        <header class="section__head">
          <h2 id="profiles-heading">
            <a class="section__anchor" href="#profiles">
              <xsl:value-of select="normalize-space(s:heading)"/>
            </a>
          </h2>
        </header>
        <xsl:apply-templates select="s:p"/>
        <div class="mem-profiles">
          <article class="mem-profile-card">
            <div class="mem-profile-card__head">
              <h3>Fixed buffer</h3>
              <span class="mem-pill">Zero malloc</span>
            </div>
            <p>Pass non-null <code>workspace.data</code>. The engine never allocates or frees outside that slab.</p>
            <p class="mem-profile-card__when"><strong>Best for:</strong> embedded targets, stack scratch, strict deterministic arenas.</p>
          </article>
          <article class="mem-profile-card mem-profile-card--accent">
            <div class="mem-profile-card__head">
              <h3>Allocator-backed</h3>
              <span class="mem-pill mem-pill--pine">{f:fact-by-id('memory.session.idle')} idle</span>
            </div>
            <p>Pass <code>workspace.data = NULL</code> with <code>ta_tinyscript_allocator</code> and a per-session cap.</p>
            <p class="mem-profile-card__when"><strong>Best for:</strong> thousands of idle sessions that grow on demand and shrink on collect.</p>
          </article>
          <article class="mem-profile-card">
            <div class="mem-profile-card__head">
              <h3>Shared ceiling</h3>
              <span class="mem-pill">1 GiB pool</span>
            </div>
            <p>Wrap <code>malloc</code> and <code>free</code> with an atomic byte counter and return <code>NULL</code> past the ceiling.</p>
            <p class="mem-profile-card__when"><strong>Best for:</strong> multi-tenant servers enforcing one hard process memory limit.</p>
          </article>
        </div>
        <figure class="api-diagram mem-map" aria-label="Memory ownership across Program, Engine, Session and Step">
          <figcaption class="api-diagram__cap">Four explicit lifetimes: share one Program across threads, run one Engine per thread, multiplex Sessions, and copy transient Step views before the next call.</figcaption>
          <svg class="api-diagram__svg" viewBox="0 0 740 218" role="img" aria-label="Program ({f:fact-by-id('memory.program.baseline')} shared) and Engine ({f:fact-by-id('memory.engine.min-kib')} per thread plus CBOR packet and scratch buffers) outlive many Sessions ({f:fact-by-id('memory.session.idle')} idle, growable heap), while Step borrows host_packet until the next engine call.">
            <rect x="10" y="12" width="218" height="84" rx="8" class="ad-node ad-node--pine"/>
            <text x="24" y="34" class="ad-title">Program</text>
            <rect x="160" y="21" width="56" height="18" rx="9" class="ad-badge ad-badge--pine"/>
            <text x="188" y="33" text-anchor="middle" class="ad-badge-txt ad-badge-txt--pine">shared</text>
            <text x="24" y="55" class="ad-sub">{f:fact-by-id('memory.program.baseline')} intrinsics + bytecode</text>
            <text x="24" y="71" class="ad-sub">Fixed or allocator · all threads</text>
            <rect x="252" y="12" width="256" height="84" rx="8" class="ad-node ad-node--amber"/>
            <text x="266" y="34" class="ad-title">Engine</text>
            <rect x="424" y="21" width="72" height="18" rx="9" class="ad-badge ad-badge--amber"/>
            <text x="460" y="33" text-anchor="middle" class="ad-badge-txt ad-badge-txt--amber">per thread</text>
            <text x="266" y="55" class="ad-sub">{f:fact-by-id('memory.engine.min-kib')} min ({f:fact-by-id('memory.engine.recommended')} rec) fixed</text>
            <text x="266" y="71" class="ad-sub">+ host_packet &amp; host_scratch</text>
            <rect x="532" y="12" width="198" height="84" rx="8" class="ad-node ad-node--neutral"/>
            <text x="546" y="34" class="ad-title">Step view</text>
            <rect x="652" y="21" width="66" height="18" rx="9" class="ad-badge ad-badge--amber"/>
            <text x="685" y="33" text-anchor="middle" class="ad-badge-txt ad-badge-txt--amber">borrowed</text>
            <text x="546" y="55" class="ad-sub">step.message → host_packet</text>
            <text x="546" y="71" class="ad-sub">Valid until next engine call</text>
            <path d="M508 54 H526" class="ad-arrow ad-arrow--dash"/>
            <polygon points="526,50 532,54 526,58" class="ad-head"/>
            <path d="M119 96 V132" class="ad-arrow ad-arrow--pine"/>
            <polygon points="115,131 119,138 123,131" class="ad-head ad-head--pine"/>
            <text x="129" y="120" class="ad-edge-lbl">outlives</text>
            <path d="M380 96 V132" class="ad-arrow ad-arrow--amber"/>
            <polygon points="376,131 380,138 384,131" class="ad-head ad-head--amber"/>
            <text x="390" y="120" class="ad-edge-lbl">multiplexes</text>
            <rect x="34" y="140" width="444" height="66" rx="8" class="ad-node ad-node--session"/>
            <text x="50" y="163" class="ad-title">Sessions (1 … 100,000+)</text>
            <rect x="366" y="150" width="98" height="18" rx="9" class="ad-badge ad-badge--pine"/>
            <text x="415" y="162" text-anchor="middle" class="ad-badge-txt ad-badge-txt--pine">{f:fact-by-id('memory.session.idle')} idle</text>
            <text x="50" y="182" class="ad-sub">Isolated globals &amp; growable heap · fixed cap or allocator pool</text>
            <text x="50" y="196" class="ad-sub">Offload to storage → 0 B resident RAM (~{f:fact-by-id('memory.offload.gz-multiplier')} gzipped JSON)</text>
          </svg>
        </figure>
      </div>
    </section>
  </xsl:template>
  <xsl:template match="s:section[@id = 'hibernation' and parent::s:page[@id = 'docs-memory']]" priority="3">
    <section id="hibernation" class="section" aria-labelledby="hibernation-heading">
      <div class="wrap">
        <header class="section__head">
          <h2 id="hibernation-heading">
            <a class="section__anchor" href="#hibernation">
              <xsl:value-of select="normalize-space(s:heading)"/>
            </a>
          </h2>
        </header>
        <xsl:apply-templates select="s:p"/>
        <xsl:if test="exists($session-memory-doc)">
          <xsl:variable name="measured" select="$session-memory-doc/sm:engines/sm:engine[@measured = 'true']"/>
          <xsl:variable name="max-idle" select="max($measured/sm:run[@scenario = 'idle-100']/@live-bytes ! xs:double(.))"/>
          <xsl:variable name="max-active" select="max($measured/sm:run[@scenario = '5mb-100']/@live-bytes ! xs:double(.))"/>
          <figure class="mem-bench" aria-label="Measured multi-session RAM across four engines">
            <figcaption class="mem-bench__cap">Measured live session RAM on <xsl:value-of select="$session-memory-doc/@measured-on"/> (commit <code><xsl:value-of select="$session-memory-doc/@commit"/></code>): identical order-book workload and checksum across 100 concurrent sessions.</figcaption>
            <div class="mem-bench__grid">
              <div class="mem-bench__panel">
                <h3 class="mem-bench__title">100 idle sessions (session RAM)</h3>
                <div class="mem-bars">
                  <xsl:for-each select="$measured">
                    <xsl:variable name="b" select="xs:double(sm:run[@scenario = 'idle-100']/@live-bytes)"/>
                    <xsl:variable name="pct" select="max((1.5, round($b * 1000 div $max-idle) div 10))"/>
                    <div class="mem-bar-row{if (@id = 'tinyscript') then ' mem-bar-row--ours' else ''}">
                      <span class="mem-bar-row__name">
                        <xsl:value-of select="@name"/>
                      </span>
                      <span class="mem-bar-row__track">
                        <span class="mem-bar-row__fill" style="width:{$pct}%"/>
                      </span>
                      <span class="mem-bar-row__val">
                        <xsl:value-of select="if ($b lt 1048576) then format-number($b div 1024, '0.0') || ' KiB' else format-number($b div 1048576, '0.1') || ' MiB'"/>
                      </span>
                    </div>
                  </xsl:for-each>
                </div>
                <p class="mem-bench__note">tinyscript adds one shared Program + Engine ({f:fact-by-id('memory.base.total')} total) across all sessions.</p>
              </div>
              <div class="mem-bench__panel">
                <h3 class="mem-bench__title">100 active sessions (~5 MB JSON state)</h3>
                <div class="mem-bars">
                  <xsl:for-each select="$measured">
                    <xsl:variable name="b" select="xs:double(sm:run[@scenario = '5mb-100']/@live-bytes)"/>
                    <xsl:variable name="pct" select="max((2, round($b * 1000 div $max-active) div 10))"/>
                    <div class="mem-bar-row{if (@id = 'tinyscript') then ' mem-bar-row--ours' else ''}">
                      <span class="mem-bar-row__name">
                        <xsl:value-of select="@name"/>
                      </span>
                      <span class="mem-bar-row__track">
                        <span class="mem-bar-row__fill" style="width:{$pct}%"/>
                      </span>
                      <span class="mem-bar-row__val">
                        <xsl:value-of select="format-number($b div 1048576, '0.1') || ' MiB'"/>
                      </span>
                    </div>
                  </xsl:for-each>
                </div>
                <p class="mem-bench__note">tinyscript resident JS heap is {f:fact-by-id('memory.heap.multiplier')} raw JSON; offloading drops RAM to 0 B ({f:fact-by-id('memory.offload.raw-multiplier')} raw / {f:fact-by-id('memory.offload.gz-multiplier')} gzipped).</p>
              </div>
            </div>
          </figure>
        </xsl:if>
        <xsl:apply-templates select="s:actions"/>
      </div>
    </section>
  </xsl:template>
  <xsl:template match="s:section[@id = 'path' and parent::s:page[@id = 'architecture']]" priority="3">
    <section id="path" class="section" aria-labelledby="path-heading">
      <div class="wrap">
        <header class="section__head">
          <h2 id="path-heading">
            <a class="section__anchor" href="#path">
              <xsl:value-of select="normalize-space(s:heading)"/>
            </a>
          </h2>
        </header>
        <xsl:apply-templates select="s:passage"/>
        <figure class="api-diagram arch-pipeline" aria-label="tinyscript compile-to-run pipeline">
          <figcaption class="api-diagram__cap">One front-end and one flat typed IR feed both output formats: tinyscript bytecode for embedded hosts and standalone merged WASM for external engines.</figcaption>
          <svg class="api-diagram__svg" viewBox="0 0 756 214" role="img" aria-label="JS and TS source flows through Parse and Resolve into Flat Typed IR, then splits into tinyscript bytecode (.tsb direct register bytecode for the zero-JIT C11 VM) and WASM (--target wasm standalone AOT for Node.js, Wasmtime or browsers).">
            <rect x="12" y="72" width="112" height="62" rx="8" class="ad-node ad-node--neutral"/>
            <text x="68" y="99" text-anchor="middle" class="ad-title">JS / TS</text>
            <text x="68" y="116" text-anchor="middle" class="ad-sub">strict source</text>
            <path d="M124 103 H152" class="ad-arrow"/>
            <polygon points="152,99 159,103 152,107" class="ad-head"/>
            <rect x="160" y="72" width="128" height="62" rx="8" class="ad-node ad-node--slate"/>
            <text x="224" y="98" text-anchor="middle" class="ad-title">Parse &amp; Resolve</text>
            <text x="224" y="116" text-anchor="middle" class="ad-sub">scopes · captures</text>
            <path d="M288 103 H316" class="ad-arrow"/>
            <polygon points="316,99 323,103 316,107" class="ad-head"/>
            <rect x="324" y="72" width="136" height="62" rx="8" class="ad-node ad-node--ink"/>
            <text x="392" y="98" text-anchor="middle" class="ad-title ad-title--inv">Flat Typed IR</text>
            <text x="392" y="116" text-anchor="middle" class="ad-sub ad-sub--gold">rewrites · shapes</text>
            <path d="M460 103 H486 V48 H512" class="ad-arrow ad-arrow--pine"/>
            <polygon points="512,44 519,48 512,52" class="ad-head ad-head--pine"/>
            <rect x="520" y="16" width="224" height="68" rx="8" class="ad-node ad-node--pine"/>
            <text x="536" y="40" class="ad-title">tinyscript bytecode · .tsb</text>
            <text x="536" y="57" class="ad-sub">8-byte direct register bytecode</text>
            <text x="536" y="72" class="ad-sub">Zero-JIT C11 VM · {f:fact-by-id('memory.session.idle')} idle</text>
            <path d="M460 103 H486 V158 H512" class="ad-arrow ad-arrow--amber"/>
            <polygon points="512,154 519,158 512,162" class="ad-head ad-head--amber"/>
            <rect x="520" y="124" width="224" height="68" rx="8" class="ad-node ad-node--amber"/>
            <text x="536" y="148" class="ad-title">WASM · .wasm</text>
            <text x="536" y="165" class="ad-sub">merged standalone AOT</text>
            <text x="536" y="180" class="ad-sub">Node.js · Wasmtime · browsers</text>
          </svg>
        </figure>
        <xsl:apply-templates select="s:table, s:claims, s:actions"/>
      </div>
    </section>
  </xsl:template>
  <xsl:template match="s:glossary" priority="3">
    <xsl:variable name="terms" select="s:term"/>
    <xsl:variable name="present" select="distinct-values($terms ! upper-case(substring(normalize-space(s:name), 1, 1)))"/>
    <nav class="glossary-az" aria-label="Jump to letter">
      <xsl:for-each select="('A','B','C','D','E','F','G','H','I','J','K','L','M','N','O','P','Q','R','S','T','U','V','W','X','Y','Z')">
        <xsl:choose>
          <xsl:when test=". = $present">
            <a class="glossary-az__link" href="#letter-{.}">
              <xsl:value-of select="."/>
            </a>
          </xsl:when>
          <xsl:otherwise>
            <span class="glossary-az__empty" aria-hidden="true">
              <xsl:value-of select="."/>
            </span>
          </xsl:otherwise>
        </xsl:choose>
      </xsl:for-each>
    </nav>
    <dl class="glossary">
      <xsl:for-each-group select="$terms" group-by="upper-case(substring(normalize-space(s:name), 1, 1))">
        <div class="glossary__letter" id="letter-{current-grouping-key()}" aria-hidden="true">
          <xsl:value-of select="current-grouping-key()"/>
        </div>
        <xsl:for-each select="current-group()">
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
      </xsl:for-each-group>
    </dl>
  </xsl:template>
  <!-- Packet 8: Reference area switcher, stacked status bars, status chips, and first-sentence disclosure. -->
  <xsl:template name="ref-area-switcher">
    <xsl:param name="current-id" as="xs:string"/>
    <nav class="ref-switcher" aria-label="Language support areas">
      <a class="ref-switcher__tab{if ($current-id = 'reference') then ' is-active' else ''}" href="/reference/">
        <xsl:if test="$current-id = 'reference'">
          <xsl:attribute name="aria-current">page</xsl:attribute>
        </xsl:if>
        <span>Overview</span>
        <span class="ref-switcher__count">{count($lang-support/ls:area/ls:group/ls:item)}</span>
      </a>
      <xsl:for-each select="$lang-support/ls:area">
        <xsl:variable name="aid" select="'reference-' || @id"/>
        <a class="ref-switcher__tab{if ($current-id = $aid) then ' is-active' else ''}" href="/reference/{@id}/">
          <xsl:if test="$current-id = $aid">
            <xsl:attribute name="aria-current">page</xsl:attribute>
          </xsl:if>
          <span>{@short}</span>
          <span class="ref-switcher__count">{count(ls:group/ls:item)}</span>
        </a>
      </xsl:for-each>
    </nav>
  </xsl:template>
  <xsl:template name="ref-status-bar">
    <xsl:param name="items" as="element()*"/>
    <xsl:variable name="total" select="max((1, count($items)))"/>
    <xsl:variable name="n-ok" select="count($items[@status = ('passing', 'supported')])"/>
    <xsl:variable name="n-partial" select="count($items[@status = 'partial'])"/>
    <xsl:variable name="n-excluded" select="count($items[@status = 'excluded'])"/>
    <div class="ref-stack-bar" role="img" aria-label="{$n-ok} supported, {$n-partial} partial, {$n-excluded} excluded">
      <xsl:if test="$n-ok gt 0">
        <span class="ref-stack-bar__seg ref-stack-bar__seg--implemented" style="width:{format-number($n-ok * 100 div $total, '0.00')}%" title="{$n-ok} passing / supported"/>
      </xsl:if>
      <xsl:if test="$n-partial gt 0">
        <span class="ref-stack-bar__seg ref-stack-bar__seg--partial" style="width:{format-number($n-partial * 100 div $total, '0.00')}%" title="{$n-partial} partial"/>
      </xsl:if>
      <xsl:if test="$n-excluded gt 0">
        <span class="ref-stack-bar__seg ref-stack-bar__seg--excluded" style="width:{format-number($n-excluded * 100 div $total, '0.00')}%" title="{$n-excluded} excluded by design"/>
      </xsl:if>
    </div>
  </xsl:template>
  <xsl:template match="s:reference[parent::s:page[@id = 'reference']]" priority="3">
    <section class="reference ref-overview" aria-labelledby="title">
      <div class="wrap">
        <h1 id="title">Language support</h1>
        <p class="ref-intro">ES2026 strict-mode JavaScript, host-pluggable ECMA-402 <code>Intl</code>, 21 Web Platform globals and direct TypeScript compilation, measured live against test262, WPT and the CLI test suite.</p>
        <div class="ref-conformance" aria-label="Measured strict-mode test262 conformance">
          <div class="ref-conformance__head">
            <div>
              <h2 class="ref-conformance__title">Measured ECMAScript conformance</h2>
              <p class="ref-conformance__lede"><strong>{f:fact-by-id('test262.tinyscript.in-scope.done')} / {f:fact-by-id('test262.tinyscript.in-scope.of')}</strong> ({f:fact-by-id('test262.tinyscript.in-scope.pct')}) in-scope strict-mode test262 tests pass with zero failures.
                  The other {f:fact-by-id('test262.tinyscript.skipped')} strict-mode tests are skipped by policy ({f:fact-by-id('test262.tinyscript.skipped.document-all')} browser <code>document.all</code>, {f:fact-by-id('test262.tinyscript.skipped.sloppy')} sloppy-mode).
                </p>
            </div>
            <a class="btn btn--secondary ref-conformance__cta" href="/compatibility/">Open live test262 explorer</a>
          </div>
          <div class="ref-conformance__bars">
            <div class="ref-conf-row">
              <span class="ref-conf-row__label">Language syntax &amp; semantics</span>
              <span class="ref-conf-row__track">
                <span class="ref-conf-row__fill" style="width:100%"/>
              </span>
              <span class="ref-conf-row__val">{f:fact-by-id('test262.tinyscript.language.done')} / {f:fact-by-id('test262.tinyscript.language.done')}</span>
            </div>
            <div class="ref-conf-row">
              <span class="ref-conf-row__label">Built-in objects</span>
              <span class="ref-conf-row__track">
                <span class="ref-conf-row__fill" style="width:100%"/>
              </span>
              <span class="ref-conf-row__val">{f:fact-by-id('test262.tinyscript.builtins.done')} / {f:fact-by-id('test262.tinyscript.builtins.done')}</span>
            </div>
            <div class="ref-conf-row">
              <span class="ref-conf-row__label">Internationalization (ECMA-402)</span>
              <span class="ref-conf-row__track">
                <span class="ref-conf-row__fill" style="width:100%"/>
              </span>
              <span class="ref-conf-row__val">{f:fact-by-id('test262.tinyscript.intl402.done')} / {f:fact-by-id('test262.tinyscript.intl402.done')}</span>
            </div>
            <div class="ref-conf-row">
              <span class="ref-conf-row__label">Annex B (web compatibility)</span>
              <span class="ref-conf-row__track">
                <span class="ref-conf-row__fill" style="width:100%"/>
              </span>
              <span class="ref-conf-row__val">{f:fact-by-id('test262.tinyscript.annexb.done')} / {f:fact-by-id('test262.tinyscript.annexb.done')}</span>
            </div>
          </div>
        </div>
        <h2 class="ref-subhead">Browse by area</h2>
        <xsl:call-template name="ref-area-switcher">
          <xsl:with-param name="current-id" select="'reference'"/>
        </xsl:call-template>
        <div class="ref-area-grid">
          <xsl:for-each select="$lang-support/ls:area">
            <xsl:variable name="items" select="ls:group/ls:item"/>
            <xsl:variable name="n-passing" select="count($items[@status = 'passing'])"/>
            <xsl:variable name="n-supported" select="count($items[@status = 'supported'])"/>
            <xsl:variable name="n-partial" select="count($items[@status = 'partial'])"/>
            <xsl:variable name="n-excluded" select="count($items[@status = 'excluded'])"/>
            <a class="ref-area-card" href="/reference/{@id}/">
              <div class="ref-area-card__head">
                <h3 class="ref-area-card__title">{@title}</h3>
                <span class="ref-area-card__total">
                  <xsl:choose>
                    <xsl:when test="@pass">{format-number(xs:integer(@pass), '#,##0')} pass</xsl:when>
                    <xsl:otherwise>{$lang-support/ls:summary/@ts-cases} CLI cases</xsl:otherwise>
                  </xsl:choose>
                </span>
              </div>
              <xsl:call-template name="ref-status-bar">
                <xsl:with-param name="items" select="$items"/>
              </xsl:call-template>
              <div class="ref-area-card__counts">
                <xsl:if test="$n-passing gt 0">
                  <span class="ref-mini-count ref-mini-count--implemented">
                    <strong>{$n-passing}</strong>
                    <xsl:text/>
                    <span>passing</span>
                  </span>
                </xsl:if>
                <xsl:if test="$n-supported gt 0">
                  <span class="ref-mini-count ref-mini-count--implemented">
                    <strong>{$n-supported}</strong>
                    <xsl:text/>
                    <span>supported</span>
                  </span>
                </xsl:if>
                <xsl:if test="$n-partial gt 0">
                  <span class="ref-mini-count ref-mini-count--partial">
                    <strong>{$n-partial}</strong>
                    <xsl:text/>
                    <span>partial</span>
                  </span>
                </xsl:if>
                <xsl:if test="$n-excluded gt 0">
                  <span class="ref-mini-count ref-mini-count--excluded">
                    <strong>{$n-excluded}</strong>
                    <xsl:text/>
                    <span>excluded</span>
                  </span>
                </xsl:if>
              </div>
            </a>
          </xsl:for-each>
        </div>
        <h2 class="ref-subhead" id="exclusions">Excluded by design</h2>
        <p class="ref-sublede">Features tinyscript intentionally omits to keep compilation deterministic, strict-mode only, and sandboxed with zero ambient OS I/O.</p>
        <div class="table-wrap">
          <table class="table ref-table">
            <thead>
              <tr>
                <th scope="col">Feature</th>
                <th scope="col">Area</th>
                <th scope="col">Why excluded</th>
              </tr>
            </thead>
            <tbody>
              <xsl:for-each select="$lang-support/ls:exclusions/ls:item">
                <tr>
                  <td class="ref-table__feat">
                    <strong>{@name}</strong>
                  </td>
                  <td class="ref-table__status">
                    <span class="ref-status ref-status--excluded">{@category}</span>
                  </td>
                  <td class="ref-table__note">{normalize-space(.)}</td>
                </tr>
              </xsl:for-each>
            </tbody>
          </table>
        </div>
        <p class="ref-commit-note">Measured from test262 commit <code>{substring($lang-support/@test262-commit, 1, 8)}</code> and tinyscript commit <a href="{$site/s:spec/@repository}/tree/{$lang-support/@tinyscript-commit}/tinyscript"><code>{substring($lang-support/@tinyscript-commit, 1, 8)}</code></a>.</p>
      </div>
    </section>
  </xsl:template>
  <xsl:template match="s:reference[starts-with(parent::s:page/@id, 'reference-')]" priority="3">
    <xsl:variable name="pid" select="string(parent::s:page/@id)"/>
    <xsl:variable name="area-key" select="substring-after($pid, 'reference-')"/>
    <xsl:variable name="area" select="$lang-support/ls:area[@id = $area-key][1]"/>
    <xsl:variable name="items" select="$area/ls:group/ls:item"/>
    <section class="reference ref-area" aria-labelledby="title">
      <div class="wrap">
        <h1 id="title">{$area/@title}</h1>
        <p class="ref-intro">{normalize-space($area/ls:lead)}</p>
        <xsl:call-template name="ref-area-switcher">
          <xsl:with-param name="current-id" select="$pid"/>
        </xsl:call-template>
        <div class="ref-area-summary">
          <div class="ref-area-summary__head">
            <span class="ref-area-summary__title">
              <xsl:choose>
                <xsl:when test="$area/@pass">{format-number(xs:integer($area/@pass), '#,##0')} passing · 0 failures across {count($items)} entries</xsl:when>
                <xsl:otherwise>{count($items[@status = 'supported'])} supported · {count($items[@status = 'excluded'])} excluded · {$lang-support/ls:summary/@ts-cases} CLI test cases</xsl:otherwise>
              </xsl:choose>
            </span>
            <xsl:if test="normalize-space($area/@dir) != ''">
              <a class="ref-area-summary__link" href="/compatibility/?dir={$area/@dir}">Run live in explorer →</a>
            </xsl:if>
          </div>
          <xsl:call-template name="ref-status-bar">
            <xsl:with-param name="items" select="$items"/>
          </xsl:call-template>
          <div class="ref-area-card__counts">
            <xsl:if test="count($items[@status = 'passing']) gt 0">
              <span class="ref-mini-count ref-mini-count--implemented">
                <strong>{count($items[@status = 'passing'])}</strong>
                <xsl:text/>
                <span>passing</span>
              </span>
            </xsl:if>
            <xsl:if test="count($items[@status = 'supported']) gt 0">
              <span class="ref-mini-count ref-mini-count--implemented">
                <strong>{count($items[@status = 'supported'])}</strong>
                <xsl:text/>
                <span>supported</span>
              </span>
            </xsl:if>
            <xsl:if test="count($items[@status = 'partial']) gt 0">
              <span class="ref-mini-count ref-mini-count--partial">
                <strong>{count($items[@status = 'partial'])}</strong>
                <xsl:text/>
                <span>partial</span>
              </span>
            </xsl:if>
            <xsl:if test="count($items[@status = 'excluded']) gt 0">
              <span class="ref-mini-count ref-mini-count--excluded">
                <strong>{count($items[@status = 'excluded'])}</strong>
                <xsl:text/>
                <span>excluded</span>
              </span>
            </xsl:if>
          </div>
        </div>
        <xsl:for-each select="$area/ls:group">
          <div class="ref-group" id="{@id}">
            <div class="ref-group__head">
              <h2 class="ref-group__title">{@title}</h2>
              <xsl:if test="normalize-space(@dir) != ''">
                <a class="ref-area-summary__link" href="/compatibility/?dir={@dir}">Open {@dir}/ in explorer →</a>
              </xsl:if>
            </div>
            <xsl:if test="normalize-space(ls:note) != ''">
              <p class="ref-group__note">{normalize-space(ls:note)}</p>
            </xsl:if>
            <div class="table-wrap">
              <table class="table ref-table">
                <thead>
                  <tr>
                    <th scope="col">Feature</th>
                    <th scope="col">Status</th>
                    <th scope="col">Coverage &amp; notes</th>
                    <th scope="col">Tests</th>
                  </tr>
                </thead>
                <tbody>
                  <xsl:for-each select="ls:item">
                    <xsl:variable name="note" select="normalize-space(.)"/>
                    <xsl:variable name="parts" select="tokenize(replace($note, '([.?!])\s+([A-Z0-9`])', '$1&#xA;$2'), '&#xA;')"/>
                    <xsl:variable name="first-sent" select="$parts[1]"/>
                    <xsl:variable name="rest-sent" select="string-join($parts[position() gt 1], ' ')"/>
                    <tr>
                      <td class="ref-table__feat">
                        <xsl:choose>
                          <xsl:when test="@code = 'true'">
                            <code>{@name}</code>
                          </xsl:when>
                          <xsl:otherwise>{@name}</xsl:otherwise>
                        </xsl:choose>
                      </td>
                      <td class="ref-table__status">
                        <span class="ref-status ref-status--{if (@status = ('passing', 'supported')) then 'implemented' else @status}">{@status}</span>
                      </td>
                      <td class="ref-table__note">
                        <span>{$first-sent}</span>
                        <xsl:if test="normalize-space($rest-sent) != ''">
                          <details class="ref-note-more">
                            <summary>More</summary>
                            <p>{$rest-sent}</p>
                          </details>
                        </xsl:if>
                      </td>
                      <td class="ref-table__test">
                        <xsl:choose>
                          <xsl:when test="normalize-space(@dir) != ''">
                            <a class="ref-explorer-link" href="/compatibility/?dir={@dir}">
                              <xsl:choose>
                                <xsl:when test="@pass and xs:integer(@pass) gt 0">{format-number(xs:integer(@pass), '#,##0')} tests →</xsl:when>
                                <xsl:otherwise>Browse →</xsl:otherwise>
                              </xsl:choose>
                            </a>
                          </xsl:when>
                          <xsl:when test="normalize-space(@evidence) != ''">
                            <a href="{if (starts-with(@evidence, 'tinyscript/')) then $site/s:spec/@repository || '/blob/' || $commit || '/' || @evidence else f:spec-href(@evidence)}">
                              <code>{tokenize(@evidence, '/')[last()]}</code>
                            </a>
                          </xsl:when>
                          <xsl:otherwise>
                            <span class="ref-muted">—</span>
                          </xsl:otherwise>
                        </xsl:choose>
                      </td>
                    </tr>
                  </xsl:for-each>
                </tbody>
              </table>
            </div>
          </div>
        </xsl:for-each>
      </div>
    </section>
  </xsl:template>
  <!-- Shared XHTML (h:) prose pipeline for api.xml and host-protocol.xml (both HTML and s:* Markdown). -->
  <xsl:variable name="api-op-names" as="xs:string*" select="$api-spec/a:operations/a:operation/@name ! string()"/>
  <xsl:variable name="api-type-names" as="xs:string*" select="$api-spec/a:types/(a:enum | a:record)/@name ! string()"/>
  <xsl:variable name="api-const-to-enum" as="map(xs:string, xs:string)" select="map:merge($api-spec/a:types/a:enum/a:constant ! map:entry(string(@name), string(../@name)), map{'duplicates': 'use-first'})"/>
  <xsl:template match="h:code" mode="h-to-s">
    <xsl:choose>
      <xsl:when test="normalize-space(.) = 'pending_requests'">pending async requests</xsl:when>
      <xsl:otherwise>
        <s:code>
          <xsl:value-of select="."/>
        </s:code>
      </xsl:otherwise>
    </xsl:choose>
  </xsl:template>
  <xsl:template match="h:em" mode="h-to-s">
    <s:em>
      <xsl:apply-templates mode="h-to-s"/>
    </s:em>
  </xsl:template>
  <xsl:template match="h:strong" mode="h-to-s">
    <s:strong>
      <xsl:apply-templates mode="h-to-s"/>
    </s:strong>
  </xsl:template>
  <xsl:template match="h:a" mode="h-to-s">
    <s:link href="{@href}">
      <xsl:apply-templates mode="h-to-s"/>
    </s:link>
  </xsl:template>
  <xsl:function name="f:clean-spec-text" as="xs:string">
    <xsl:param name="raw" as="xs:string"/>
    <xsl:variable name="s0" select="replace($raw, 'about 90 KB', f:fact-by-id('memory.engine.min-kib') || ' minimum (' || f:fact-by-id('memory.engine.recommended') || ' recommended)')"/>
    <xsl:variable name="s1" select="replace($s0, '~652 B idle', f:fact-by-id('memory.session.idle') || ' idle')"/>
    <xsl:variable name="s2" select="replace($s1, 'not the chart''s', 'not the script''s')"/>
    <xsl:variable name="s3" select="replace($s2, 'Tinyscript', 'tinyscript')"/>
    <xsl:variable name="s4" select="replace($s3, ' by ta_cbor_read_head', '')"/>
    <xsl:variable name="s5" select="replace($s4, ' in ta_exception_codes', '')"/>
    <xsl:variable name="s6" select="replace($s5, 'branded TA_BRAND_DOMEXCEPTION instance', 'branded DOMException instance')"/>
    <xsl:variable name="s7" select="replace($s6, 'clears state->effect\.message', 'invalidates step.message')"/>
    <xsl:variable name="s8" select="replace($s7, 'compact ta_at_rest / ta_session_kept park path', 'compact idle park path')"/>
    <xsl:variable name="s9" select="replace($s8, 'ta_at_rest compact parking', 'compact idle parking')"/>
    <xsl:variable name="s10" select="replace($s9, 'compact ta_at_rest park path', 'compact idle park path')"/>
    <xsl:variable name="s11" select="replace($s10, '\(0 bytes in ta_session_kept for idle sessions\)', '(0 bytes for idle sessions)')"/>
    <xsl:variable name="s12" select="replace($s11, ', matching d-jobs-between-events| \(matching d-jobs-between-events\)', '')"/>
    <xsl:variable name="s13" select="replace($s12, 'tools/intl-locale-data\.mjs writes a locale''s data in this form from CLDR''s JSON; ', '')"/>
    <xsl:variable name="s14" select="replace($s13, 'via host protocol ', 'via the host protocol ')"/>
    <xsl:sequence select="$s14"/>
  </xsl:function>
  <xsl:template match="text()" mode="h-to-s">
    <xsl:value-of select="f:clean-spec-text(.)"/>
  </xsl:template>
  <xsl:template match="h:code" mode="h-to-html">
    <xsl:param name="link-api-symbols" as="xs:boolean" select="false()" tunnel="yes"/>
    <xsl:variable name="sym" select="normalize-space(.)"/>
    <xsl:variable name="display" select="if ($sym = 'pending_requests') then 'pending async requests' else string(.)"/>
    <xsl:variable name="target" select="if (not($link-api-symbols) or exists(ancestor::h:a)) then '' else if ($sym = $api-op-names) then '#op-' || $sym else if ($sym = $api-type-names) then '#type-' || $sym else if (map:contains($api-const-to-enum, $sym)) then '#type-' || $api-const-to-enum($sym) else ''"/>
    <xsl:choose>
      <xsl:when test="$sym = 'pending_requests'">
        <xsl:value-of select="$display"/>
      </xsl:when>
      <xsl:when test="$target != ''">
        <a class="api-sym-link" href="{$target}">
          <code class="api-inline-code">
            <xsl:value-of select="$sym"/>
          </code>
        </a>
      </xsl:when>
      <xsl:otherwise>
        <code class="api-inline-code">
          <xsl:value-of select="."/>
        </code>
      </xsl:otherwise>
    </xsl:choose>
  </xsl:template>
  <xsl:template match="h:em" mode="h-to-html">
    <em>
      <xsl:apply-templates mode="h-to-html"/>
    </em>
  </xsl:template>
  <xsl:template match="h:strong" mode="h-to-html">
    <strong>
      <xsl:apply-templates mode="h-to-html"/>
    </strong>
  </xsl:template>
  <xsl:template match="h:a" mode="h-to-html">
    <a href="{@href}">
      <xsl:apply-templates mode="h-to-html"/>
    </a>
  </xsl:template>
  <xsl:template match="h:p" mode="h-to-html">
    <p class="api-op__p">
      <xsl:apply-templates mode="h-to-html"/>
    </p>
  </xsl:template>
  <xsl:template match="h:ul" mode="h-to-html">
    <ul class="api-op__list">
      <xsl:apply-templates mode="h-to-html"/>
    </ul>
  </xsl:template>
  <xsl:template match="h:ol" mode="h-to-html">
    <ol class="api-op__list">
      <xsl:apply-templates mode="h-to-html"/>
    </ol>
  </xsl:template>
  <xsl:template match="h:li" mode="h-to-html">
    <li>
      <xsl:apply-templates mode="h-to-html"/>
    </li>
  </xsl:template>
  <xsl:template match="h:dl" mode="h-to-html">
    <dl class="spec-dl">
      <xsl:apply-templates mode="h-to-html"/>
    </dl>
  </xsl:template>
  <xsl:template match="h:dt" mode="h-to-html">
    <dt>
      <xsl:apply-templates mode="h-to-html"/>
    </dt>
  </xsl:template>
  <xsl:template match="h:dd" mode="h-to-html">
    <dd>
      <xsl:apply-templates mode="h-to-html"/>
    </dd>
  </xsl:template>
  <xsl:template match="h:pre" mode="h-to-html">
    <pre class="spec-pre">
      <code>
        <xsl:value-of select="."/>
      </code>
    </pre>
  </xsl:template>
  <xsl:template match="h:table" mode="h-to-html">
    <div class="table-wrap">
      <table class="table spec-table">
        <xsl:apply-templates mode="h-to-html"/>
      </table>
    </div>
  </xsl:template>
  <xsl:template match="h:thead | h:tbody | h:tr | h:th | h:td" mode="h-to-html">
    <xsl:element name="{local-name()}">
      <xsl:apply-templates mode="h-to-html"/>
    </xsl:element>
  </xsl:template>
  <xsl:template match="text()" mode="h-to-html">
    <xsl:value-of select="f:clean-spec-text(.)"/>
  </xsl:template>
  <xsl:template match="s:page[@id = 'docs-api']" mode="body-end">
    <script xsl:expand-text="no">(()=&gt;{const openTarget=()=&gt;{const id=location.hash.slice(1);if(!id)return;const el=document.getElementById(id);if(!el)return;let cur=el;while(cur){if(cur.tagName==='DETAILS')cur.open=true;cur=cur.parentElement;}el.scrollIntoView({block:'start'});};window.addEventListener('hashchange',openTarget);openTarget();})();</script>
  </xsl:template>
  <xsl:template name="emit-exhibit-facts-json">
    <xsl:variable name="wasm-host-doc" select="doc(resolve-uri('../data/wasm-host.xml', base-uri($site)))/b:comparison"/>
    <xsl:variable name="fact-keys" as="xs:string*" select="(         'memory.session.idle', 'memory.tinyscript.idle-1m',         'memory.base.total',         'memory.program.baseline',         'memory.engine.min-kib',         'memory.engine.recommended',         'memory.djs.idle',         'memory.quickjs-wasi.idle',         'memory.quickjs-ng.idle',         'round-robin.tinyscript.bytes',         'round-robin.tinyscript.ram-1m',         'round-robin.djs.ram-1m',         'test262.tinyscript.in-scope.done',         'test262.tinyscript.in-scope.of',         'test262.tinyscript.in-scope.pct',         'test262.djs.all.pct',         'test262.djs.active.pct'       )"/>
    <xsl:variable name="facts-map" as="map(xs:string, xs:string)" select="map:merge(for $k in $fact-keys return map:entry($k, f:fact-by-id($k)))"/>
    <xsl:variable name="sm-map" as="map(xs:string, map(*))" select="map:merge(         for $e in $session-memory-doc/sm:engines/sm:engine         let $runs-map := map:merge(           for $r in $e/sm:run           return map:entry(string($r/@scenario), map {             'sessions': xs:integer($r/@sessions),             'records': xs:integer($r/@records),             'logicalBytes': xs:integer($r/@logical-bytes),             'baseBytes': xs:integer($r/@base-bytes),             'liveBytes': xs:integer($r/@live-bytes),             'offloadRawBytes': xs:integer($r/@offload-raw-bytes),             'offloadGzBytes': xs:integer($r/@offload-gz-bytes)           })         )         return map:entry(string($e/@id), map {           'name': string($e/@name),           'baseKiB': xs:double($e/sm:model/@base-kib),           'idleKiB': xs:double($e/sm:model/@idle-kib),           'heapMultiplier': xs:double($e/sm:model/@heap-multiplier),           'canOffload': $e/@can-offload = 'true',           'offloadRawKiB': xs:double($e/sm:model/@offload-fixed-kib),           'offloadRawMultiplier': xs:double($e/sm:model/@offload-raw-multiplier),           'offloadGzKiB': xs:double($e/sm:model/@offload-gz-fixed-kib),           'offloadGzMultiplier': xs:double($e/sm:model/@offload-gz-multiplier),           'offloadNote': string($e/@offload-note),           'runs': $runs-map         })       )"/>
    <xsl:variable name="rr-map" as="map(xs:string, map(*))" select="map:merge(         for $e in $round-robin-doc/rr:engines/rr:engine         return map:entry(string($e/@id), map {           'name': string($e/@name),           'baseBytes': xs:double($e/rr:model/@base-bytes),           'bytesPerInstance': xs:double($e/rr:model/@bytes-per-instance),           'eventsPerSec': xs:double($e/rr:model/@events-per-sec)         })       )"/>
    <xsl:variable name="wh-map" as="map(xs:string, map(*))" select="map:merge(         for $id in ('calls', 'deadline')         let $row := $wasm-host-doc/b:row[@id = $id][1]         return map:entry($id, map {           'file': $id || '.ts',           'label': string($row/@label),           'wasmMs': xs:double($row/b:value[1]),           'wasiMs': xs:double($row/b:value[2]),           'nativeMs': xs:double($row/b:value[3]),           'qjsMs': xs:double($row/b:value[4])         })       )"/><xsl:variable name="ibex-libs-doc" select="doc(resolve-uri('../data/real-libraries-ibex.xml', base-uri($site)))/b:comparison"/><xsl:variable name="ibex-cold-doc" select="doc(resolve-uri('../data/cold-boot-ibex.xml', base-uri($site)))/b:comparison"/><xsl:variable name="ibex-sm-doc" select="doc(resolve-uri('../examples/ibex-memory/session-memory.xml', base-uri($site)))/sm:session-memory"/><xsl:variable name="ibex-rr-doc" select="doc(resolve-uri('../examples/ibex-memory/round-robin.xml', base-uri($site)))/rr:round-robin"/><xsl:variable name="ibex-bench-map" as="map(*)" select="let $cold := $ibex-cold-doc/b:row[@id = 'cold-boot'][1], $sm := $ibex-sm-doc/sm:engines/sm:engine[@id = 'ibex'][1]/sm:model, $rr := $ibex-rr-doc/rr:engines/rr:engine[@id = 'ibex'][1]/rr:model return map {         'hostRamGB': xs:integer($round-robin-doc/@host-ram-gb),         'coldBoot': map {           'tsTsbMs': xs:double($cold/b:value[1]),           'ibexStandaloneMs': xs:double($cold/b:value[2]),           'tsJsMs': xs:double($cold/b:value[3]),           'ibexRunMs': xs:double($cold/b:value[4]),           'nodeMs': xs:double($cold/b:value[5])         },         'memory': map {           'idleKiB': xs:double($sm/@idle-kib),           'heapMultiplier': xs:double($sm/@heap-multiplier),           'offloadRawKiB': xs:double($sm/@offload-fixed-kib),           'offloadGzKiB': xs:double($sm/@offload-gz-fixed-kib),           'rrBytesPerInstance': xs:double($rr/@bytes-per-instance),           'rrUsPerEvent': xs:double($rr/@us-per-event),           'rrEventsPerSec': xs:integer($rr/@events-per-sec)         },         'libs': array {           for $r in $ibex-libs-doc/b:row           return map {             'id': string($r/@id),             'label': string($r/@label),             'tsMs': xs:double($r/b:value[1]),             'ibexMs': xs:double($r/b:value[2])           }         }       }"/>
    <script type="application/json" data-exhibit-facts="true">
      <xsl:value-of disable-output-escaping="no" select="serialize(map { 'facts': $facts-map, 'sessionMemory': $sm-map, 'roundRobin': $rr-map, 'wasmHost': $wh-map, 'ibexBench': $ibex-bench-map }, map { 'method': 'json' })"/>
    </script>
  </xsl:template>
  <xsl:template match="h:p" mode="h-to-s">
    <s:p>
      <xsl:apply-templates mode="h-to-s"/>
    </s:p>
  </xsl:template>
  <xsl:template match="h:ul | h:ol" mode="h-to-s">
    <s:list>
      <xsl:apply-templates mode="h-to-s"/>
    </s:list>
  </xsl:template>
  <xsl:template match="h:li" mode="h-to-s">
    <s:item>
      <s:text>
        <xsl:apply-templates mode="h-to-s"/>
      </s:text>
    </s:item>
  </xsl:template>
  <xsl:function name="f:wrap-svg-lines" as="xs:string+">
    <xsl:param name="text" as="xs:string"/>
    <xsl:param name="max-len" as="xs:integer"/>
    <xsl:variable name="t" select="normalize-space($text)"/>
    <xsl:choose>
      <xsl:when test="string-length($t) le $max-len">
        <xsl:sequence select="$t"/>
      </xsl:when>
      <xsl:otherwise>
        <xsl:variable name="head" select="substring($t, 1, $max-len)"/>
        <xsl:variable name="cut-space" select="if (contains($head, ' ')) then string-length($head) - string-length(tokenize($head, ' ')[last()]) else 0"/>
        <xsl:variable name="cut-delim" select="             if ($cut-space gt ($max-len idiv 2)) then $cut-space             else if (contains($head, ',')) then string-length($head) - string-length(tokenize($head, ',')[last()])             else if (contains($head, '(')) then string-length($head) - string-length(tokenize($head, '\(')[last()])             else $max-len"/>
        <xsl:variable name="cut" select="if ($cut-delim gt 6) then $cut-delim else $max-len"/>
        <xsl:variable name="first" select="normalize-space(substring($t, 1, $cut))"/>
        <xsl:variable name="rest" select="normalize-space(substring($t, $cut + 1))"/>
        <xsl:sequence select="if ($rest != '') then ($first, f:wrap-svg-lines($rest, $max-len)) else $first"/>
      </xsl:otherwise>
    </xsl:choose>
  </xsl:function>
  <xsl:template match="s:section[@id = 'examples' and parent::s:page[@id = 'docs-protocol']]" priority="3">
    <section id="examples" class="section proto-section" aria-labelledby="examples-heading">
      <div class="wrap">
        <header class="section__head">
          <h2 id="examples-heading">
            <a class="section__anchor" href="#examples">Worked interactions</a>
          </h2>
        </header>
        <p class="proto-lead">Each interaction traces a conformance vector across guest, engine and host.</p>
        <ta-tabs data-local="true" class="proto-examples-tabs">
          <div role="tablist" class="ta-tabs ta-tabs--segmented ta-seg" aria-label="Worked protocol interactions">
            <xsl:for-each select="$proto/p:examples/p:interaction">
              <xsl:variable name="short" select="                   if (@id = 'sync-request') then 'Sync request'                   else if (@id = 'async-pipelining') then 'Async pipelining'                   else if (@id = 'console-notification') then 'Notifications'                   else if (@id = 'promise-rejection') then 'Rejections'                   else if (@id = 'thrown-reply') then 'Thrown reply'                   else string(p:title)"/>
              <button type="button" role="tab" class="ta-tab" id="tab-example-{@id}" aria-controls="panel-example-{@id}" aria-selected="{if (position() eq 1) then 'true' else 'false'}" tabindex="{if (position() eq 1) then '0' else '-1'}">
                <xsl:value-of select="$short"/>
              </button>
            </xsl:for-each>
          </div>
          <xsl:for-each select="$proto/p:examples/p:interaction">
            <xsl:variable name="steps" select="p:step"/>
            <xsl:variable name="x-guest" as="xs:integer" select="148"/>
            <xsl:variable name="x-engine" as="xs:integer" select="432"/>
            <xsl:variable name="x-host" as="xs:integer" select="804"/>
            <xsl:variable name="step-meta" as="map(xs:string, item()*)*" select="                 for $st in $steps return (                   let $is-guest := $st/@from = 'guest' or $st/@to = 'guest',                       $primary :=                         if ($st/@call and $st/@note) then string($st/@call) || ' · ' || f:clean-spec-text(string($st/@note))                         else if ($st/@call) then string($st/@call)                         else if ($st/@status and $st/@method and $st/@request) then string($st/@status) || ' · ' || string($st/@method) || ' (#' || string($st/@request) || ')'                         else if ($st/@status and $st/@method) then string($st/@status) || ' · ' || string($st/@method)                         else if ($st/@status and $st/@note) then string($st/@status) || ' · ' || f:clean-spec-text(string($st/@note))                         else if ($st/@status) then string($st/@status)                         else if ($st/@note) then f:clean-spec-text(string($st/@note))                         else '',                       $lbl-lines := f:wrap-svg-lines($primary, if ($is-guest) then 34 else 50),                       $pl-lines := if (exists($st/@payload)) then f:wrap-svg-lines(string($st/@payload), 50) else (),                       $above := 10 + count($lbl-lines) * 14,                       $below := if (exists($pl-lines)) then (16 + count($pl-lines) * 14 + 10) else 12                   return map {                     'lbl': $lbl-lines,                     'pl': $pl-lines,                     'above': $above,                     'h': $above + $below                   }                 )"/>
            <xsl:variable name="row-heights" as="xs:integer*" select="$step-meta ! xs:integer(.('h'))"/>
            <xsl:variable name="top-y" as="xs:integer" select="66"/>
            <xsl:variable name="body-h" as="xs:integer" select="sum($row-heights)"/>
            <xsl:variable name="svg-h" as="xs:integer" select="$top-y + $body-h + 52"/>
            <article id="panel-example-{@id}" role="tabpanel" aria-labelledby="tab-example-{@id}" class="proto-example" data-example-id="{@id}">
              <xsl:if test="position() gt 1">
                <xsl:attribute name="hidden">hidden</xsl:attribute>
              </xsl:if>
              <header class="proto-example__head">
                <h3 class="proto-example__title" id="example-{@id}">
                  <xsl:value-of select="normalize-space(p:title)"/>
                </h3>
              </header>
              <div class="proto-example__summary proto-prose">
                <xsl:apply-templates select="p:summary/node()" mode="h-to-html"/>
              </div>
              <xsl:if test="normalize-space(p:script) != ''">
                <figure class="ta-code code proto-example__code">
                  <pre tabindex="0">
                    <code data-language="typescript">
                      <xsl:value-of select="replace(replace(string(p:script), '^\s*\n', ''), '\n\s*$', '')"/>
                    </code>
                  </pre>
                </figure>
              </xsl:if>
              <figure class="api-diagram proto-seq-diagram" aria-label="{normalize-space(p:title)} sequence diagram">
                <svg class="api-diagram__svg proto-seq__svg" viewBox="0 0 860 {$svg-h}" role="img" aria-label="{normalize-space(p:title)} sequence diagram across guest, engine and host lifelines.">
                  <g class="seq-lifeline-head">
                    <rect x="{$x-guest - 56}" y="8" width="112" height="38" rx="7" class="ad-node ad-node--neutral"/>
                    <text x="{$x-guest}" y="25" text-anchor="middle" class="ad-title seq-actor-title">GUEST</text>
                    <text x="{$x-guest}" y="39" text-anchor="middle" class="ad-sub seq-actor-sub">JS / TS script</text>
                    <rect x="{$x-engine - 60}" y="8" width="120" height="38" rx="7" class="ad-node ad-node--amber"/>
                    <text x="{$x-engine}" y="25" text-anchor="middle" class="ad-title seq-actor-title">ENGINE</text>
                    <text x="{$x-engine}" y="39" text-anchor="middle" class="ad-sub seq-actor-sub">tinyscript C11</text>
                    <rect x="{$x-host - 50}" y="8" width="100" height="38" rx="7" class="ad-node ad-node--pine"/>
                    <text x="{$x-host}" y="25" text-anchor="middle" class="ad-title seq-actor-title">HOST</text>
                    <text x="{$x-host}" y="39" text-anchor="middle" class="ad-sub seq-actor-sub">Your embedder</text>
                  </g>
                  <line x1="{$x-guest}" y1="46" x2="{$x-guest}" y2="{$svg-h - 38}" class="seq-rail"/>
                  <line x1="{$x-engine}" y1="46" x2="{$x-engine}" y2="{$svg-h - 38}" class="seq-rail seq-rail--engine"/>
                  <line x1="{$x-host}" y1="46" x2="{$x-host}" y2="{$svg-h - 38}" class="seq-rail seq-rail--host"/>
                  <xsl:for-each select="$steps">
                    <xsl:variable name="idx" select="position()"/>
                    <xsl:variable name="meta" select="$step-meta[$idx]"/>
                    <xsl:variable name="y-start" as="xs:integer" select="$top-y + sum($row-heights[position() lt $idx])"/>
                    <xsl:variable name="rh" as="xs:integer" select="xs:integer($meta('h'))"/>
                    <xsl:variable name="above" as="xs:integer" select="xs:integer($meta('above'))"/>
                    <xsl:variable name="x1" as="xs:integer" select="if (@from = 'guest') then $x-guest else if (@from = 'engine') then $x-engine else $x-host"/>
                    <xsl:variable name="x2" as="xs:integer" select="if (@to = 'guest') then $x-guest else if (@to = 'engine') then $x-engine else $x-host"/>
                    <xsl:variable name="dir" as="xs:integer" select="if ($x2 gt $x1) then 1 else -1"/>
                    <xsl:variable name="mid-x" as="xs:double" select="($x1 + $x2) div 2"/>
                    <xsl:variable name="is-guest" select="@from = 'guest' or @to = 'guest'"/>
                    <xsl:variable name="is-err" select="@status = ('INVALID', 'THROWN', 'TRAP', 'LIMIT', 'UNSUPPORTED')"/>
                    <xsl:variable name="is-park" select="@status = ('EFFECT', 'NOTIFY', 'WAITING', 'YIELD', 'SUSPENDED')"/>
                    <xsl:variable name="is-call" select="exists(@call)"/>
                    <xsl:variable name="tone" select="                         if ($is-err) then 'rust'                         else if ($is-park) then 'amber'                         else if ($is-call) then 'pine'                         else if ($is-guest) then 'guest'                         else 'muted'"/>
                    <xsl:variable name="line-y" as="xs:integer" select="$y-start + $above"/>
                    <xsl:variable name="label-lines" as="xs:string*" select="$meta('lbl')"/>
                    <xsl:variable name="pl-lines" as="xs:string*" select="$meta('pl')"/>
                    <g class="seq-step seq-step--{$tone}">
                      <xsl:if test="exists($pl-lines) or $is-err">
                        <rect x="34" y="{$y-start - 2}" width="814" height="{$rh - 2}" rx="6" class="seq-row-bg seq-row-bg--{$tone}"/>
                      </xsl:if>
                      <text x="24" y="{$line-y + 4}" text-anchor="end" class="seq-step-num">
                        <xsl:value-of select="$idx"/>
                      </text>
                      <xsl:for-each select="$label-lines">
                        <xsl:variable name="li" select="position()"/>
                        <xsl:variable name="ln" select="count($label-lines)"/>
                        <text x="{$mid-x}" y="{$line-y - 7 - (($ln - $li) * 14)}" text-anchor="middle" class="seq-lbl seq-lbl--{$tone}">
                          <xsl:value-of select="."/>
                        </text>
                      </xsl:for-each>
                      <line x1="{$x1}" y1="{$line-y}" x2="{$x2 - ($dir * 8)}" y2="{$line-y}" class="seq-arrow seq-arrow--{$tone}"/>
                      <polygon points="{$x2 - ($dir * 9)},{$line-y - 4.5} {$x2},{$line-y} {$x2 - ($dir * 9)},{$line-y + 4.5}" class="seq-head seq-head--{$tone}"/>
                      <xsl:if test="exists($pl-lines)">
                        <xsl:variable name="pn" select="count($pl-lines)"/>
                        <xsl:variable name="box-h" as="xs:integer" select="8 + $pn * 14"/>
                        <xsl:variable name="box-w" as="xs:integer" select="min((348, max((148, max($pl-lines ! string-length(.)) * 6 + 22))))"/>
                        <rect x="{$mid-x - ($box-w div 2)}" y="{$line-y + 6}" width="{$box-w}" height="{$box-h}" rx="4" class="seq-payload-box seq-payload-box--{$tone}"/>
                        <xsl:for-each select="$pl-lines">
                          <text x="{$mid-x}" y="{$line-y + 6 + position() * 14 - 2}" text-anchor="middle" class="seq-payload-txt">
                            <xsl:value-of select="."/>
                          </text>
                        </xsl:for-each>
                      </xsl:if>
                    </g>
                  </xsl:for-each>
                  <g class="seq-lifeline-foot">
                    <rect x="{$x-guest - 40}" y="{$svg-h - 32}" width="80" height="22" rx="5" class="ad-node ad-node--neutral"/>
                    <text x="{$x-guest}" y="{$svg-h - 17}" text-anchor="middle" class="seq-foot-lbl">GUEST</text>
                    <rect x="{$x-engine - 44}" y="{$svg-h - 32}" width="88" height="22" rx="5" class="ad-node ad-node--amber"/>
                    <text x="{$x-engine}" y="{$svg-h - 17}" text-anchor="middle" class="seq-foot-lbl">ENGINE</text>
                    <rect x="{$x-host - 38}" y="{$svg-h - 32}" width="76" height="22" rx="5" class="ad-node ad-node--pine"/>
                    <text x="{$x-host}" y="{$svg-h - 17}" text-anchor="middle" class="seq-foot-lbl">HOST</text>
                  </g>
                </svg>
              </figure>
              <xsl:variable name="hex-steps" select="$steps[exists(@hex)]"/>
              <xsl:if test="exists($hex-steps)">
                <details class="proto-disclosure proto-example__hex">
                  <summary class="proto-disclosure__summary">
                    <span>Wire bytes (CBOR hex)</span>
                    <span class="proto-disclosure__count">
                      <xsl:value-of select="concat(count($hex-steps), if (count($hex-steps) eq 1) then ' frame' else ' frames')"/>
                    </span>
                  </summary>
                  <div class="proto-disclosure__body">
                    <div class="table-wrap">
                      <table class="table proto-table proto-hex-table">
                        <thead>
                          <tr>
                            <th scope="col">Step</th>
                            <th scope="col">Direction</th>
                            <th scope="col">Frame</th>
                            <th scope="col">Diagnostic CBOR &amp; hex</th>
                          </tr>
                        </thead>
                        <tbody>
                          <xsl:for-each select="$steps">
                            <xsl:if test="exists(@hex)">
                              <tr>
                                <td>
                                  <code>#<xsl:value-of select="position()"/></code>
                                </td>
                                <td>
                                  <code><xsl:value-of select="@from"/> → <xsl:value-of select="@to"/></code>
                                </td>
                                <td>
                                  <span class="proto-pill">
                                    <xsl:value-of select="@frame"/>
                                  </span>
                                </td>
                                <td class="proto-hex-cell">
                                  <xsl:if test="exists(@payload)">
                                    <div class="proto-hex-diag">
                                      <code>
                                        <xsl:value-of select="@payload"/>
                                      </code>
                                    </div>
                                  </xsl:if>
                                  <code class="proto-hex-bytes">
                                    <xsl:value-of select="@hex"/>
                                  </code>
                                </td>
                              </tr>
                            </xsl:if>
                          </xsl:for-each>
                        </tbody>
                      </table>
                    </div>
                  </div>
                </details>
              </xsl:if>
            </article>
          </xsl:for-each>
        </ta-tabs>
      </div>
    </section>
  </xsl:template>
  <xsl:template match="s:page[@id = 'docs-protocol']" mode="body-end">
    <script type="module" src="/assets/components/tabs.mjs?v={$version}"/>
    <script xsl:expand-text="no">(()=&gt;{const syncHash=()=&gt;{const h=location.hash;if(!h.startsWith('#example-'))return;const id=h.slice('#example-'.length);const tab=document.getElementById('tab-example-'+id);if(tab){tab.click();tab.scrollIntoView({block:'start'});}};window.addEventListener('hashchange',syncHash);syncHash();})();</script>
  </xsl:template>
</xsl:stylesheet>
