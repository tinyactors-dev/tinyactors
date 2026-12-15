# frozen_string_literal: true

require 'fileutils'
require 'open3'
require 'pathname'
require_relative 'workspace'

module Tinyscript
  # test262 runs outside run.sh: the tests of the directories run.sh runs,
  # every Nth of them, run with run-one.sh as mise run t262 runs them. The
  # census (mise run refusals) and Checks' t262.passed count use it.
  module Test262
    # The directories run.sh runs when given none.
    DIRECTORIES = %w[annexB built-ins harness intl402 language].freeze
    # The count runs every SAMPLE-th test of the sorted list (about 1000
    # tests at the pinned commit): fast enough to run on every change, and the same
    # tests on every commit while test262/pin.txt stays.
    SAMPLE = 50

    module_function

    # The test262 checkout under the repository, fetched at the pinned commit when it is missing.
    def checkout(repository, root:, sxml:)
      directory = Pathname.new(repository).join('tinyscript/build/test262')
      system({ 'SXML' => sxml }, Pathname.new(root).join('test262/fetch.sh').to_s, directory.to_s, out: File::NULL) ||
        raise(Workspace::Failed, 'could not fetch test262')
      directory
    end

    # test262/skips.xml as rows [kind, name, reason, explanation], read with sxml (skips.xq),
    # the table run.sh and run-one.sh skip by.
    def skips(root, sxml:)
      root = Pathname.new(root)
      output, errors, status = Open3.capture3(sxml, 'xquery', "--context-item=#{root.join('test262/skips.xml')}",
                                              root.join('test262/skips.xq').to_s)
      raise "could not read test262/skips.xml: #{errors}" unless status.success?

      output.lines(chomp: true).map { |line| line.split("\t", 4) }
    end

    # The reason of the first row of skips that selects the test (its path and its frontmatter's
    # flags:, features:, includes:), as run-one.sh finds it; nil when none does.
    def skip(skips, test, front)
      lists = { 'flag' => front[:flags], 'feature' => front[:features], 'include' => front[:includes] }
      row = skips.find do |kind, name|
        kind == 'path' ? (test == name || test.start_with?("#{name}/")) : lists.fetch(kind, []).include?(name)
      end
      row&.at(2)
    end

    # The tests under the paths (globs under test/, default DIRECTORIES), sorted, every `every`-th.
    def tests(checkout, paths: DIRECTORIES, every: 1)
      list = paths.flat_map do |path|
        Dir.glob(path, base: checkout.join('test').to_s).flat_map do |match|
          full = checkout.join('test', match)
          full.directory? ? Dir.glob('**/*.js', base: full.to_s).map { |file| "#{match}/#{file}" } : [match]
        end
      end
      list = list.reject { |test| test.end_with?('_FIXTURE.js') }.sort.uniq
      every > 1 ? list.each_slice(every).map(&:first) : list
    end

    # Runs the tests with the tinyscript binary, `jobs` at a time, writing run-one.sh's lines to
    # `results`; answers the rows [path, outcome, reason, features, detail], sorted.
    def run(tests, root:, checkout:, tinyscript:, results:, jobs:)
      root = Pathname.new(root)
      scratch = Pathname.new("#{results}.scratch")
      FileUtils.rm_rf(scratch)
      environment = { 'TINYSCRIPT' => tinyscript.to_s, 'TEST262' => checkout.to_s, 'TEST262_SCRATCH' => scratch.to_s,
                      'TEST262_TIMEOUT' => '10' }
      lines = []
      Open3.popen2(environment, 'xargs', '-0', '-n', '50', '-P', jobs.to_s, 'sh', root.join('test262/run-one.sh').to_s,
                   chdir: root.to_s) do |input, out, waiter|
        writer = Thread.new do
          tests.each { |test| input.write("#{test}\0") }
          input.close
        end
        out.each_line { |line| lines << line }
        writer.join
        waiter.value
      end
      FileUtils.rm_rf(scratch)
      lines.sort!
      File.write(results, lines.join)
      lines.map { |line| line.chomp.split("\t", 5) }
    end
  end
end
