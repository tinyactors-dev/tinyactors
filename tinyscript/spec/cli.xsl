<?xml version="1.0" encoding="UTF-8"?>
<!-- Writes build/cli.inc from spec/cli.xml: the tinyscript tool's option and command tables, the
     struct its options are parsed into, and every help text, which apps/cli/main.c includes. -->
<xsl:stylesheet xmlns:xsl="http://www.w3.org/1999/XSL/Transform" xmlns:xs="http://www.w3.org/2001/XMLSchema"
                xmlns:cli="urn:tinyscript:cli" exclude-result-prefixes="#all" version="3.0">
  <xsl:output method="text"/>

  <!-- The version the version flag prints: a release build passes it (make TINYSCRIPT_VERSION=1.2.3);
       any other build is the specification's version, marked -dev. -->
  <xsl:param name="version" select="''"/>
  <xsl:variable name="printed-version" select="if (normalize-space($version)) then normalize-space($version)
    else doc('tinyscript.xml')/tinyscript/@version || '-dev'"/>

  <!-- The help's width, and the indentation of its tables. -->
  <xsl:variable name="width" select="80"/>
  <xsl:variable name="indent" select="'  '"/>

  <xsl:function name="cli:identifier" as="xs:string">
    <xsl:param name="name" as="xs:string"/>
    <xsl:sequence select="translate($name, '-', '_')"/>
  </xsl:function>

  <xsl:function name="cli:constant" as="xs:string">
    <xsl:param name="prefix" as="xs:string"/>
    <xsl:param name="name" as="xs:string"/>
    <xsl:sequence select="$prefix || upper-case(cli:identifier($name))"/>
  </xsl:function>

  <xsl:function name="cli:string" as="xs:string">
    <!-- A C string literal: one source line per line of the text, which ends with a newline. -->
    <xsl:param name="text" as="xs:string"/>
    <xsl:variable name="escaped" select="replace(replace($text, '\\', '\\\\'), '&quot;', '\\&quot;')"/>
    <xsl:sequence select="string-join(tokenize(replace($escaped, '&#xA;$', ''), '&#xA;') ! ('&quot;' || . || '\n&quot;'), '&#xA;    ')"/>
  </xsl:function>

  <xsl:function name="cli:pad" as="xs:string">
    <xsl:param name="text" as="xs:string"/>
    <xsl:param name="length" as="xs:integer"/>
    <xsl:sequence select="$text || string-join((1 to $length - string-length($text)) ! ' ')"/>
  </xsl:function>

  <xsl:function name="cli:wrap" as="xs:string*">
    <!-- The text's words in lines of at most $columns characters (a longer word has its own line). -->
    <xsl:param name="text" as="xs:string"/>
    <xsl:param name="columns" as="xs:integer"/>
    <xsl:iterate select="tokenize(normalize-space($text), ' ')">
      <xsl:param name="line" as="xs:string" select="''"/>
      <xsl:on-completion select="$line[. != '']"/>
      <xsl:choose>
        <xsl:when test="$line = ''">
          <xsl:next-iteration><xsl:with-param name="line" select="."/></xsl:next-iteration>
        </xsl:when>
        <xsl:when test="string-length($line) + 1 + string-length(.) le $columns">
          <xsl:next-iteration><xsl:with-param name="line" select="$line || ' ' || ."/></xsl:next-iteration>
        </xsl:when>
        <xsl:otherwise>
          <xsl:sequence select="$line"/>
          <xsl:next-iteration><xsl:with-param name="line" select="."/></xsl:next-iteration>
        </xsl:otherwise>
      </xsl:choose>
    </xsl:iterate>
  </xsl:function>

  <xsl:function name="cli:paragraph" as="xs:string">
    <xsl:param name="text" as="xs:string"/>
    <xsl:sequence select="string-join(cli:wrap($text, $width), '&#xA;')"/>
  </xsl:function>

  <xsl:function name="cli:table" as="xs:string">
    <!-- Rows of two columns, as maps with a left and a right: the left padded to the widest, the
         right wrapped under itself. When that leaves the right too narrow to read, each right goes
         on the lines under its left, indented. -->
    <xsl:param name="rows" as="map(*)*"/>
    <xsl:variable name="left" select="max($rows ! string-length(?left)) + 2"/>
    <xsl:sequence select="if ($width - string-length($indent) - $left lt 24) then string-join(for $row in $rows return
      ($indent || $row?left, cli:wrap($row?right, $width - string-length($indent) - 4) ! ($indent || '    ' || .)), '&#xA;')
      else string-join(for $row in $rows return
      let $lines := cli:wrap($row?right, $width - string-length($indent) - $left)
      return string-join(($indent || cli:pad($row?left, $left) || $lines[1],
        subsequence($lines, 2) ! ($indent || cli:pad('', $left) || .)), '&#xA;'), '&#xA;')"/>
  </xsl:function>

  <xsl:function name="cli:flag" as="xs:string">
    <!-- An option as the help shows it: its short name, its long name and its value. -->
    <xsl:param name="option" as="element(option)"/>
    <xsl:sequence select="(if ($option/@short) then '-' || $option/@short || ', ' else '    ') ||
      '--' || $option/@name || (if ($option/@value) then ' ' || $option/@value else '')"/>
  </xsl:function>

  <xsl:function name="cli:flags" as="xs:string">
    <!-- A command's visible flags in the order it lists them, and help last. -->
    <xsl:param name="command" as="element(command)"/>
    <xsl:variable name="options" select="root($command)/cli/options/option"/>
    <xsl:sequence select="cli:table((
      for $use in $command/uses return $options[@name = $use/@option][not(xs:boolean(@hidden))],
      $options[@name = 'help']) ! map { 'left': cli:flag(.), 'right': string(summary) })"/>
  </xsl:function>

  <xsl:function name="cli:examples" as="xs:string">
    <xsl:param name="command" as="element(command)"/>
    <xsl:sequence select="cli:table($command/example ! map { 'left': string(@command), 'right': string(.) })"/>
  </xsl:function>

  <xsl:function name="cli:command-help" as="xs:string">
    <xsl:param name="command" as="element(command)"/>
    <xsl:variable name="program" select="string(root($command)/cli/@program)"/>
    <xsl:sequence select="string-join((
      'Usage: ' || $program || ' ' || $command/@name || ' [flags] ' || $command/operands/@usage,
      '',
      cli:paragraph($command/summary || '.' || (if ($command/description) then ' ' || $command/description else '')),
      if ($command/@replaced-by) then ('', 'Replaced by ' || $command/@replaced-by || '; kept for the callers that use it.') else (),
      '',
      'Flags:',
      cli:flags($command),
      '',
      'Examples:',
      cli:examples($command)), '&#xA;') || '&#xA;'"/>
  </xsl:function>

  <!-- Tab completion. Each shell's script completes the visible commands, the flags each takes (the
       default command's when no command is named), a choice's values and a path's files, and the
       operands help and completions take. -->

  <xsl:function name="cli:visible-options" as="element(option)*">
    <!-- The options a command shows, in its order, then help. -->
    <xsl:param name="command" as="element(command)"/>
    <xsl:variable name="options" select="root($command)/cli/options/option"/>
    <xsl:sequence select="(for $use in $command/uses return $options[@name = $use/@option][not(xs:boolean(@hidden))], $options[@name = 'help'])"/>
  </xsl:function>

  <xsl:function name="cli:operand-words" as="xs:string*">
    <!-- The words a command's operand is one of: the commands for help, else a usage of words and bars. -->
    <xsl:param name="command" as="element(command)"/>
    <xsl:sequence select="if ($command/@action = 'help') then root($command)/cli/commands/command[not(xs:boolean(@hidden))]/@name/string()
      else if (matches($command/operands/@usage, '^[a-z]+(\|[a-z]+)+$')) then tokenize($command/operands/@usage, '\|') else ()"/>
  </xsl:function>

  <xsl:function name="cli:spellings" as="xs:string*">
    <xsl:param name="option" as="element(option)"/>
    <xsl:sequence select="($option/@short ! ('-' || .), '--' || $option/@name)"/>
  </xsl:function>

  <xsl:function name="cli:bash" as="xs:string">
    <xsl:param name="cli" as="element(cli)"/>
    <xsl:variable name="commands" select="$cli/commands/command[not(xs:boolean(@hidden))]"/>
    <xsl:variable name="default" select="$cli/commands/command[@name = $cli/@default]"/>
    <xsl:variable name="valued" select="$cli/options/option[@type != 'flag'][not(xs:boolean(@hidden))]"/>
    <xsl:sequence select="string-join((
      '# bash completion for ' || $cli/@program || ', generated from spec/cli.xml: source &lt;(' || $cli/@program || ' completions bash)',
      '_' || $cli/@program || '() {',
      '    local current=${COMP_WORDS[COMP_CWORD]} previous=${COMP_WORDS[COMP_CWORD-1]} command= flags=',
      '    (( COMP_CWORD > 1 )) &amp;&amp; command=${COMP_WORDS[1]}',
      '    COMPREPLY=()',
      '    case $previous in',
      $valued[@type = 'choice'] ! ('        ' || string-join(cli:spellings(.), '|') || ') COMPREPLY=($(compgen -W ''' || string-join(choice/@name, ' ') || ''' -- &quot;$current&quot;)); return ;;'),
      '        ' || string-join($valued[@type = 'path'] ! cli:spellings(.), '|') || ') COMPREPLY=($(compgen -f -- &quot;$current&quot;)); return ;;',
      '        ' || string-join($valued[@type = ('text', 'size')] ! cli:spellings(.), '|') || ') return ;;',
      '    esac',
      '    case $command in',
      for $command in $commands except $default
      let $words := cli:operand-words($command)
      return '        ' || $command/@name || ') ' || (if (exists($words))
        then 'COMPREPLY=($(compgen -W ''' || string-join($words, ' ') || ''' -- &quot;$current&quot;)); return ;;'
        else 'flags=''' || string-join(cli:visible-options($command) ! cli:spellings(.), ' ') || ''' ;;'),
      '        *) flags=''' || string-join(cli:visible-options($default) ! cli:spellings(.), ' ') || '''',
      '           (( COMP_CWORD == 1 )) &amp;&amp; [[ $current != -* ]] &amp;&amp; COMPREPLY=($(compgen -W ''' || string-join($commands/@name, ' ') || ''' -- &quot;$current&quot;)) ;;',
      '    esac',
      '    if [[ $current == -* ]]; then COMPREPLY+=($(compgen -W &quot;$flags&quot; -- &quot;$current&quot;)); else COMPREPLY+=($(compgen -f -- &quot;$current&quot;)); fi',
      '}',
      'complete -o filenames -F _' || $cli/@program || ' ' || $cli/@program), '&#xA;') || '&#xA;'"/>
  </xsl:function>

  <xsl:function name="cli:zsh-quote" as="xs:string">
    <!-- Text inside a zsh single-quoted option spec's brackets. -->
    <xsl:param name="text" as="xs:string"/>
    <xsl:sequence select="replace(replace(replace($text, '''', '''\\'''''), '\[', '\\['), '\]', '\\]')"/>
  </xsl:function>

  <xsl:function name="cli:zsh-option" as="xs:string">
    <xsl:param name="option" as="element(option)"/>
    <xsl:variable name="value" select="if ($option/@type = 'flag') then ''
      else ':' || $option/@value || ':' || (if ($option/@type = 'path') then '_files' else if ($option/@type = 'choice') then '(' || string-join($option/choice/@name, ' ') || ')' else ' ')"/>
    <xsl:variable name="spec" select="'[' || cli:zsh-quote($option/summary) || ']' || $value"/>
    <xsl:sequence select="if ($option/@short)
      then '''(-' || $option/@short || ' --' || $option/@name || ')''{-' || $option/@short || ',--' || $option/@name || '}''' || $spec || ''''
      else '''--' || $option/@name || $spec || ''''"/>
  </xsl:function>

  <xsl:function name="cli:zsh" as="xs:string">
    <xsl:param name="cli" as="element(cli)"/>
    <xsl:variable name="commands" select="$cli/commands/command[not(xs:boolean(@hidden))]"/>
    <xsl:variable name="default" select="$cli/commands/command[@name = $cli/@default]"/>
    <xsl:sequence select="string-join((
      '#compdef ' || $cli/@program,
      '# zsh completion for ' || $cli/@program || ', generated from spec/cli.xml: ' || $cli/@program || ' completions zsh &gt; _' || $cli/@program || ' on fpath',
      '_' || $cli/@program || '() {',
      '    local -a commands',
      '    commands=(',
      $commands ! ('        ''' || @name || ':' || replace(summary, '''', '''\\''''') || ''''),
      '    )',
      '    case $words[2] in',
      for $command in $commands except $default
      let $words := cli:operand-words($command)
      return '        ' || $command/@name || ') _arguments -s ' || string-join((cli:visible-options($command) ! cli:zsh-option(.),
        if (exists($words)) then '''1:' || (if ($command/@action = 'help') then 'command' else 'value') || ':(' || string-join($words, ' ') || ')'''
        else '''*:file:_files'''), ' ') || ' ;;',
      '        *) (( CURRENT == 2 )) &amp;&amp; _describe -t commands command commands',
      '           _arguments -s ' || string-join((cli:visible-options($default) ! cli:zsh-option(.), '''*:file:_files'''), ' ') || ' ;;',
      '    esac',
      '}',
      '_' || $cli/@program || ' &quot;$@&quot;'), '&#xA;') || '&#xA;'"/>
  </xsl:function>

  <xsl:function name="cli:fish-quote" as="xs:string">
    <xsl:param name="text" as="xs:string"/>
    <xsl:sequence select="'''' || replace(replace($text, '\\', '\\\\'), '''', '\\''') || ''''"/>
  </xsl:function>

  <xsl:function name="cli:fish-option" as="xs:string">
    <xsl:param name="option" as="element(option)"/>
    <xsl:param name="condition" as="xs:string"/>
    <xsl:param name="program" as="xs:string"/>
    <xsl:sequence select="string-join(('complete -c', $program, '-n', $condition, $option/@short ! ('-s ' || .), '-l', $option/@name,
      if ($option/@type = 'path') then '-r -F' else if ($option/@type = 'choice') then '-x -a ' || cli:fish-quote(string-join($option/choice/@name, ' '))
      else if ($option/@type = 'flag') then () else '-x',
      '-d', cli:fish-quote($option/summary)), ' ')"/>
  </xsl:function>

  <xsl:function name="cli:fish" as="xs:string">
    <xsl:param name="cli" as="element(cli)"/>
    <xsl:variable name="program" select="string($cli/@program)"/>
    <xsl:variable name="commands" select="$cli/commands/command[not(xs:boolean(@hidden))]"/>
    <xsl:variable name="default" select="$cli/commands/command[@name = $cli/@default]"/>
    <xsl:variable name="none" select="cli:fish-quote('not __fish_seen_subcommand_from ' || string-join($commands/@name, ' '))"/>
    <xsl:sequence select="string-join((
      '# fish completion for ' || $program || ', generated from spec/cli.xml: ' || $program || ' completions fish &gt; ~/.config/fish/completions/' || $program || '.fish',
      $commands ! ('complete -c ' || $program || ' -n ' || cli:fish-quote('__fish_use_subcommand') || ' -a ' || @name || ' -d ' || cli:fish-quote(summary)),
      cli:visible-options($default) ! cli:fish-option(., $none, $program),
      for $command in $commands except $default
      let $condition := cli:fish-quote('__fish_seen_subcommand_from ' || $command/@name)
      let $words := cli:operand-words($command)
      return (cli:visible-options($command) ! cli:fish-option(., $condition, $program),
        if (exists($words)) then 'complete -c ' || $program || ' -n ' || $condition || ' -x -a ' || cli:fish-quote(string-join($words, ' ')) else ())), '&#xA;') || '&#xA;'"/>
  </xsl:function>

  <xsl:template match="/cli">
    <xsl:variable name="cli" select="."/>
    <xsl:variable name="options" select="options/option"/>
    <xsl:variable name="default" select="commands/command[@name = $cli/@default]"/>
    <xsl:if test="count($options) gt 64">
      <xsl:message terminate="yes" select="'spec/cli.xml: more than 64 options do not fit cli_options.given'"/>
    </xsl:if>
    <xsl:text>/* Generated from spec/cli.xml by spec/cli.xsl. */
