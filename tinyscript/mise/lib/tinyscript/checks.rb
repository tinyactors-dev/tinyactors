# frozen_string_literal: true

require 'fileutils'
require 'open3'
require_relative 'build'
require_relative 'workspace'
require_relative 'test262'
require_relative '../../../../mise/lib/acronym_case'

module Tinyscript
# The checks mise run land ran before a commit landed, on a clean export of
# its tree. Land is removed (d-land-retired) and nothing runs them now: the
# work item w-counts-ratchet-gate decides whether they join mise run test. Gates must pass: the acronym rule, the build's test-gates (the lint,
# the build, the specification, the grammars' totality, the IR, regexp, ESTree
# and operator tests) and spec.valid. Counted suites
# are a ratchet (d-delete-token-compiler): the CLI test, the embedding test,
# the datamodel test, the SCXML fixtures, the W3C suite, the transcripts
# and a sample of test262 (every Test262::SAMPLE-th test, run as mise run
# t262 runs it) and g-real-code's programs (mise run real-code --programs) are counted, and Land refuses a commit that makes a count worse than
# tests/counts.txt on origin, and writes the file into the commit when a
# count changes. With sanitizers, the embedding and regexp tests, the
# datamodel test, the fixtures, the W3C suite and every command-line case under ASan and UBSan: the
# build must pass and nothing may make a sanitizer report. Quick (a retry after origin moved without
# touching the change's files): the transcripts, test262 and the real-code programs are not counted again.
class Checks
  # The counts origin holds; a name ending in .failures may not rise, any
  # other may not fall.
  COUNTS = 'tinyscript/tests/counts.txt'

  # The failures of a counted run that stopped before its end.
  UNFINISHED = 1_000_000

  # The counts of `text` (COUNTS), by name.
  def self.parse_counts(text)
    text.to_s.lines.map(&:strip).reject { |line| line.empty? || line.start_with?('#') }.to_h do |line|
      name, value = line.split
      [name, Integer(value)]
    end
  end

  def self.format_counts(counts)
    header = "# The ratchet: what land counted on the last commit that changed a count.\n" \
             "# Written by land (mise/lib/tinyscript/checks.rb): a .failures count may not rise, any other may not fall.\n"
    header + counts.sort.map { |name, value| "#{name} #{value}\n" }.join
  end

  # The names whose count in `counts` is worse than in `baseline`.
  def self.worse(baseline, counts)
    counts.select do |name, value|
      before = baseline[name]
      before && (name.end_with?('.failures') ? value > before : value < before)
    end.keys
  end
    # What an export holds: Tinyscript and the projects its build reads.
    PROJECTS = %w[tinyscript tinyparse tinyactors-core tinyxml].freeze
    SANITIZERS = '-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer'

    def initialize(workspace, tree, sanitizers: false, quick: false, fast: false, out: $stdout)
      @workspace = workspace
      @quick = quick
      @fast = fast
      @tree = tree
      @sanitizers = sanitizers
      @out = out
      @directory = workspace.scratch.join("clean-#{tree[0, 12]}")
      @counts = {}
    end

    attr_reader :directory, :counts

    # Runs every check, one line each; answers whether all passed. The
    # export is removed when they did, and kept (with its logs) when not.
    def run
      FileUtils.rm_rf(@directory)
      FileUtils.mkdir_p(@directory)
      Workspace.export(@workspace.git, @tree, @directory, PROJECTS)
      return false unless core_libraries && w3c_fixtures
      passed = if @fast
                 # --fast: the C build and the suites that take seconds (the command-line cases,
                 # the embedding and datamodel tests), counted; no gates, no sanitizers. A compile
                 # alone let a broken embedding test reach main (4248095a, 2026-12-05), and a
                 # broken protocol vector (5a8385305; the protocol test takes 10 s) and a lint failure
                 # (9782fe5fb).
                 check('compile', 'all', 'embedding-test', 'scxml-test', 'datamodel-test') &&
                   check('protocol', 'protocol-test') && check('lint', 'lint') &&
                   fast_counted
               else
                 acronyms &&
                   check('gates', 'test-gates') &&
                   check('spec.valid', 'spec.valid') &&
                   counted &&
                   (@quick || !@sanitizers || sanitizer_checks)
               end
      FileUtils.rm_rf(@directory) if passed
      passed
    end

private

# The SCXML test programs link tinyactors-core's release build from the
# workspace's repository (Tinyscript.build). Built once
# when it is missing, so a link error never reads as a failure of the change.
def core_libraries
  core = @workspace.repository.join('tinyactors-core')
  return true if core.join('build/release/lib').directory?

  log = @directory.join('core.log')
  started = Time.now
  passed = File.open(log, 'w') { |file| system('mise', 'run', 'build', '--release', chdir: core.to_s, out: file, err: file) }
  report('core.release', passed, log, started)
