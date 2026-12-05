# frozen_string_literal: true

# Tinyscript's lint (`make lint`, part of `make test`): the ast-grep rules'
# tests, then a scan of src/ with the rules (sgconfig.yml). A function the
# scan finds must be in tools/lint/baseline.txt, the offenders that predate
# the rule; an entry the scan no longer finds must be removed from it, so
# the baseline only shrinks. Entries are `file function`, not lines, so
# that an edit elsewhere in a file leaves them as they are.
#
#   ruby tools/lint/check.rb [ast-grep]

require 'json'
require 'open3'
require 'set'

AST_GREP = ARGV.fetch(0, 'ast-grep')
Dir.chdir(File.join(__dir__, '../..'))
BASELINE = 'tools/lint/baseline.txt'

# Runs ast-grep; a scan that finds errors exits with 1, which is not a failure here.
def run(*command, findings: false)
  output, errors, status = Open3.capture3(AST_GREP, *command)
  return output if status.success? || (findings && status.exitstatus == 1)

  warn output, errors
  abort "lint: #{AST_GREP} #{command.join(' ')} failed"
end

run('test', '--skip-snapshot-tests')

found = {}
run('scan', '--json=stream', findings: true).each_line do |line|
  match = JSON.parse(line)
  name = match.fetch('text')[/\A\(?\s*\*?\s*(\w+)/, 1]
  found["#{match.fetch('file')} #{name}"] ||= "#{match.fetch('file')}:#{match.dig('range', 'start', 'line') + 1}: #{name}: #{match.fetch('message')}, or, for a function that predates the rule, #{BASELINE}"
end

baseline = File.readlines(BASELINE, chomp: true).reject { |entry| entry.empty? || entry.start_with?('#') }.to_set
added = found.keys.reject { |entry| baseline.include?(entry) }
gone = baseline.reject { |entry| found.key?(entry) }

added.sort.each { |entry| warn found.fetch(entry) }
gone.sort.each { |entry| warn "#{BASELINE}: #{entry} no longer offends: remove it (the baseline only shrinks)" }
abort "lint: #{added.size} new offender(s), #{gone.size} stale baseline entr(ies)" unless added.empty? && gone.empty?
puts "lint: ok (#{found.size} offenders in the baseline)"