typedef enum {
</xsl:text>
    <xsl:for-each select="distinct-values(commands/command/@action)">
      <xsl:value-of select="'    ' || cli:constant('CLI_ACTION_', .) || ',&#xA;'"/>
    </xsl:for-each>
    <xsl:text>} cli_action;

typedef enum { CLI_FLAG, CLI_TEXT, CLI_PATH, CLI_SIZE, CLI_CHOICE } cli_value_kind;

typedef enum {
</xsl:text>
    <xsl:for-each select="$options">
      <xsl:value-of select="'    ' || cli:constant('CLI_OPTION_', @name) || ',&#xA;'"/>
    </xsl:for-each>
    <xsl:text>    CLI_OPTION_COUNT,
} cli_option_name;

/* What the command line gave: each option's value, and in given a bit per cli_option_name. */
typedef struct {
</xsl:text>
    <xsl:for-each select="$options">
      <xsl:variable name="type" select="map { 'flag': 'bool ', 'text': 'const char *', 'path': 'const char *', 'size': 'size_t ', 'choice': 'uint32_t ' }(@type)"/>
      <xsl:value-of select="'    ' || $type || cli:identifier(@name) || '; /* --' || @name || ' */&#xA;'"/>
    </xsl:for-each>
    <xsl:text>    uint64_t given;
} cli_options;

