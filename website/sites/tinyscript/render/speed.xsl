<?xml version="1.0" encoding="UTF-8"?>
<!-- tinyscript's benchmark report (tinyscript/bench/report.xml, valid
     against tinyscript/bench/report.xsd) as the pages' speed comparison
     (data/speed.xml, a <comparison> of the kit's bars.xsd): each workload
     every engine timed, its median warm call in each, the faster the
     better. A workload an engine failed or skipped is left out; the
     report says why. With of="profile", the execution profiles instead
     (data/profiles.xml): each profile's median whole run, on the engines
     that ran every profile. mise run workloads runs it. -->
<xsl:stylesheet version="3.0"
                xmlns:xsl="http://www.w3.org/1999/XSL/Transform"
                xmlns:xs="http://www.w3.org/2001/XMLSchema"
                xmlns:r="https://www.tinyactors.dev/ns/tinyscript/bench"
                xmlns="https://www.tinyactors.dev/ns/bars"
                exclude-result-prefixes="xs r" expand-text="yes">
  <xsl:output method="xml" indent="yes"/>

  <!-- The commit of the specification pin the report was read at. -->
  <xsl:param name="pin" as="xs:string"/>
  <!-- What to compare: workload or profile. -->
  <xsl:param name="of" as="xs:string" select="'workload'"/>

  <xsl:template match="/r:report[$of = 'profile']" priority="1">
    <xsl:variable name="profiles" select="r:profile"/>
    <xsl:variable name="engines" select="r:engine[let $id := @id return every $p in $profiles satisfies $p/r:time/@engine = $id]"/>
    <xsl:comment> Written by mise run workloads from tinyscript's bench/report.xml: do not edit. </xsl:comment>
    <comparison better="lower" measure="time">
      <about>Median whole run of each execution profile in milliseconds, its load included, measured by mise run bench:report on {@date} at tinyscript commit {substring(@commit, 1, 8)} on {r:machine/r:cpu} ({r:machine/r:cores} cores), on the engines that ran every profile: {string-join($engines ! (@name || ' ' || @version), ', ')}; bench/report.xml at {$pin}</about>
      <xsl:for-each select="$engines">
        <competitor>{@name}</competitor>
      </xsl:for-each>
      <xsl:for-each select="$profiles">
        <xsl:variable name="profile" select="."/>
        <row id="{@id}" label="{r:label}">
          <xsl:for-each select="$engines">
            <value>{$profile/r:time[@engine = current()/@id]/@milliseconds}</value>
          </xsl:for-each>
        </row>
      </xsl:for-each>
    </comparison>
  </xsl:template>

  <xsl:template match="/r:report">
    <xsl:variable name="engines" select="r:engine"/>
    <xsl:comment> Written by mise run workloads from tinyscript's bench/report.xml: do not edit. </xsl:comment>
    <comparison better="lower" measure="time">
      <about>Median warm call of each workload in milliseconds, measured by mise run bench:report on {@date} at tinyscript commit {substring(@commit, 1, 8)} on {r:machine/r:cpu} ({r:machine/r:cores} cores): {string-join($engines ! (@name || ' ' || @version || (if (@runs = 'webassembly') then ' on ' || @host else ' native')), ', ')}; bench/report.xml at {$pin}</about>
      <xsl:for-each select="$engines">
        <competitor>{@name}</competitor>
      </xsl:for-each>
      <xsl:for-each select="r:workload[count(r:time) = count($engines)]">
        <xsl:variable name="workload" select="."/>
        <row id="{@id}" label="{r:label}">
          <xsl:for-each select="$engines">
            <value>{$workload/r:time[@engine = current()/@id]/@milliseconds}</value>
          </xsl:for-each>
        </row>
      </xsl:for-each>
    </comparison>
  </xsl:template>
</xsl:stylesheet>
