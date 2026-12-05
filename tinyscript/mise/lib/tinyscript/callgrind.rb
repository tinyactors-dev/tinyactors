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
    end

    # The Makefile's workloads: bench/<name>.js.
    def workloads
      text = @tree.join('tinyscript/Makefile').read
      text[/^BENCHMARKS :=(.*)$/, 1].to_s.split.map { |path| File.basename(path, '.js') }
    end

    # { workload => instructions }, built and counted, or read from `cache` (a TSV file) when it holds them.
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
      cache&.write(results.map { |name, instructions| "#{name}\t#{instructions}\n" }.join)
      results
    end

    private

    def read(cache) = cache.readlines(chomp: true).to_h { |line| line.split("\t").then { |name, value| [name, Integer(value)] } }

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
      _, status = Open3.capture2e(*command, chdir: @tree.join('tinyscript').to_s)
      raise Workspace::Failed, "callgrind failed on #{name}; see #{directory.join("#{name}.log")}" unless status.success?

      Integer(output.read[/^summary:\s*(\d+)/, 1] || raise(Workspace::Failed, "no summary in #{output}"))
    end
  end
end
