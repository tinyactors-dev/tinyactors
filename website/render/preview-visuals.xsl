<?xml version="1.0" encoding="UTF-8"?>
<xsl:stylesheet version="4.0"
                xmlns:xsl="http://www.w3.org/1999/XSL/Transform"
                xmlns:s="https://www.tinyactors.dev/ns/site"
                exclude-result-prefixes="s"
                expand-text="yes">

  <!-- Illustrations for the design comparisons. The baseline uses the
       same content and static deployment diagram without these exhibits. -->
  <xsl:template name="preview-hero-art">
    <xsl:variable name="design" select="parent::s:page/@design"/>
    <xsl:if test="$design = ('proof-first', 'editorial', 'blueprint', 'poster', 'vignettes')">
      <div class="preview-hero-art" aria-hidden="true">
        <xsl:choose>
          <xsl:when test="$design = 'editorial'"><xsl:call-template name="preview-hero-plates"/></xsl:when>
          <xsl:when test="$design = 'poster'"><xsl:call-template name="preview-hero-routes"/></xsl:when>
          <xsl:otherwise>
            <svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 640 480" focusable="false">
              <defs>
                <radialGradient id="preview-hero-light">
                  <stop stop-color="currentColor" stop-opacity=".23"/>
                  <stop offset="1" stop-color="currentColor" stop-opacity="0"/>
                </radialGradient>
                <pattern id="preview-hero-grid" width="22" height="22" patternUnits="userSpaceOnUse">
                  <path d="M22 0H0V22" fill="none" stroke="currentColor" stroke-opacity=".22"/>
                </pattern>
              </defs>
              <circle cx="330" cy="228" r="220" fill="url(#preview-hero-light)"/>
              <circle cx="330" cy="228" r="196" fill="url(#preview-hero-grid)" opacity=".8"/>
              <g fill="none" stroke="currentColor">
                <circle cx="330" cy="228" r="196" opacity=".3"/>
                <circle cx="330" cy="228" r="153" opacity=".55" stroke-dasharray="2 7"/>
                <circle cx="330" cy="228" r="108" opacity=".35"/>
                <path d="M132 228H528M330 30V425" opacity=".24"/>
                <g class="preview-hero-art__routes" stroke-width="1.5">
                  <path d="M46 305H122L207 220H264M176 76H241L296 131V167M431 51V106L366 171"/>
                  <path d="M62 164H154L207 220M594 158H505L430 235H395M582 350H494L417 273H395"/>
                  <path d="M78 374H176L262 288H279M273 443V382L330 325V289M471 434V371L409 310V280"/>
                </g>
              </g>
              <g fill="currentColor">
                <circle cx="46" cy="305" r="4"/><circle cx="176" cy="76" r="4"/>
                <circle cx="62" cy="164" r="4"/><circle cx="594" cy="158" r="4"/>
                <circle cx="582" cy="350" r="4"/><circle cx="273" cy="443" r="4"/>
                <circle cx="78" cy="374" r="4"/><circle cx="431" cy="51" r="4"/>
                <circle cx="471" cy="434" r="4"/>
              </g>
              <rect x="264" y="167" width="132" height="122" rx="8" fill="var(--preview-art-ground)" stroke="currentColor"/>
              <g fill="currentColor">
                <path d="M281 190h98v76h-98z" opacity=".14"/>
                <path d="M288 195h22v22h-22zM319 195h22v22h-22zM350 195h22v22h-22zM288 226h22v22h-22zM350 226h22v22h-22z" opacity=".55"/>
                <rect x="319" y="226" width="22" height="22" rx="2"/>
              </g>
            </svg>
          </xsl:otherwise>
        </xsl:choose>
      </div>
    </xsl:if>
  </xsl:template>

  <xsl:template name="preview-hero-plates">
    <svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 640 480" focusable="false">
      <defs>
        <pattern id="preview-plate-hatch" width="9" height="9" patternUnits="userSpaceOnUse" patternTransform="rotate(45)">
          <path d="M0 0V9" stroke="currentColor" stroke-opacity=".35"/>
        </pattern>
      </defs>
      <path d="M135 286V118M474 276V108M276 436V268M612 424V256" fill="none" stroke="currentColor" stroke-dasharray="4 5" opacity=".5"/>
      <xsl:for-each select="(168, 84, 0)">
        <g transform="translate(0 {.})">
          <path d="M135 118l339-10 138 148-336 12z" fill="var(--preview-art-ground)" stroke="currentColor" stroke-width="2"/>
          <path d="M156 129l310-9 123 126-307 11z" fill="url(#preview-plate-hatch)" stroke="currentColor" stroke-opacity=".46"/>
          <path d="M198 153l247-7 82 78-244 9z" fill="var(--preview-art-ground)" stroke="currentColor" stroke-opacity=".8"/>
          <path d="M222 171l70-2 23 25 58-2 22-26 48-1 48 47" fill="none" stroke="currentColor" stroke-width="3"/>
          <path d="M289 168l-23 27 26 26m82-30 29 28" fill="none" stroke="currentColor" stroke-width="1.5"/>
          <g fill="currentColor">
            <circle cx="222" cy="171" r="4"/><circle cx="292" cy="169" r="5"/>
            <circle cx="373" cy="192" r="6"/><circle cx="491" cy="212" r="4"/>
          </g>
          <path d="M135 118v8l139 151 338-13v-8" fill="none" stroke="currentColor" opacity=".55"/>
        </g>
      </xsl:for-each>
    </svg>
  </xsl:template>

  <xsl:template name="preview-hero-routes">
    <svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 640 480" focusable="false">
      <defs>
        <pattern id="preview-poster-dots" width="11" height="11" patternUnits="userSpaceOnUse">
          <circle cx="3" cy="3" r="1.35" fill="currentColor"/>
        </pattern>
      </defs>
      <circle cx="416" cy="255" r="209" fill="url(#preview-poster-dots)" opacity=".6"/>
      <g fill="none" stroke="currentColor" stroke-linecap="round" stroke-linejoin="round" class="preview-hero-art__routes">
        <path d="M73 254h191l135-135h201M255 254h345M264 254l135 135h201" stroke-width="19"/>
        <path d="M140 283h116l142 141h224M289 237L398 86h224" stroke-width="2" opacity=".7"/>
      </g>
      <g fill="var(--preview-art-ground)" stroke="currentColor" stroke-width="13">
        <circle cx="75" cy="254" r="26"/>
        <circle cx="264" cy="254" r="31"/>
        <circle cx="602" cy="119" r="26"/>
        <circle cx="602" cy="254" r="26"/>
        <circle cx="602" cy="389" r="26"/>
      </g>
    </svg>
  </xsl:template>

  <xsl:template name="preview-proof-art">
    <xsl:variable name="design" select="parent::s:page/@design"/>
    <xsl:choose>
      <xsl:when test="@id = 'capacity' and $design = ('proof-first', 'blueprint', 'poster', 'patchwork', 'field-guide')">
        <div class="preview-exhibit preview-exhibit--capacity" aria-hidden="true">
          <svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 640 298" focusable="false">
            <defs>
              <pattern id="preview-actor-slots" width="16" height="16" patternUnits="userSpaceOnUse">
                <rect x="3" y="3" width="10" height="10" rx="2" fill="currentColor" opacity=".28"/>
              </pattern>
              <linearGradient id="preview-memory-plane" x2="1" y2="1">
                <stop stop-color="currentColor" stop-opacity=".17"/>
                <stop offset="1" stop-color="currentColor" stop-opacity=".02"/>
              </linearGradient>
            </defs>
            <g fill="none" stroke="currentColor">
              <path d="M85 46H28V246H85M555 46H612V246H555" opacity=".44" stroke-dasharray="3 5"/>
              <path d="M91 240V268H549V240M104 250V279H535V250" opacity=".4"/>
              <rect x="84" y="29" width="472" height="217" rx="8" fill="url(#preview-memory-plane)" stroke-opacity=".58"/>
              <rect x="102" y="47" width="436" height="177" rx="4" stroke-opacity=".35"/>
              <path d="M247 47V224M393 47V224M84 67H63M84 206H63M556 67H577M556 206H577" opacity=".46"/>
            </g>
            <g fill="url(#preview-actor-slots)">
              <rect x="112" y="64" width="128" height="144"/>
              <rect x="256" y="64" width="128" height="144"/>
              <rect x="400" y="64" width="128" height="144"/>
            </g>
            <g fill="currentColor">
              <rect class="preview-exhibit__signal" style="--beat:0" x="195" y="115" width="10" height="10" rx="2"/>
              <rect class="preview-exhibit__signal" style="--beat:1" x="307" y="131" width="10" height="10" rx="2"/>
              <rect class="preview-exhibit__signal" style="--beat:2" x="323" y="131" width="10" height="10" rx="2"/>
              <rect class="preview-exhibit__signal" style="--beat:3" x="451" y="147" width="10" height="10" rx="2"/>
              <rect class="preview-exhibit__signal" style="--beat:4" x="467" y="147" width="10" height="10" rx="2"/>
              <circle cx="28" cy="46" r="3"/><circle cx="612" cy="246" r="3"/>
            </g>
          </svg>
        </div>
      </xsl:when>
      <xsl:when test="@id = 'simulation' and $design = ('editorial', 'signal', 'vignettes', 'research', 'flow', 'patchwork')">
        <div class="preview-exhibit preview-exhibit--replay" aria-hidden="true">
          <svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 640 282" focusable="false">
            <defs>
              <pattern id="preview-trace-grid" width="24" height="24" patternUnits="userSpaceOnUse">
                <path d="M24 0H0V24" fill="none" stroke="currentColor" stroke-opacity=".12"/>
              </pattern>
            </defs>
            <rect x="25" y="31" width="590" height="220" rx="9" fill="url(#preview-trace-grid)" stroke="currentColor" stroke-opacity=".26"/>
            <g fill="none" stroke="currentColor" opacity=".3">
              <path d="M104 52V229M207 52V229M314 52V229M420 52V229M526 52V229" stroke-dasharray="3 5"/>
              <path d="M67 140H574"/>
            </g>
            <g fill="none" stroke="currentColor" stroke-width="2.5">
              <path d="M67 105H104V88H207V74H314V103H420V84H526V93H574" opacity=".5"/>
              <path d="M67 205H104V188H207V174H314V203H420V184H526V193H574" opacity=".5"/>
              <path class="preview-exhibit__trace" pathLength="1" d="M67 105H104V88H207V74H314V103H420V84H526V93H574"/>
              <path class="preview-exhibit__trace" pathLength="1" d="M67 205H104V188H207V174H314V203H420V184H526V193H574"/>
            </g>
            <g fill="currentColor">
              <xsl:for-each select="(0, 100)">
                <g transform="translate(0 {.})">
                  <circle cx="104" cy="88" r="5"/>
                  <path d="M207 67l7 7-7 7-7-7z"/>
                  <rect x="309" y="98" width="10" height="10" rx="2"/>
                  <path d="M420 77l7 7-7 7-7-7z"/>
                  <circle cx="526" cy="93" r="5"/>
                </g>
              </xsl:for-each>
            </g>
          </svg>
        </div>
      </xsl:when>
    </xsl:choose>
  </xsl:template>

  <xsl:template name="preview-playback">
    <div class="preview-deploy__controls" hidden="hidden">
      <button type="button" class="ta-btn ta-btn--secondary preview-deploy__button" aria-label="Play deployment animation">
        <svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
          <path class="preview-deploy__play" d="M9 5l11 7-11 7z"/>
          <path class="preview-deploy__pause" d="M9 5v14m6-14v14"/>
        </svg>
      </button>
      <div class="preview-deploy__beats" aria-hidden="true"><i/><i/><i/><i/></div>
    </div>
  </xsl:template>
</xsl:stylesheet>