end

# The W3C suite's fixtures, which count-w3c reads from the workspace's
# repository (Tinyscript.build). Built once when
# missing, so a container without them never counts w3c.passed as 0.
def w3c_fixtures
  test = @workspace.repository.join('tinyactors-test')
  return true if test.join('build/w3c/ecmascript').directory?

  log = @directory.join('w3c-fixtures.log')
  started = Time.now
  passed = File.open(log, 'w') { |file| system('mise', 'run', 'w3c', chdir: test.to_s, out: file, err: file) }
  report('w3c.fixtures', passed, log, started)
end

# The counted suites: each runs to its end and is counted, never refused here.
def counted
  fast_counted
  tinyscript = @directory.join('tinyscript')
  count('fixtures.passed') do |log|
    File.write(log, '')
    Build::FIXTURES.count { |fixture| run_logged(log, 'timeout', '600', './build/v/scxml-test', fixture, chdir: tinyscript, append: true) }
  end
  slow_counted
end

# The suites that take seconds, counted in --fast too.
def fast_counted
  tinyscript = @directory.join('tinyscript')
  # The command-line cases of tests/cases/ (d-cli-cases): each failing case
  # counts, known or not. A run that does not report (a timeout, an invalid
  # file) counts as UNFINISHED, worse than any count, so the ratchet refuses it.
  count('cli.failures') do |log|
    run_logged(log, { 'SXML' => Tinyscript.sxml(@workspace) }, 'timeout', '1800', 'ruby', 'mise/tasks/cases',
               '--build', 'build/v', chdir: tinyscript)
    summary = log.read[/^cases: \d+ run, \d+ passed, (\d+) known failures, (\d+) failed/]
    summary ? Regexp.last_match(1).to_i + Regexp.last_match(2).to_i : UNFINISHED
  end
  count('embedding.passed') do |log|
    run_logged(log, 'timeout', '1800', './build/v/embedding-test', chdir: tinyscript)
    log.read[/^embedding: (\d+) checks passed/, 1].to_i
  end
  count('datamodel.passed') do |log|
    run_logged(log, 'timeout', '1800', './build/v/datamodel-test', chdir: tinyscript)
    log.read[/datamodel-test: (\d+) checks passed/, 1].to_i
  end
end

# The suites that take minutes, counted only without --fast.
def slow_counted
  tinyscript = @directory.join('tinyscript')
  count('w3c.passed') do |log|
    build(log, 'count-w3c')
    log.read.scan(%r{^(\d+)/\d+ fixtures passed}).last&.first.to_i
  end
  unless @quick
    count('t262.passed') do |log|
      checkout = Test262.checkout(@workspace.repository, root: tinyscript, sxml: Tinyscript.sxml(@workspace))
      tests = Test262.tests(checkout, every: Test262::SAMPLE)
      rows = Test262.run(tests, root: tinyscript, checkout: checkout, tinyscript: tinyscript.join('build/v/tinyscript'),
                                results: log, jobs: Tinyscript.jobs)
      rows.count { |row| row[1] == 'pass' }
    end
    count('transcripts.passed') do |log|
      build(log, 'count-transcripts')
      log.read.scan(/^ok   /).size
    end
    # g-real-code's programs (zod, xstate, @xstate/store, Pi): the published
    # entries and selected tests that run on Tinyscript, without the per-file pass.
    count('real.passed') do |log|
      run_logged(log, { 'SXML' => Tinyscript.sxml(@workspace) }, 'timeout', '1800', 'ruby', 'mise/tasks/real-code',
                 '--programs', '--build', 'build/v', chdir: tinyscript)
      log.read[/^real-code: (\d+) programs run on Tinyscript$/, 1].to_i
    end
  end
  true
end

def count(name)
  log = @directory.join("#{name}.log")
  started = Time.now
  value = yield log
  @counts[name] = value
  report(name, true, log, started, value.to_s)
end

def run_logged(log, *command, chdir:, append: false)
  File.open(log, append ? 'a' : 'w') { |file| system(*command, chdir: chdir.to_s, out: file, err: file) }
