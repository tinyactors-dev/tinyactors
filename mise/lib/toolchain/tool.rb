# frozen_string_literal: true

require 'open3'

module Toolchain
  # A program the build runs whose behaviour differs between hosts when it
  # is not pinned: a compiler, a linker, LLVM's binutils, tar. Each one is
  # pinned in the root mise.toml and found through `mise which`, so every
  # host runs the same version, and a missing one fails with the fix
  # instead of falling back to whatever is on PATH.
  #
  #   Toolchain::Tool[:llvm_nm].run('-g', object)   # => stdout, or raises Failed
  #
  # A program that behaves the same everywhere (git, mise, gh, docker, sh)
  # is run directly; `mise run check-portability` rejects a script that
  # names one of the others (mise/ast-grep/rules/unpinned-tool.yml).
  class Tool
    Missing = Class.new(Error)
    Failed = Class.new(Error)

    # name => [program, the mise.toml entry that provides it, and the only
    # host OS it is pinned for when there is one]
    PINNED = {
      zig: %w[zig zig],
      go: %w[go go],
      clang: %w[clang clang],
      llvm_ar: %w[llvm-ar conda:llvm-tools],
      llvm_dwarfdump: %w[llvm-dwarfdump conda:llvm-tools],
      llvm_nm: %w[llvm-nm conda:llvm-tools],
      llvm_objcopy: %w[llvm-objcopy conda:llvm-tools],
      llvm_objdump: %w[llvm-objdump conda:llvm-tools],
      llvm_otool: %w[llvm-otool conda:llvm-tools],
      llvm_ranlib: %w[llvm-ranlib conda:llvm-tools],
      llvm_readobj: %w[llvm-readobj conda:llvm-tools],
      tar: %w[tar conda:tar],
      gzip: %w[gzip conda:gzip],
      xz: %w[xz conda:xz],
      patch: %w[patch conda:patch],
      node: %w[node node],
      ast_grep: %w[ast-grep ast-grep],
      sxml: %w[sxml github:tinyactors-dev/sxml],
      # callgrind counts the scaling gate's instructions (tinyactors-core's
      # `mise run scale`); valgrind has no build for macOS on arm64.
      valgrind: ['valgrind', 'conda:valgrind', :linux]
    }.freeze

    # The argument that prints a tool's version; `--version` unless listed.
    VERSION_ARGUMENT = { zig: 'version', go: 'version' }.freeze

    def self.[](name)
      @tools ||= {}
      @tools[name] ||= begin
        program, package, os = PINNED.fetch(name) do
          raise Error, "#{name} is not a pinned tool: add it to Toolchain::Tool::PINNED and to the root mise.toml"
        end
        new(name, program, package, os)
      end
    end

    # The tools pinned for this host.
    def self.each(&) = PINNED.each_key.map { |name| self[name] }.select(&:here?).each(&)

    attr_reader :program, :package

    def initialize(name, program, package, os = nil)
      @name = name
      @program = program
      @package = package
      @os = os
    end

    # Whether the tool is pinned for this host's OS.
    def here? = @os.nil? || @os == Host.current.os

    # The absolute path of the pinned program.
    def path
      @path ||= begin
        raise Missing, "#{@program} is pinned for #{@os} only, not for this #{Host.current.os} host" unless here?

        # stdout alone: mise writes its warnings to stderr
        out, _warnings, status = Open3.capture3('mise', 'which', @program, chdir: ROOT.to_s)
        raise Missing, "#{@program} is not installed: pin #{@package} in the root mise.toml and run `mise install`" unless status.success?

        out.strip
      end
    end

    # The command line that runs the tool with `arguments`, for a caller
    # that hands a command to something else (Cache.compile).
    def command(*arguments) = [path, *arguments.map(&:to_s)]

    # Runs the tool; answers its stdout, and raises Failed, with the
    # command and its output, when it fails.
    def run(*arguments, chdir: nil, stdin: nil, env: {}, binary: false)
      out, err, status = capture(*arguments, chdir: chdir, stdin: stdin, env: env, binary: binary)
      raise Failed, "#{command(*arguments).join(' ')} failed:\n#{out}#{err}" unless status.success?

      out
    end

    # Runs the tool; answers [stdout, stderr, status] whatever happens.
    def capture(*arguments, chdir: nil, stdin: nil, env: {}, binary: false)
      options = { stdin_data: stdin, binmode: binary }
      options[:chdir] = chdir.to_s if chdir
      Open3.capture3(env, *command(*arguments), **options)
    end

    # The line of the tool's version output that names its version, for
    # cache keys and manifests (LLVM's tools print it on the third).
    def identity
      @identity ||= begin
        lines = run(VERSION_ARGUMENT.fetch(@name, '--version')).lines.map(&:strip)
        lines.find { |line| line.match?(/\d+\.\d+/) } || lines.first.to_s
      end
    end

    # The major version, e.g. 22 for clang 22.1.8.
    def major_version = identity[/(\d+)\.\d+/, 1].to_i

    # The mise.toml that pins the tool, as mise reports it.
    def pinned_in
      out, _warnings, status = Open3.capture3('mise', 'tool', '--config-source', @package, chdir: ROOT.to_s)
      status.success? ? out.strip : nil
    end

    def to_s = @program
  end
end
