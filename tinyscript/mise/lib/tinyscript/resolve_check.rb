# frozen_string_literal: true

require 'fileutils'
require 'pathname'
require 'toolchain'
require_relative 'images'

module Tinyscript
  # The resolve pass's differential check (mise run resolve-check): the library built with
  # TA_RESOLVE_CHECK runs the pass on every source the scanner tokenizes and reports each
  # difference between their facts through tests/resolve-report.c, one line per difference.
  # The inputs are mise run images's (the CLI's files, every transcript, the SCXML fixtures and
  # the W3C charts) and test262, through test262/run.sh with the check's CLI.
  #
  # A difference is a finding: each category is either the scanner's, recorded below with why
  # (a scanner bug, or a fact the new lowering wants differently), or a bug of the pass, which
  # the task fails on until it is fixed.
  class ResolveCheck
    REPORT = 'tests/resolve-report.c'
    CFLAGS = '-O1 -g -DTA_RESOLVE_CHECK'

    # The scanner's categories, each with why the pass differs (docs/compiler.md, "Resolving names").
    SCANNER = {
      'class-body' => 'scanner: its class body starts at a comment before the "{"; the pass gives the "{". ' \
                      'The token compiler finds the brace from there, the new lowering wants the brace.',
      'lexical-class' => 'scanner bug: a decorated class: the scanner marks the token after the class node\'s first ' \
                         'token, which is the decorator\'s "@", so the class\'s name is not marked lexical.',
      'lexical-without-binding' => 'scanner bug: the same decorated class: the decorator\'s name is marked lexical instead.',
      'lexical-for-head' => 'scanner: marks no let or const of a for-in or for-of head; the token compiler ' \
                            'reads the keyword itself. The new lowering wants the binding\'s kind.',
      'call-not-a-reference' => 'scanner bug: a word before "(" that is no reference (a method\'s or a ' \
                                'property\'s key in an object literal or a class) counts as a call.',
      'call-shadowed' => 'scanner bug: a call of a local that shadows a module function counts as a call of the function.',
      'call-optional' => 'scanner bug: misses f?.() (the token after the name is "?.").',
      'call-tagged' => 'scanner bug: misses a tagged template f`...`.',
      'call-parenthesized' => 'scanner bug: misses (f)() (the token after the name is ")").',
      'capture-shadowed' => 'scanner bug: a nested function\'s own let, const, class or catch binding of the name, ' \
                            'or one of a block, still captures the outer binding.',
      'capture-not-a-reference' => 'scanner bug: a word that is no reference (a key, a label, a shorthand ' \
                                   'property\'s key in a pattern) captures the binding of the same name.'
    }.freeze

    def initialize(workspace, build:)
      @workspace = workspace
      @root = workspace.directory.join('tinyscript')
      @build = build
      @log = @root.join(build, 'resolve-check.log')
    end

    attr_reader :cli

    # Builds the library with the check, the report beside it, the CLI and the two drivers.
    def build
      FileUtils.mkdir_p(@root.join(@build))
      FileUtils.rm_f(@log)
      archive = "#{@build}/libtinyscript.a"
      make('library', "CFLAGS=#{CFLAGS}", archive)
      environment = Toolchain::Target.host.configure_environment
      report = @root.join(@build, 'resolve-report.o')
      run!('report', environment.fetch('CC').split + ['-O1', '-g', '-std=c11', '-DTA_RESOLVE_CHECK', '-Iinclude', '-Isrc',
                                                      "-I#{@build}", '-I../tinyparse/include', '-c', REPORT, '-o', report.to_s])
      run!('archive', environment.fetch('AR').split + ['rcs', @root.join(archive).to_s, report.to_s])
      drivers = %w[tinyscript replay scxml-test].map { |name| "#{@build}/#{name}" }
      drivers.each { |driver| FileUtils.rm_f(@root.join(driver)) }
      make('drivers', "CFLAGS=#{CFLAGS}", '-o', archive, *drivers)
      @cli, @replay, @scxml = drivers.map { |driver| @root.join(driver) }
      self
    end

    # Runs an input of mise run images, its report into `report`.
    def check(input, report)
      FileUtils.mkdir_p(report.dirname)
      FileUtils.rm_f(report)
      environment = { 'TA_RESOLVE_REPORT' => report.to_s }
      case input.kind
      when :cli then execute([@cli.to_s, 'compile', '-g', '--out', File::NULL, *input.arguments], environment)
      when :replay then execute([@replay.to_s, *input.arguments], environment)
      when :scxml then execute([@scxml.to_s, *input.arguments], environment)
      end
    end

    # Runs test262 with the check's CLI, the report into `report`.
    def test262(checkout, report, jobs:, paths: [])
      FileUtils.rm_f(report)
      environment = { 'TA_RESOLVE_REPORT' => report.to_s, 'TINYSCRIPT' => @cli.to_s, 'TEST262' => checkout.to_s }
      system(environment, @root.join('test262/run.sh').to_s, '--build', @build, '--jobs', jobs.to_s, '--', *paths,
             chdir: @root.to_s, out: [@log.to_s, 'a'], err: [@log.to_s, 'a'])
    end

    # The reports' differences, each once (a library source repeats in every compilation):
    # { category => [line] }, and the sources and references the check saw.
    def self.collect(reports)
      found = Hash.new { |hash, key| hash[key] = {} }
      sources = 0
      references = 0
      reports.each do |report|
        next unless File.file?(report)

        File.foreach(report, encoding: 'BINARY') do |line|
          category, place, scanner, pass, text = line.chomp.split("\t", 5)
          if category == 'source'
            sources += 1
            references += pass.to_i
            next
          end
          found[category][place] ||= "#{place}  scanner #{scanner}, pass #{pass}  #{text&.strip}"
        end
      end
      [found.transform_values(&:values), sources, references]
    end

    private

    def make(what, *arguments)
      variables = Tinyscript.make_variables(build: @build, workspace: @workspace)
      run!(what, ['make', '--no-print-directory', '-C', @root.to_s, "-j#{Tinyscript.jobs}", *variables, *arguments])
    end

    def run!(what, command)
      File.open(@log, 'a') { |file| file.puts("$ #{command.join(' ')}") }
      return if system(*command, chdir: @root.to_s, out: [@log.to_s, 'a'], err: [@log.to_s, 'a'])

      raise Workspace::Failed, "the #{what} build failed; see #{@log}"
    end

    def execute(command, environment)
      pid = Process.spawn(environment, *command, chdir: @root.to_s, out: File::NULL, err: File::NULL, pgroup: true)
      watchdog = Thread.new do
        sleep Images::TIMEOUT
        Process.kill('KILL', -pid)
      rescue Errno::ESRCH
        nil
      end
      Process.wait2(pid)
      watchdog.kill
    end
  end
end