typedef struct {
    const char *name;
    uint32_t value;
} cli_choice;

</xsl:text>
    <xsl:for-each select="$options[@type = 'choice']">
      <xsl:value-of select="'static const cli_choice cli_' || cli:identifier(@name) || '_choices[] = {&#xA;'"/>
      <xsl:for-each select="choice">
        <xsl:value-of select="'    {&quot;' || @name || '&quot;, ' || @constant || '},&#xA;'"/>
      </xsl:for-each>
      <xsl:text>};
</xsl:text>
    </xsl:for-each>
    <xsl:text>
typedef struct {
    const char *name;
    char short_name;
    cli_value_kind kind;
    const cli_choice *choices;
    uint32_t choice_count;
} cli_option_spec;

static const cli_option_spec cli_option_specs[CLI_OPTION_COUNT] = {
</xsl:text>
    <xsl:for-each select="$options">
      <xsl:variable name="choices" select="if (@type = 'choice') then 'cli_' || cli:identifier(@name) || '_choices, ' || count(choice) else 'NULL, 0'"/>
      <xsl:value-of select="'    [' || cli:constant('CLI_OPTION_', @name) || '] = {&quot;' || @name || '&quot;, ' ||
        (if (@short) then '''' || @short || '''' else '0') || ', ' || cli:constant('CLI_', @type) || ', ' || $choices || '},&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};