end

    # The root's acronym rule (AGENTS.md, "Acronyms") over Tinyscript's
    # files in the export: none may be spelled in mixed case. Third-party
    # code (corpus/vendor, corpus/upstream, corpus/programs) is excluded by
    # the rule itself, and names we do not own are in acronyms-allow.txt.
    def acronyms
      started = Time.now
      root = @directory.to_s
      paths = Dir.glob('tinyscript/**/*', File::FNM_DOTMATCH, base: root).select { |path| File.file?(File.join(root, path)) }
      findings = AcronymCase.check(paths, root: root)
      log = @directory.join('acronyms.log')
      File.write(log, findings.map { |finding| "#{finding}\n" }.join)
      report('acronyms', findings.empty?, log, started, findings.empty? ? nil : "#{findings.size} mixed-case acronym(s)")
    end

    # Makes or runs the build's goals in the export, the output into `log`; answers whether they passed.
    def build(log, *goals, build: 'build/v', **options)
      File.open(log, 'w') do |file|
        Tinyscript.build(root: @directory.join('tinyscript'), build: build, workspace: @workspace, log: file, **options).run(*goals)
      end
      true
    rescue Build::Failed => e
      File.open(log, 'a') { |file| file.puts(e.message) }
      false
    end

    def check(name, *goals, summary: false, **options)
      log = @directory.join("#{name}.log")
      started = Time.now
      passed = build(log, *goals, **options)
      report(name, passed, log, started, summary ? log.readlines.last&.strip : nil)
    end

    def report(name, passed, log, started, detail = nil)
      seconds = (Time.now - started).round
      if passed
        @out.puts "land: #{name} ok (#{seconds} s)#{detail ? ": #{detail}" : ''}"
      else
        @out.puts "land: #{name} FAILED (#{seconds} s); the log is #{log}"
        @out.puts log.readlines.last(25).map { |line| "  #{line}" }.join
      end
      passed
    end

    # Under ASan and UBSan, the build must pass and the suites must make no
    # sanitizer report. Whether a test passes is the ratchet's to count, in
    # the plain build: a suite that fails is run to its end here, and only
    # what the sanitizers report decides (the datamodel test, the fixtures,
    # the W3C suite, the embedding and regexp tests).
    # The command-line cases run the sanitized tool (apps/AGENTS.md): a case
    # may expect a failure, so a report is found by the file the sanitizer
    # writes (log_path), not by the case's result.
    def sanitizer_checks
      environment = { 'ASAN_OPTIONS' => 'detect_leaks=0' }
      log = @directory.join('san-build.log')
      started = Time.now
      passed = with_environment(environment) do
        build(log, 'embedding-test', 'regexp-engine-test', 'scxml-test', 'datamodel-test', 'tinyscript',
              build: 'build/san', cflags: SANITIZERS.split)
      end
      return false unless report('san-build', passed, log, started)

      log = @directory.join('san-tests.log')
      started = Time.now
      tinyscript = @directory.join('tinyscript')
      w3c = @workspace.repository.join('tinyactors-test/build/w3c/ecmascript').to_s
      File.open(log, 'w') do |file|
        with_environment(environment) do
          [['./build/san/datamodel-test'], ['./build/san/scxml-test', *Build::FIXTURES],
           ['sh', 'tests/scxml-suite.sh', './build/san/scxml-test', w3c], ['./build/san/embedding-test'],
           ['./build/san/regexp-engine-test', 'tests/regexp-vectors.txt']].each do |command|
            system(*command, chdir: tinyscript.to_s, out: file, err: file)
          end
        end
      end
      errors = log.read.scan(/AddressSanitizer|runtime error/).size
      report('san-tests', errors.zero?, log, started, "#{errors} sanitizer reports") && sanitized_cases
    end

    # Every command-line case with the sanitized tool; each process that
    # makes a report writes a file under san-reports/.
    def sanitized_cases
      reports = @directory.join('san-reports')
      FileUtils.rm_rf(reports)
      FileUtils.mkdir_p(reports)
      log = @directory.join('san-cases.log')
      started = Time.now
      environment = { 'ASAN_OPTIONS' => "detect_leaks=0:log_path=#{reports.join('asan')}",
                      'UBSAN_OPTIONS' => "print_stacktrace=1:log_path=#{reports.join('ubsan')}",
                      'SXML' => Tinyscript.sxml(@workspace) }
      run_logged(log, environment, 'timeout', '3600', 'ruby', 'mise/tasks/cases', '--build', 'build/san',
                 chdir: @directory.join('tinyscript'))
      cases = log.read[/^cases: (\d+) run/, 1]
      files = reports.children
      File.open(log, 'a') { |file| files.each { |path| file.write("#{path.basename}:\n#{path.read}") } }
      detail = "#{cases || 'no'} cases, #{files.size} sanitizer reports"
      report('san-cases', cases && files.empty?, log, started, detail)
    end

    def with_environment(environment)
      saved = environment.keys.to_h { |key| [key, ENV.fetch(key, nil)] }
      environment.each { |key, value| ENV[key] = value }
      yield
    ensure
      saved.each { |key, value| ENV[key] = value }
    end
  end
end
