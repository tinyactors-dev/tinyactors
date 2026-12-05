# frozen_string_literal: true

# Tinyscript's lint (`make lint`, part of `make test`): the ast-grep rules'
# tests and this check's own cases, then a scan of the C of src/, datamodel/,
# tests/, bench/ and tools/ with the rules (sgconfig.yml). A function the
# scan finds must be in tools/lint/baseline.txt, the offenders that predate
# the rule, with at most the parameters its entry names; an entry the scan
# no longer finds must be removed, and one whose function takes fewer
# parameters lowered, so the baseline only shrinks. Entries are `file
# function count`, not lines, so that an edit elsewhere in a file leaves
# them as they are.
#
#   ruby tools/lint/check.rb [ast-grep]

require 'json'
require 'open3'

AST_GREP = ARGV.fetch(0, 'ast-grep')
Dir.chdir(File.join(__dir__, '../..'))
BASELINE = 'tools/lint/baseline.txt'

# The parameters of a function declarator's text: `name(a, b)`, `(*name)(a, b)`.
def parameter_count(declarator)
  close = declarator.rindex(')') or return 0
  depth = 0
  open = close.downto(0).find do |index|
    depth += 1 if declarator[index] == ')'
    depth -= 1 if declarator[index] == '('
    depth.zero?
  end
  parameters = []
  depth = 0
  current = +''
  declarator[(open + 1)...close].each_char do |char|
    depth += 1 if '([{'.include?(char)
    depth -= 1 if ')]}'.include?(char)
    if char == ',' && depth.zero?
      parameters << current
      current = +''
    else
      current << char
    end
  end
  parameters << current
  parameters.map(&:strip).reject { |parameter| parameter.empty? || parameter == 'void' || parameter == '...' }.size
end

# What differs between the offenders found ({ "file function" => count })
# and the baseline (the same): the messages that fail the check.
def compare(found, baseline)
  messages = []
  found.sort.each do |key, count|
    listed = baseline[key]
    if listed.nil?
      messages << "#{key}: #{count} parameters, a new offender: group them in a struct"
    elsif count > listed
      messages << "#{key}: #{count} parameters, more than the #{listed} of its entry in #{BASELINE}: group them in a struct"
    elsif count < listed
      messages << "#{BASELINE}: #{key} takes #{count} parameters now: lower its entry from #{listed} (the baseline only shrinks)"
    end
  end
  baseline.keys.sort.reject { |key| found.key?(key) }.each do |key|
    messages << "#{BASELINE}: #{key} no longer offends: remove it (the baseline only shrinks)"
  end
  messages
end

# The check's own cases: what compare must accept and refuse.
def self_test
  baseline = { 'src/a.c f' => 5, 'src/a.c g' => 4 }
  cases = {
    'unchanged' => [{ 'src/a.c f' => 5, 'src/a.c g' => 4 }, 0],
    'a new offender' => [{ 'src/a.c f' => 5, 'src/a.c g' => 4, 'tests/b.c h' => 4 }, 1],
    'count rose' => [{ 'src/a.c f' => 6, 'src/a.c g' => 4 }, 1],
    'count fell' => [{ 'src/a.c f' => 4, 'src/a.c g' => 4 }, 1],
    'fixed, entry stale' => [{ 'src/a.c f' => 5 }, 1]
  }
  failures = cases.filter_map do |name, (found, expected)|
    got = compare(found, baseline).size
    "#{name}: #{got} message(s), expected #{expected}" unless got == expected
  end
  counts = { 'f(int a, int b, int c, int d)' => 4, '(*visit)(void *object, int (*cb)(int, int), int a, int b)' => 4,
             'f(void)' => 0, 'f(const char *format, int a, int b, ...)' => 3 }
  counts.each do |text, expected|
    failures << "parameter_count(#{text}): #{parameter_count(text)}, expected #{expected}" unless parameter_count(text) == expected
  end
  abort "lint: the check's own cases fail:\n#{failures.join("\n")}" unless failures.empty?
end

# Runs ast-grep; a scan that finds errors exits with 1, which is not a failure here.
def run(*command, findings: false)
  output, errors, status = Open3.capture3(AST_GREP, *command)
  return output if status.success? || (findings && status.exitstatus == 1)

  warn output, errors
  abort "lint: #{AST_GREP} #{command.join(' ')} failed"
end

self_test
run('test', '--skip-snapshot-tests')

found = {}
places = {}
run('scan', '--json=stream', findings: true).each_line do |line|
  match = JSON.parse(line)
  text = match.fetch('text')
  key = "#{match.fetch('file')} #{text[/\A\(?\s*\*?\s*(\w+)/, 1]}"
  found[key] = [found.fetch(key, 0), parameter_count(text)].max
  places[key] ||= "#{match.fetch('file')}:#{match.dig('range', 'start', 'line') + 1}"
end

baseline = File.readlines(BASELINE, chomp: true).reject { |entry| entry.empty? || entry.start_with?('#') }.to_h do |entry|
  file, function, count = entry.split
  abort "#{BASELINE}: '#{entry}' is not `file function count`" unless count&.match?(/\A\d+\z/)
  ["#{file} #{function}", Integer(count)]
end
messages = compare(found, baseline)
messages.each do |message|
  place = places[message[/\A\S+ \w+/]]
  warn(place ? "#{place}: #{message}" : message)
end
abort "lint: #{messages.size} problem(s) with the three-parameter rule" unless messages.empty?
puts "lint: ok (#{found.size} offenders in the baseline)"
