# frozen_string_literal: true

require 'fileutils'
require 'open3'
require 'pathname'
require_relative 'workspace'

module Tinyscript
  # Instructions per workload, counted by Callgrind on Tinyscript alone (the
  # workloads of `make callgrind`, the Makefile's BENCHMARKS), for a
  # commit's clean export, cached by its hash, and for a workspace.
  class Callgrind
    # The threshold above which a change is recorded with its cause (d-executor-cost).
    THRESHOLD = 0.1

    def initialize(tree, build:, workspace:, out: $stdout)
      @tree = Pathname.new(tree)
      @build = build
      @workspace = workspace
      @out = out
      @skipped = {}
    end

    # { workload => why } for the workloads that did not run (one that does not compile, or fails):
    # counts gives them nil, and they are not counted.
    attr_reader :skipped

    # The Makefile's workloads: bench/<name>.js.
    def workloads
      text = @tree.join('tinyscript/Makefile').read
      text[/^BENCHMARKS :=(.*)$/, 1].to_s.split.map { |path| File.basename(path, '.js') }
    end

    # { workload => instructions, or nil for one skipped }, built and counted, or read from `cache` (a
    # TSV file, "-" and the reason for one skipped) when it holds them.
    def counts(cache: nil)
      return read(cache) if cache&.file?

      engines = build
      results = {}
      queue = Queue.new
      workloads.each { |name| queue << name }
      Array.new(Tinyscript.jobs) do
        Thread.new do
          while (name = begin
            queue.pop(true)
          rescue ThreadError
            nil
          end)
            results[name] = count(engines, name)
          end
        end
      end.each(&:join)
      results = results.sort.to_h
      cache&.write(results.map { |name, instructions| "#{[name, instructions || '-', @skipped[name]].compact.join("\t")}\n" }.join)
      results
    end

    private

    def read(cache)
      cache.readlines(chomp: true).to_h do |line|
        name, value, reason = line.split("\t", 3)
        next [name, Integer(value)] unless value == '-'

        @skipped[name] = reason.to_s
        [name, nil]
      end
    end

    def build
      directory = @tree.join('tinyscript')
      log = directory.join(@build, 'callgrind-build.log')
      FileUtils.mkdir_p(log.dirname)
      command = ['make', '--no-print-directory', '-C', directory.to_s, "-j#{Tinyscript.jobs}",
                 *Tinyscript.make_variables(build: @build, workspace: @workspace), "#{@build}/benchmark/engines"]
      raise Workspace::Failed, "the build of #{directory} failed; see #{log}" unless system(*command, out: log.to_s, err: log.to_s)

      directory.join(@build, 'benchmark/engines')
    end

    def count(engines, name)
      directory = engines.dirname.join('callgrind-compare')
      FileUtils.mkdir_p(directory)
      output = directory.join("#{name}.callgrind")
      command = [ENV.fetch('VALGRIND', 'valgrind'), '--tool=callgrind', '--collect-atstart=no', '--toggle-collect=run_tinyscript',
                 "--callgrind-out-file=#{output}", "--log-file=#{directory.join("#{name}.log")}",
                 engines.to_s, "bench/#{name}.js", 'tinyscript']
      text, status = Open3.capture2e(*command, chdir: @tree.join('tinyscript').to_s)
      # A workload that does not compile (or fails) on this side is skipped, with the engine's last line.
      return skip(name, text.lines.map(&:strip).reject(&:empty?).last || "exit #{status.exitstatus}, see #{directory.join("#{name}.log")}") unless status.success?

      summary = output.file? && output.read[/^summary:\s*(\d+)/, 1]
      summary ? Integer(summary) : skip(name, "no summary in #{output}")
    end

    def skip(name, why)
      @skipped[name] = why.tr("\t\n", '  ')
      nil
    end
  end
end
