# frozen_string_literal: true

require 'fileutils'
require 'pathname'
require 'set'
require 'toolchain'
require_relative 'workspace'

module Tinyscript
  # The images two compilers make of the same inputs (mise run images): a
  # tree's compiler (a commit's clean export, or the workspace) builds into
  # `build`, and compiles every input of the workspace into `out`:
  #
  # - tests/*.js, tests/*.ts, bench/*.js and every directory under tests/
  #   with an index.js or index.ts, with the CLI (`compile -g`);
  # - every transcript (tests/transcripts/, its failing/, corpus/transcripts/
  #   and corpus/shims/), compiled to replay data once by the workspace's
  #   compile.xq, with the tree's replay driver;
  # - the SCXML fixtures (tests/scxml-*.scxml) and every chart of the W3C
  #   suite's index, with the tree's scxml-test driver, through the tree's
  #   datamodel.
  #
  # The two drivers are the tree's, compiled with their calls of
  # ta_tinyscript_compile and ta_tinyscript_compile_with renamed to the
  # workspace's tests/image-dump.c, which writes each image or refusal
  # (`<input>.<n>.wasm`, `<input>.<n>.refused`), so the library itself is
  # built as the tree builds it. Code compiled at run time (new Function)
  # is not compared: it is compiled inside the library.
  class Images
    # Seconds one driver run may take before it is stopped (the image is written before it runs).
    TIMEOUT = 120
    DUMP = 'tests/image-dump.c'
    RENAMES = '-Dta_tinyscript_compile=ta_image_dump_compile -Dta_tinyscript_compile_with=ta_image_dump_compile_with'

    # An input: its name, how it compiles, the driver's arguments and, for a transcript, its XML.
    Input = Struct.new(:key, :kind, :arguments, :source, keyword_init: true)

    def initialize(tree, build:, workspace:, out:)
      @tree = Pathname.new(tree).join('tinyscript')
      @build = build
      @workspace = workspace
      @out = Pathname.new(out)
      @log = @tree.join(@build, 'images.log')
    end

    # The workspace's inputs: [Input], each named by its path under tinyscript/;
    # a transcript's replay data goes to `data`.
    def self.inputs(workspace, data:)
      root = workspace.directory.join('tinyscript')
      relative = ->(path) { Pathname.new(path).relative_path_from(root).to_s }
      files = Dir[root.join('tests/*.{js,ts}').to_s] + Dir[root.join('bench/*.js').to_s]
      directories = Dir[root.join('tests/*/').to_s].select { |path| File.file?("#{path}index.js") || File.file?("#{path}index.ts") }
      cli = (files + directories.map { |path| path.chomp('/') }).sort.map do |path|
        Input.new(key: relative.call(path), kind: :cli, arguments: [path])
      end
      transcripts = %w[tests/transcripts/*.xml tests/transcripts/failing/*.xml corpus/transcripts/*.xml corpus/shims/*.xml]
                    .flat_map { |pattern| Dir[root.join(pattern).to_s].sort }
                    .map do |path|
                      key = relative.call(path).delete_suffix('.xml')
                      Input.new(key: key, kind: :replay, arguments: [data.join("#{key.tr('/', '-')}.cbor").to_s], source: path)
                    end
      fixtures = Dir[root.join('tests/scxml-*.scxml').to_s].sort.map do |path|
        Input.new(key: relative.call(path), kind: :scxml, arguments: [path])
      end
      suite = workspace.repository.join('tinyactors-test/build/w3c/ecmascript')
      index = suite.join('index.txt')
      raise Workspace::Failed, "no W3C suite at #{suite} (build it in the shared checkout's tinyactors-test)" unless index.file?

      charts = index.readlines(chomp: true).map(&:split).reject(&:empty?).map do |id, _requirement, entry, resources|
        arguments = resources == '-' ? [suite.join(entry).to_s] : ['--fixture', suite.join(entry).to_s, suite.join(resources).to_s]
        Input.new(key: "w3c/#{id}", kind: :scxml, arguments: arguments)
      end
      cli + transcripts + fixtures + charts
    end

    # The differences between two output directories, one line each: an
    # image or refusal only one has, or one whose bytes differ (with both
    # sizes and the first byte that differs). Answers [lines, files compared].
    def self.compare(reference, mine, names: %w[REF workspace])
      files = ->(directory) { Dir.glob('**/*.{wasm,refused}', base: directory.to_s).to_set }
      before = files.call(reference)
      after = files.call(mine)
      lines = (before | after).sort.filter_map do |file|
        next "only in #{names[1]}: #{file}" unless before.include?(file)
        next "only in #{names[0]}: #{file}" unless after.include?(file)

        old = reference.join(file).binread
        new = mine.join(file).binread
        next if old == new

        shorter = [old.bytesize, new.bytesize].min
        offset = (0...shorter).find { |index| old.getbyte(index) != new.getbyte(index) } || shorter
        "differs: #{file} (#{old.bytesize} and #{new.bytesize} bytes, first at byte #{offset})"
      end
      [lines, (before | after).size]
    end

    # The CLI and the two drivers, once built.
    attr_reader :cli, :replay, :scxml

    # Builds the library, the CLI and the two drivers.
    def build
      FileUtils.mkdir_p(@tree.join(@build))
      library = "#{@build}/library"
      harness = "#{@build}/harness"
      make('library', "#{library}/libtinyscript.a", "#{library}/tinyscript", build: library)
      FileUtils.mkdir_p(@tree.join(harness))
      environment = Toolchain::Target.host.configure_environment
      dump = @tree.join(harness, 'image-dump.o')
      run!('image dump', environment.fetch('CC').split + ['-O2', '-std=c11', "-I#{@tree.join('include')}", '-c',
                                                          @workspace.directory.join('tinyscript', DUMP).to_s, '-o', dump.to_s])
      archive = @tree.join(harness, 'libtinyscript.a')
      FileUtils.cp(@tree.join(library, 'libtinyscript.a'), archive)
      run!('archive', environment.fetch('AR').split + ['rcs', archive.to_s, dump.to_s])
      %w[replay scxml-test].each { |driver| FileUtils.rm_f(@tree.join(harness, driver)) }
      # -o: the harness's library is the copy with the dump, never made again from sources with the renames.
      make('drivers', '-o', "#{harness}/libtinyscript.a", "CFLAGS=-O2 -g #{RENAMES}", "#{harness}/replay", "#{harness}/scxml-test",
           build: harness)
      @cli = @tree.join(library, 'tinyscript')
      @replay = @tree.join(harness, 'replay')
      @scxml = @tree.join(harness, 'scxml-test')
      self
    end

    # Compiles `input` into the output directory.
    def compile(input)
      target = @out.join(input.key)
      FileUtils.mkdir_p(target.dirname)
      case input.kind
      when :cli
        image = "#{target}.0.wasm"
        output = execute([@cli.to_s, 'compile', '-g', '--out', image, *input.arguments])
        File.write("#{target}.0.refused", output) unless File.file?(image)
      when :replay
        execute([@replay.to_s, *input.arguments], { 'TA_IMAGE_DUMP' => target.to_s, 'TA_IMAGE_DUMP_ONLY' => '1' })
      when :scxml
        execute([@scxml.to_s, *input.arguments], { 'TA_IMAGE_DUMP' => target.to_s })
      end
    end

    private

    def make(what, *targets, build:)
      variables = Tinyscript.make_variables(build: build, workspace: @workspace)
      command = ['make', '--no-print-directory', '-C', @tree.to_s, "-j#{Tinyscript.jobs}", *variables, *targets]
      run!(what, command)
    end

    def run!(what, command)
      File.open(@log, 'a') { |file| file.puts("$ #{command.join(' ')}") }
      return if system(*command, out: [@log.to_s, 'a'], err: [@log.to_s, 'a'])

      raise Workspace::Failed, "the #{what} build of #{@tree} failed; see #{@log}"
    end

    # Runs `command` from the tree, stopped after TIMEOUT seconds: its output.
    def execute(command, environment = {}) = run(command, environment).first

    public

    # Runs `command` from the tree, its input empty, stopped after `timeout` seconds: [output, status].
    def run(command, environment = {}, timeout: TIMEOUT)
      reader, writer = IO.pipe
      pid = Process.spawn(environment, *command, chdir: @tree.to_s, out: writer, err: writer, in: File::NULL, pgroup: true)
      writer.close
      reading = Thread.new { reader.read }
      watchdog = Thread.new do
        sleep timeout
        Process.kill('KILL', -pid)
      rescue Errno::ESRCH
        nil
      end
      _, status = Process.wait2(pid)
      watchdog.kill
      output = reading.value
      reader.close
      [output, status]
    end
  end
end
