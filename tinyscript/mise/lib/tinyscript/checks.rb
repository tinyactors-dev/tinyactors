# frozen_string_literal: true

require 'fileutils'
require 'open3'
require_relative 'workspace'
require_relative '../../../../mise/lib/acronym_case'

module Tinyscript
  # The checks a commit passes before it lands, on a clean export of its
  # tree: the acronym rule, make test (the lint, spec.valid, the CLI and embedding tests),
  # the transcripts, spec.valid, and the W3C SCXML suite; with sanitizers,
  # the embedding and regexp tests and the W3C suite under ASan and UBSan.
  # Quick (a retry after origin moved without touching the change's files):
  # make test, spec.valid and the W3C suite only.
  class Checks
    # What an export holds: Tinyscript and the projects its Makefile reads.
    PROJECTS = %w[tinyscript tinyparse tinyactors-core tinyxml].freeze
    SANITIZERS = '-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer'

    def initialize(workspace, tree, sanitizers: false, quick: false, out: $stdout)
      @workspace = workspace
      @quick = quick
      @tree = tree
      @sanitizers = sanitizers
      @out = out
      @directory = workspace.scratch.join("clean-#{tree[0, 12]}")
    end

    attr_reader :directory

    # Runs every check, one line each; answers whether all passed. The
    # export is removed when they did, and kept (with its logs) when not.
    def run
      FileUtils.rm_rf(@directory)
      FileUtils.mkdir_p(@directory)
      Workspace.export(@workspace.git, @tree, @directory, PROJECTS)
      passed = acronyms &&
               check('test', 'test') &&
               (@quick || check('transcripts', 'transcripts')) &&
               check('spec.valid', 'build/v/spec.valid') &&
               check('w3c', 'scxml-test', summary: true) &&
               (@quick || !@sanitizers || sanitizer_checks)
      FileUtils.rm_rf(@directory) if passed
      passed
    end

    private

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

    def make(log, *targets, build: 'build/v', flags: [])
      variables = Tinyscript.make_variables(build: build, workspace: @workspace) + flags
      command = ['make', '--no-print-directory', '-C', @directory.join('tinyscript').to_s, "-j#{Tinyscript.jobs}", *variables, *targets]
      File.open(log, 'w') { |file| system(*command, out: file, err: file) }
    end

    def check(name, *targets, summary: false, **options)
      log = @directory.join("#{name}.log")
      started = Time.now
      passed = make(log, *targets, **options)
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

    def sanitizer_checks
      environment = { 'ASAN_OPTIONS' => 'detect_leaks=0' }
      flags = ["CFLAGS=#{SANITIZERS}"]
      log = @directory.join('san-w3c.log')
      started = Time.now
      passed = with_environment(environment) do
        make(log, 'build/san/embedding-test', 'build/san/regexp-engine-test', 'scxml-test', build: 'build/san', flags: flags)
      end
      return false unless report('san-w3c', passed, log, started, log.readlines.last&.strip)

      log = @directory.join('san-tests.log')
      started = Time.now
      tinyscript = @directory.join('tinyscript')
      passed = File.open(log, 'w') do |file|
        with_environment(environment) do
          system('./build/san/embedding-test', chdir: tinyscript.to_s, out: file, err: file) &&
            system('./build/san/regexp-engine-test', 'tests/regexp-vectors.txt', chdir: tinyscript.to_s, out: file, err: file)
        end
      end
      errors = [@directory.join('san-w3c.log'), log].sum { |file| file.read.scan(/AddressSanitizer|runtime error/).size }
      report('san-tests', passed && errors.zero?, log, started, "#{errors} sanitizer reports")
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