/* A value parsed for an option: text for text and path, a size in bytes, a choice's value. */
typedef struct {
    const char *text;
    size_t size;
    uint32_t choice;
} cli_value;

static void cli_store(cli_options *options, cli_option_name name, const cli_value *value)
{
    options->given |= UINT64_C(1) &lt;&lt; name;
    switch (name) {
</xsl:text>
    <xsl:for-each select="$options">
      <xsl:variable name="source" select="map { 'flag': 'true', 'text': 'value->text', 'path': 'value->text', 'size': 'value->size', 'choice': 'value->choice' }(@type)"/>
      <xsl:value-of select="'    case ' || cli:constant('CLI_OPTION_', @name) || ': options->' || cli:identifier(@name) || ' = ' || $source || '; break;&#xA;'"/>
    </xsl:for-each>
    <xsl:text>    case CLI_OPTION_COUNT: break;
    }
}

/* The value a choice option holds (0 for any other option). */
static uint32_t cli_choice_of(const cli_options *options, cli_option_name name)
{
    switch (name) {
</xsl:text>
    <xsl:for-each select="$options[@type = 'choice']">
      <xsl:value-of select="'    case ' || cli:constant('CLI_OPTION_', @name) || ': return options->' || cli:identifier(@name) || ';&#xA;'"/>
    </xsl:for-each>
    <xsl:text>    default: return 0;
    }
}

