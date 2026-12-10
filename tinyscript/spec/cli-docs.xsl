<?xml version="1.0" encoding="UTF-8"?>
<!-- Writes docs/cli.md from spec/cli.xml: the tinyscript tool's commands, flags and examples, as the
     help shows them, and the commands and flags kept for older callers. mise run cli-docs writes it;
     the spec target fails when the committed file differs from what this writes. -->
<xsl:stylesheet xmlns:xsl="http://www.w3.org/1999/XSL/Transform" xmlns:xs="http://www.w3.org/2001/XMLSchema"
                xmlns:cli="urn:tinyscript:cli" exclude-result-prefixes="#all" version="3.0">
  <xsl:output method="text"/>

  <xsl:function name="cli:cell" as="xs:string">
    <!-- Text in a Markdown table's cell, where a bar would end the cell even inside a code span. -->
    <xsl:param name="text" as="xs:string"/>
    <xsl:sequence select="replace($text, '\|', '\\|')"/>
  </xsl:function>

  <xsl:function name="cli:flag" as="xs:string">
    <xsl:param name="option" as="element(option)"/>
    <xsl:sequence select="'`' || string-join(($option/@short ! ('-' || .), '--' || $option/@name), ', ')
      || (if ($option/@value) then ' ' || $option/@value else '') || '`'"/>
  </xsl:function>

  <xsl:function name="cli:requires" as="xs:string">
    <xsl:param name="option" as="element(option)"/>
    <xsl:sequence select="string-join($option/requires ! (' (with `--' || @option || (if (@value) then ' ' || @value else '') || '`)'))"/>
  </xsl:function>

  <xsl:function name="cli:usage" as="xs:string">
    <xsl:param name="command" as="element(command)"/>
    <xsl:variable name="cli" select="root($command)/cli"/>
    <xsl:sequence select="$cli/@program || (if ($command/@name = $cli/@default) then '' else ' ' || $command/@name)
      || ' [flags] ' || $command/operands/@usage"/>
  </xsl:function>

  <xsl:function name="cli:section" as="xs:string*">
    <!-- A command's section: its usage, what it does, its flags and its examples. -->
    <xsl:param name="command" as="element(command)"/>
    <xsl:param name="title" as="xs:string"/>
    <xsl:variable name="options" select="root($command)/cli/options/option"/>
    <xsl:variable name="flags" select="(for $use in $command/uses return $options[@name = $use/@option][not(xs:boolean(@hidden))], $options[@name = 'help'])"/>
    <xsl:sequence select="(
      '## ' || $title, '',
      '```sh', cli:usage($command), '```', '',
      $command/summary || '.' || (if ($command/description) then ' ' || $command/description else ''), '',
      '| Flag | What it does |', '| --- | --- |',
      $flags ! ('| ' || cli:cell(cli:flag(.)) || ' | ' || cli:cell(summary || cli:requires(.)) || ' |'), '',
      if ($command/example) then ('```sh', cli:examples($command/example), '```', '') else ())"/>
  </xsl:function>

  <xsl:function name="cli:examples" as="xs:string*">
    <!-- Example commands, each with what it does as a comment, the comments aligned. -->
    <xsl:param name="examples" as="element(example)+"/>
    <xsl:variable name="column" select="max($examples ! string-length(@command)) + 2"/>
    <xsl:sequence select="$examples ! (@command || string-join((1 to $column - string-length(@command)) ! ' ') || '# ' || .)"/>
  </xsl:function>

  <xsl:template match="/cli">
    <xsl:variable name="cli" select="."/>
    <xsl:variable name="default" select="commands/command[@name = $cli/@default]"/>
    <xsl:variable name="listed" select="commands/command[not(xs:boolean(@hidden))]"/>
    <xsl:variable name="kept-commands" select="commands/command[xs:boolean(@hidden)] except $default"/>
    <xsl:variable name="kept-options" select="options/option[xs:boolean(@hidden)]"/>
    <xsl:value-of select="string-join((
      '# The ' || @program || ' command line', '',
      '&lt;!-- Generated from spec/cli.xml by spec/cli-docs.xsl: edit those, then run mise run cli-docs. --&gt;', '',
      summary, '',
      description, '',
      '```sh', @program || ' [flags] FILE [ARGS...]', @program || ' COMMAND [flags] ...', '```', '',
      '| Command | What it does |', '| --- | --- |',
      '| `' || @program || ' ' || $default/operands/@usage || '` | ' || cli:cell($default/summary) || ' |',
      $listed ! ('| `' || cli:cell($cli/@program || ' ' || @name || ' ' || operands/@usage) || '` | ' || cli:cell(summary) || ' |'), '',
      cli:section($default, 'Running a program'),
      $listed ! cli:section(., $cli/@program || ' ' || @name),
      if (exists(($kept-commands, $kept-options))) then (
        '## Kept for older callers', '',
        'These still work and are left out of the help. spec/cli-callers.xml lists who still calls them.', '',
        '| Command or flag | Replaced by, or what it does |', '| --- | --- |',
        $kept-commands ! ('| `' || $cli/@program || ' ' || @name || '` | `' || cli:cell(@replaced-by) || '` |'),
        for $option in $kept-options return '| ' || cli:cell(cli:flag($option)) || ' | ' || cli:cell($option/summary)
          || ' (' || string-join($cli/commands/command[uses/@option = $option/@name]/@name, ', ') || ') |',
        '') else ()), '&#xA;')"/>
  </xsl:template>
</xsl:stylesheet>