/* An option that needs another, or one of that option's values (required_text names it). */
typedef struct {
    cli_option_name option, required;
    const char *required_text;
    uint32_t required_value;
} cli_requirement;

static const cli_requirement cli_requirements[] = {
</xsl:text>
    <xsl:for-each select="$options/requires">
      <xsl:variable name="required" select="$options[@name = current()/@option]"/>
      <xsl:value-of select="'    {' || cli:constant('CLI_OPTION_', ../@name) || ', ' || cli:constant('CLI_OPTION_', @option) || ', ' ||
        (if (@value) then '&quot;' || @value || '&quot;, ' || $required/choice[@name = current()/@value]/@constant else 'NULL, 0') || '},&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};

typedef struct {
    const char *name;
    cli_action action;
    bool hidden;
    uint32_t min_operands, max_operands; /* UINT32_MAX: unbounded */
    bool rest; /* The arguments after the first operand are the program's. */
    uint64_t options; /* A bit per cli_option_name it takes. */
    const char *help;
} cli_command_spec;

</xsl:text>
    <xsl:value-of select="'enum { CLI_DEFAULT_COMMAND = ' || count($default/preceding-sibling::command) || ' };&#xA;&#xA;'"/>
    <xsl:text>static const cli_command_spec cli_commands[] = {
</xsl:text>
    <xsl:for-each select="commands/command">
      <xsl:variable name="bits" select="(uses/@option, 'help') ! ('(UINT64_C(1) &lt;&lt; ' || cli:constant('CLI_OPTION_', .) || ')')"/>
      <xsl:value-of select="'    {&quot;' || @name || '&quot;, ' || cli:constant('CLI_ACTION_', @action) || ', ' || xs:boolean((@hidden, 'false')[1]) || ', ' ||
        operands/@min || ', ' || (if (operands/@max = 'unbounded') then 'UINT32_MAX' else operands/@max) || ', ' ||
        xs:boolean((operands/@rest, 'false')[1]) || ',&#xA;     ' || string-join($bits, ' | ') || ',&#xA;    ' ||
        cli:string(cli:command-help(.)) || '},&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};

</xsl:text>
    <xsl:variable name="help" select="string-join((
      @program || ': ' || summary,
      '',
      'Usage: ' || @program || ' [flags] ' || $default/operands/@usage,
      '       ' || @program || ' COMMAND [flags] ...',
      '',
      'Commands:',
      cli:table(commands/command[not(xs:boolean(@hidden))] ! map { 'left': string(@name), 'right': string(summary) }),
      '',
      'Flags:',
      cli:flags($default),
      '',
      cli:paragraph(description),
      '',
      'Examples:',
      cli:examples($default),
      '',
      @program || ' help COMMAND shows a command''s flags and examples.'), '&#xA;') || '&#xA;'"/>
    <xsl:value-of select="'static const char cli_help[] =&#xA;    ' || cli:string($help) || ';&#xA;'"/>
    <xsl:value-of select="'static const char cli_version[] = ' || cli:string(@program || ' ' || $printed-version || '&#xA;') || ';&#xA;'"/>
    <xsl:variable name="scripts" select="(['bash', cli:bash(.)], ['zsh', cli:zsh(.)], ['fish', cli:fish(.)])"/>
    <xsl:text>
/* What tinyscript completions SHELL prints, a line at a time (one literal would pass C's limit). */
</xsl:text>
    <xsl:for-each select="$scripts">
      <xsl:value-of select="'static const char *const cli_completion_' || ?1 || '[] = {&#xA;'
        || string-join(tokenize(?2, '&#xA;')[. != ''] ! ('    ' || cli:string(. || '&#xA;') || ',&#xA;')) || '    NULL};&#xA;'"/>
    </xsl:for-each>
    <xsl:text>
typedef struct {
    const char *shell;
    const char *const *lines;
} cli_completion;

static const cli_completion cli_completions[] = {
</xsl:text>
    <xsl:for-each select="$scripts">
      <xsl:value-of select="'    {&quot;' || ?1 || '&quot;, cli_completion_' || ?1 || '},&#xA;'"/>
    </xsl:for-each>
    <xsl:text>};
</xsl:text>
  </xsl:template>
</xsl:stylesheet>
