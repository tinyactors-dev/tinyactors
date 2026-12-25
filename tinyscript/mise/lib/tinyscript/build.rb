# frozen_string_literal: true

require 'etc'
require 'fileutils'
require 'open3'
require 'pathname'
require 'shellwords'
require 'toolchain'
require 'toolchain/wasmtime'
require 'platform_files'

module Tinyscript
  # Tinyscript's build: the library, the tool, the test programs, the
  # specification's checks and outputs, the benchmark harnesses and the
  # WebAssembly runtimes, in `build` under a tree's tinyscript/ (`root`),
  # with the pinned toolchain: Toolchain::Target.host for what runs here,
  # Target.release('wasm32-freestanding') for the runtimes.
  #
  # A goal (`run('test')`, `run('tinyscript')`) names what to make or run
  # (GOALS). A file is made again when it is missing, an input is newer, or
  # the command that makes it changed (its key under `build`/.keys/); an
  # object's inputs are its source and the headers its .d file lists. Commands
  # run in `root` with paths relative to it, so outputs and their debug
  # information do not name the machine.
  class Build
    class Failed < StandardError; end

    WARN = %w[-std=c11 -Wall -Wextra -Werror -Wconversion -Wshadow -Wpedantic].freeze
    FREESTANDING = %w[-ffreestanding -fno-builtin].freeze
    CFLAGS = %w[-O2 -g].freeze
    # The benchmark's programs, in the order of bench/workloads.xml (mise run bench:report checks it).
    BENCHMARKS = %w[scalar checksum calls reconnect deadline collector fragments deduplicate offsets recent backlog
                    policy callbacks closures reduction requests telemetry dispatch].map { |name| "bench/#{name}.js" }.freeze
    # The SCXML fixtures scxml-test runs, and land counts.
    FIXTURES = %w[environment foreach payload script session-var dom].map { |name| "tests/scxml-#{name}.scxml" }.freeze
    # The scenarios a session's storage must pass (p1-state): hibernation, migration and snapshots.
    SCENARIOS = %w[hibernate migrate snapshot].freeze
    # The library without the compiler (docs/compiler.md, "Running ahead-of-time code without the
    # compiler"): these objects, lower-tree*'s and the parsers stay out, and
    # tools/wasm-runtime/no-compiler.c refuses eval, new Function and evaluateScript.
    COMPILE_NAMES = %w[binding code commonjs compiler discovery emit emit-bc estree hints imports ir ir-opt
                       ir-check ir-wasm literal place protocol resolve shadow source].freeze
    # The host protocol's and the API's tables, written from their specifications and checked in:
    # protocol-generate and api-generate write them, spec fails when one is stale.
    PROTOCOL_GENERATED = { 'engine' => 'src/host-protocol.inc', 'states' => 'protocol/host-protocol-states.inc',
                           'js' => 'protocol/generated.mjs' }.freeze
    API_GENERATED = { 'json' => 'api/api.json', 'js' => 'api/api.mjs' }.freeze
    QUICKJS_UNITS = %w[quickjs dtoa libregexp libunicode].freeze
    WASM_COMMON = %w[-std=c11 -ffreestanding -fno-builtin -mbulk-memory -fvisibility=hidden].freeze
    WASM_FLAGS = ['-O2', *WASM_COMMON].freeze
    WASM_LINK = %w[-Wl,--no-entry -Wl,--export-table -Wl,--export=exception -Wl,--gc-sections -Wl,--strip-debug
                   -Wl,-z,stack-size=1048576].freeze
    RUNTIMES = %w[tinyscript-runtime.wasm tinyscript-runtime-core.wasm].freeze
    CORE_LIBRARIES = %w[system core compile image trace base].map { |name| "-ltinyactors_#{name}" }.freeze
    CONFORM_LIBRARIES = %w[host runtime datamodel_ecmascript quickjs basic_http system core compile image trace otlp
                           base].map { |name| "-ltinyactors_#{name}" }.freeze

    # What `run` takes: a goal's name and the method that reaches it.
    GOALS = {
      'all' => :all, 'library' => :library, 'runtime-library' => :runtime_library, 'tinyscript' => :tool,
      'spec' => :spec, 'spec.valid' => :spec_valid, 'lint' => :lint, 'grammar-totality' => :grammar_totality,
      'protocol-test' => :protocol_test, 'protocol-generate' => :protocol_generate, 'api-generate' => :api_generate,
      'cli-docs' => :cli_docs, 'test' => :test, 'test-gates' => :test_gates, 'aot-server-test' => :aot_server_test,
      'embedding-test' => :embedding_test, 'intl-host-test' => :intl_host_test,
      'regexp-engine-test' => :regexp_engine_test, 'ir-test' => :ir_test, 'estree-test' => :estree_test,
      'datamodel-library' => :datamodel_library, 'datamodel-test' => :datamodel_test, 'scxml-test' => :scxml_test,
      'scxml-conform' => :scxml_conform, 'scxml' => :scxml, 'scxml-survey' => :scxml_survey,
      'count-w3c' => :count_w3c, 'replay' => :replay, 'replay-quickjs' => :replay_quickjs,
      'transcripts' => :transcripts, 'count-transcripts' => :count_transcripts, 'engines' => :engines,
      'profiles' => :profiles, 'bench' => :bench, 'callgrind' => :callgrind, 'upstream-engines' => :upstream_engines,
      'callgrind-upstream' => :callgrind_upstream, 'runtimes' => :runtimes, 'suites-runtime' => :suites_runtime
    }.freeze

    attr_reader :root, :out

    # root: a tree's tinyscript/; build: the build directory, relative to it; cflags: the
    # optimization and instrumentation flags (default -O2 -g, or $CFLAGS); runtimes: 'embedded'
    # to build the two WebAssembly runtimes into the tool, or 'none'; version: what --version
    # prints (default: the specification's, with -dev); core_lib and w3c: tinyactors-core's
    # release libraries and the W3C suite's fixtures (default: beside the tree).
    def initialize(root: ROOT, build: 'build', cflags: nil, sxml: 'sxml', runtimes: 'embedded', version: '',
                   core_lib: nil, w3c: nil, w3c_cases: [], library: nil, log: $stdout, jobs: Tinyscript.jobs)
      @root = Pathname.new(root).expand_path
      @build = build.to_s.chomp('/')
      @out = @root.join(@build)
      @cflags = cflags || ENV['CFLAGS']&.shellsplit || CFLAGS
      @sxml = sxml
      @runtimes = runtimes
      @version = version.to_s
      @core = '../tinyactors-core'
      @core_lib = core_lib ? Pathname.new(core_lib).expand_path.to_s : "#{@core}/build/release/lib"
      @w3c = w3c ? Pathname.new(w3c).expand_path.to_s : '../tinyactors-test/build/w3c/ecmascript'
      @w3c_cases = w3c_cases
      @prebuilt_library = library
      @log = log
      @jobs = jobs
      @host = Toolchain::Target.host
      @done = {}
    end

    # Makes or runs each goal, in order; raises Failed with the failing command's output.
    def run(*goals)
      goals.flatten.each do |goal|
        method = GOALS.fetch(goal) { raise Failed, "no goal #{goal}; the goals are #{GOALS.keys.join(', ')}" }
        send(method)
      end
      self
    end

    # A file under the build directory, relative to root.
    def path(name) = "#{@build}/#{name}"

    # The benchmark harness, for callgrind:compare and bench:report.
    def engines_path = path('benchmark/engines')

    private

    JAVASCRIPT_GRAMMAR = '../tinyparse/grammars/std/javascript/grammar.scm'
    # What generate-parser reads for TypeScript: tinyparse's std.javascript and std.typescript, then
    # Tinyscript's extension (grammar/typescript.scm says why it is not upstream).
    TYPESCRIPT_GRAMMARS = [JAVASCRIPT_GRAMMAR, '../tinyparse/grammars/std/typescript/grammar.scm',
                           'grammar/typescript.scm'].freeze
    GRAMMARS = { 'javascript' => [JAVASCRIPT_GRAMMAR], 'typescript' => TYPESCRIPT_GRAMMARS }.freeze
    QUICKJS = '../tinyactors-core/third_party/quickjs-ng'

    # --- the specification ------------------------------------------------

    def spec_valid
      once(:spec_valid) do
        inputs = %w[spec/tinyscript.xml spec/tiers.xml spec/mdn-surface.xml spec/tinyscript.xsd spec/validate.xq PLAN.md
                    include/tinyscript.h] + sources('{src/*.[ch],tools/*.c,apps/cli/*.[ch],datamodel/*.[ch]}')
        stamp(path('spec.valid'), inputs) do
          sh!(@sxml, 'validate', '--schema=spec/tinyscript.xsd', 'spec/tinyscript.xml')
          sh!(@sxml, 'xquery', '--context-item=spec/tinyscript.xml', 'spec/validate.xq')
        end
      end
    end

    # The specification's checks and outputs.
    def spec
      once(:spec) do
        spec_valid
        generated
        transform(path('reference.md'), 'spec/reference.xsl', 'spec/tinyscript.xml', inputs: %w[spec/api.xml])
        host_protocol_vectors('host-protocol', 'spec/host-protocol.xml')
        fresh_tables('host-protocol-fresh', 'spec/host-protocol.xml', 'spec/host-protocol-generate.xq', PROTOCOL_GENERATED,
                     'protocol-generate')
        cli_valid
        cli_docs_fresh
        api_lint
        fresh_tables('api-fresh', 'spec/api.xml', 'spec/api-generate.xq', API_GENERATED, 'api-generate', valid: api_valid)
      end
    end

    def host_protocol_vectors(name, source)
      stamp(path("#{name}.valid"), [source, 'spec/host-protocol.xsd', 'spec/xhtml.xsd']) do
        sh!(@sxml, 'validate', '--schema=spec/host-protocol.xsd', source)
      end
      capture_into(path("#{name}-vectors.json"), [source, 'spec/host-protocol-vectors.xq'],
                   @sxml, 'xquery', '--method=json', "--context-item=#{source}", 'spec/host-protocol-vectors.xq')
    end

    # Writes the checked-in tables `targets` (target => file) from `source` with `query`.
    def write_tables(source, query, targets)
      targets.each do |target, output|
        sh!(@sxml, 'xquery', "--context-item=#{source}", "--param=target=#{target}", query, "--output=#{output}", '--force')
      end
    end

    # Fails when a checked-in table differs from what `query` gives; `task` writes them.
    def fresh_tables(name, source, query, targets, task, valid: nil)
      stamp(path(name), [source, query, 'spec/host-protocol.xml', *targets.values, *valid]) do
        targets.each do |target, output|
          sh!(@sxml, 'xquery', "--context-item=#{source}", "--param=target=#{target}", query, "--output=#{path("#{name}.tmp")}", '--force')
          raise Failed, "#{output} is stale: run mise run #{task}" unless file(path("#{name}.tmp")).binread == file(output).binread
        end
      end
    end

    def protocol_generate
      host_protocol_vectors('host-protocol', 'spec/host-protocol.xml')
      write_tables('spec/host-protocol.xml', 'spec/host-protocol-generate.xq', PROTOCOL_GENERATED)
    end

    # The embedding API's contract (spec/api.xml): valid; the same as the headers as clang reads them
    # (tools/api-describe.rb) and as the protocol's state table (spec/api-lint.xq); its binding
    # tables fresh (api-generate writes them); its scenarios as C tables for the embedding suite.
    def api_valid
      stamp(path('api.valid'), %w[spec/api.xml spec/api.xsd spec/xhtml.xsd]) do
        sh!(@sxml, 'validate', '--schema=spec/api.xsd', 'spec/api.xml')
      end
    end

    def api_lint
      api_valid
      capture_into(path('tinyscript.api.json'), %w[include/tinyscript.h tools/api-describe.rb],
                   'ruby', 'tools/api-describe.rb', 'include/tinyscript.h', 'ta_tinyscript_')
      capture_into(path('datamodel.api.json'), %w[datamodel/datamodel.h tools/api-describe.rb],
                   'ruby', 'tools/api-describe.rb', 'datamodel/datamodel.h', 'ta_tinyscript_datamodel_', 'include',
                   "#{@core}/include")
      described = [path('tinyscript.api.json'), path('datamodel.api.json')]
      stamp(path('api-lint'), ['spec/api.xml', 'spec/api-lint.xq', 'spec/host-protocol.xml', *described]) do
        sh!(@sxml, 'xquery', '--context-item=spec/api.xml', "--param=described=#{described.join(' ')}", 'spec/api-lint.xq')
      end
    end

    def api_generate
      api_valid
      write_tables('spec/api.xml', 'spec/api-generate.xq', API_GENERATED)
    end

    def api_scenarios
      api_valid
      command = [@sxml, 'xquery', '--context-item=spec/api.xml', '--param=target=c', 'spec/api-generate.xq',
                 "--output=#{path('api-scenarios.inc')}", '--force']
      make(path('api-scenarios.inc'), %w[spec/api.xml spec/api-generate.xq], command) { sh!(*command) }
    end

    # The tool's command line (spec/cli.xml), and the callers of what it hides (spec/cli-callers.xml).
    def cli_valid
      stamp(path('cli.valid'), %w[spec/cli.xml spec/cli-callers.xml spec/cli.xsd]) do
        sh!(@sxml, 'validate', '--schema=spec/cli.xsd', 'spec/cli.xml', 'spec/cli-callers.xml')
      end
    end

    # docs/cli.md, written from spec/cli.xml and checked in.
    def cli_docs
      cli_valid
      sh!(@sxml, 'transform', '--force', '--output=docs/cli.md', 'spec/cli-docs.xsl', 'spec/cli.xml')
    end

    def cli_docs_fresh
      stamp(path('cli-docs-fresh'), %w[spec/cli.xml spec/cli-docs.xsl docs/cli.md]) do
        sh!(@sxml, 'transform', '--force', "--output=#{path('cli-docs-fresh.tmp')}", 'spec/cli-docs.xsl', 'spec/cli.xml')
        raise Failed, 'docs/cli.md is stale: run mise run cli-docs' unless file(path('cli-docs-fresh.tmp')).read == file('docs/cli.md').read
      end
    end

    # --version prints the version a release build gives, else the specification's with -dev.
    def cli_inc
      cli_valid
      transform(path('cli.inc'), 'spec/cli.xsl', 'spec/cli.xml', inputs: %w[spec/tinyscript.xml],
                                                                  params: ["--param=version=#{@version}"])
    end

    # Every symbol of the grammars is lowered, refused by name, or accounted for (spec/grammar-totality.xq).
    def grammar_totality
      grammar_facts
      output = sh!(@sxml, 'xquery', '--allow-file-access', *grammar_parameters, '--param=src=src', 'spec/grammar-totality.xq')
      say(output)
    end

    # --- what the sources include ------------------------------------------

    def transform(target, stylesheet, source, inputs: [], params: [])
      command = [@sxml, 'transform', '--force', *params, "--output=#{target}", stylesheet, source]
      make(target, [stylesheet, source, *inputs], command) { sh!(*command) }
    end

    # The headers the library's sources include, made before any object.
    def generated
      once(:generated) do
        spec_valid
        %w[instructions ir ir-rewrite].each { |name| transform(path("#{name}.inc"), "spec/#{name}.xsl", 'spec/tinyscript.xml') }
        %w[enum names handlers].zip(%w[bc.inc bc-names.inc bc-handlers.inc]).each do |part, name|
          transform(path(name), 'spec/bc.xsl', 'spec/tinyscript.xml', params: ["--param=part=#{part}"])
        end
        transform(path('unicode.inc'), 'spec/unicode.xsl', 'grammar/unicode.xml')
        grammar_facts
        %w[header tables].zip(%w[grammar-symbols.h grammar-tables.inc]).each do |part, name|
          capture_into(path(name), ['tools/grammar-symbols.xq', *grammar_fact_files],
                       @sxml, 'xquery', *grammar_parameters, 'tools/grammar-symbols.xq', "--param=part=#{part}")
        end
        # The ESTree projection's tables, checked against the grammars' symbols and fields.
        capture_into(path('estree.inc'), ['spec/tinyscript.xml', 'spec/estree.xq', path('grammar-symbols.h')],
                     @sxml, 'xquery', '--context-item=spec/tinyscript.xml', "--param=symbols=#{path('grammar-symbols.h')}",
                     'spec/estree.xq')
        builtins_query('builtins-bc.h', 'header')
      end
    end

    # The built-ins' bytecode (d-bc-builtins): builtins-bc.h names each function a builtins/NAME.ts
    # exports; builtins-names.txt lists them for compile-builtins.
    def builtins_query(name, part)
      capture_into(path(name), ['tools/builtins-bc.xq', *sources('builtins/*.ts')],
                   @sxml, 'xquery', '--allow-file-access', '--method=text', '--param=directory=builtins', 'tools/builtins-bc.xq',
                   "--param=part=#{part}")
    end

    # The grammars' names and node types, from which tools/grammar-symbols.xq writes the symbol and
    # field enums.
    def grammar_fact_files = GRAMMARS.keys.flat_map { |name| [path("#{name}-names.txt"), path("#{name}-node-types.json")] }

    def grammar_parameters
      GRAMMARS.keys.flat_map do |name|
        ["--param=#{name}-names=#{path("#{name}-names.txt")}", "--param=#{name}-types=#{path("#{name}-node-types.json")}"]
      end
    end

    def grammar_facts
      once(:grammar_facts) do
        GRAMMARS.each do |name, grammars|
          grammar_output(path("#{name}-names.txt"), grammars, '--names')
          grammar_output(path("#{name}-node-types.json"), grammars, '--node-types')
        end
      end
    end

    def grammar_output(target, grammars, *flags)
      generate_parser
      capture_into(target, [path('generate-parser'), *grammars], "./#{path('generate-parser')}", *flags, *grammars)
    end

    def generate_parser
      once(:generate_parser) do
        link(path('generate-parser'), ['tools/generate-parser.c', *parse_objects], before: [*cpp, *@cflags, *WARN])
      end
    end

    # --- the library --------------------------------------------------------

    # tinyparse's engine (not its CLI), compiled into the library.
    def parse_objects
      once(:parse_objects) do
        units = sources('../tinyparse/src/*.c').reject { |source| File.basename(source) == 'cli.c' }.map do |source|
          [source, path("parse/#{File.basename(source, '.c')}.o"), [*cpp, *@cflags, '-std=c11', *FREESTANDING]]
        end
        compile_all(units)
      end
    end

    def parser_units
      GRAMMARS.map do |name, grammars|
        grammar_output(path("#{name}-parser.c"), grammars)
        [path("#{name}-parser.c"), path("#{name}-parser.o"), ['-I../tinyparse/src', *cpp, *@cflags, '-std=c11', *FREESTANDING]]
      end
    end

    def library_flags = [*cpp, *@cflags, *WARN, *FREESTANDING]

    # The library's objects: src/'s, tinyparse's and the parsers'. compile-builtins (every other
    # object, with tools/builtins-stub.c in place of src/builtins-bc.c) compiles builtins/*.ts into
    # the module src/builtins-bc.c includes.
    def library_objects
      once(:library_objects) do
        generated
        units = sources('src/*.c').map { |source| [source, path("#{File.basename(source, '.c')}.o"), library_flags] }
        builtins, rest = units.partition { |source, _object, _flags| source == 'src/builtins-bc.c' }
        objects = compile_all(rest)
        parsers = compile_all(parser_units)
        compile_builtins = link(path('compile-builtins'), ['tools/compile-builtins.c', 'tools/builtins-stub.c', *objects,
                                                           *parse_objects, *parsers], before: [*cpp, *@cflags, *WARN])
        names = builtins_query('builtins-names.txt', 'names')
        command = ["./#{compile_builtins}", 'builtins', names, path('builtins-bc.inc')]
        make(path('builtins-bc.inc'), [compile_builtins, names, *sources('builtins/*.ts')], command) { sh!(*command) }
        compile_all(builtins)
        [*units.map { |_source, object, _flags| object }, *parse_objects, *parsers]
      end
    end

    def library
      once(:library) do
        next @prebuilt_library if @prebuilt_library

        archive(path('libtinyscript.a'), library_objects)
      end
    end

    def compiler_unit?(name)
      COMPILE_NAMES.include?(name) || name.start_with?('lower-tree') || name.end_with?('-parser')
    end

    # The library without the compiler, for hosts that run code built ahead of time: it needs
    # nothing from the C library but memcpy and memset.
    def runtime_library
      once(:runtime_library) do
        objects = library_objects.select do |object|
          File.dirname(object) == @build && !compiler_unit?(File.basename(object, '.o'))
        end
        objects += compile_all([['tools/wasm-runtime/no-compiler.c', path('no-compiler.o'), library_flags]])
        archive(path('libtinyscript-runtime.a'), objects)
      end
    end

    def archive(target, objects)
      make(target, objects, ['archive', *objects]) { @host.archive(objects.map { |object| file(object).to_s }, into: file(target).to_s) }
    end

    # --- the tool -----------------------------------------------------------

    def all = [tool, library, runtime_library]

    # The tool is the application in apps/cli (apps/AGENTS.md). It alone uses threads (test262's
    # agents, apps/cli/agents.c); the library calls none. Its platform files are the host's
    # (PlatformFiles), and its runtimes, for build --target wasm, apps/cli/runtimes-<runtimes>.c:
    # none, or embedded, which builds the two runtimes and needs C23's #embed.
    def tool
      once(:tool) do
        sdk = Toolchain::Wasmtime.new(target: @host, cache: @root.join('build/dependencies/wasmtime')).fetch
        cli = PlatformFiles.select(sources('apps/cli/*.c').grep_v(%r{/runtimes-}), target: @host)
        link(path('tinyscript'), [*cli, runtimes_object, library], ['-pthread', *sdk.link_flags],
             before: [*cpp, '-isystem', sdk.include_directory.to_s, *@cflags, *WARN],
             deps: [*sources('apps/cli/*.h'), cli_inc, cli_app, sdk.archive,
                    *Dir[sdk.include_directory.join('**/*.h').to_s]])
      end
    end

    def runtimes_object
      flags = [*cpp, *@cflags, *WARN]
      if @runtimes == 'embedded'
        runtimes
        flags += ['-std=c23', "--embed-dir=#{@build}"]
      end
      compile_all([["apps/cli/runtimes-#{@runtimes}.c", path('runtimes.o'), flags]]).first
    end

    # The tool's TypeScript layer: compile-app compiles apps/cli/cli.ts with the library into a
    # bytecode image, written as the byte array apps/cli/shell.c opens.
    def cli_app
      compile_app = link(path('compile-app'), ['tools/compile-app.c', library], before: [*cpp, *@cflags, *WARN])
      command = ["./#{compile_app}", 'apps/cli/cli.ts', 'cli_app_image', path('cli-app.inc.tmp')]
      make(path('cli-app.inc'), [compile_app, 'apps/cli/cli.ts'], command) do
        sh!(*command)
        File.rename(file(path('cli-app.inc.tmp')), file(path('cli-app.inc')))
      end
    end

    # --- the tests ----------------------------------------------------------

    # A test program of one C file and the library.
    def test_program(name, source, deps: [])
      link(path(name), [source, library], before: [*cpp, *@cflags, *WARN], deps: deps)
    end

    def intl_host_test = test_program('intl-host-test', 'tests/intl-host.c')
    def regexp_engine_test = test_program('regexp-engine-test', 'tests/regexp-engine.c')
    def ir_test = test_program('ir-test', 'tests/ir.c')
    def estree_test = test_program('estree-test', 'tests/estree.c')

    # The embedding suite: support.c runs the groups suite.xml lists; each group is a C file with an
    # XML file of the same name listing its tests, from which generate.xsl writes its table.
    def embedding_test
      once(:embedding_test) do
        generated
        groups = sources('tests/embedding/*.xml').map { |xml| File.basename(xml, '.xml') } - ['suite']
        valid = lambda do |name|
          stamp(path("embedding/#{name}.valid"), ["tests/embedding/#{name}.xml", 'tests/embedding/embedding.xsd']) do
            sh!(@sxml, 'validate', '--schema=tests/embedding/embedding.xsd', "tests/embedding/#{name}.xml")
          end
        end
        groups.each do |name|
          transform(path("embedding/#{name}.inc"), 'tests/embedding/generate.xsl', "tests/embedding/#{name}.xml",
                    inputs: [valid.call(name)])
        end
        transform(path('embedding-suite.inc'), 'tests/embedding/generate.xsl', 'tests/embedding/suite.xml',
                  inputs: [valid.call('suite'), *groups.map { |name| "tests/embedding/#{name}.xml" }],
                  params: ["--param=groups=#{groups.join(' ')}"])
        api_scenarios
        flags = [*cpp, *@cflags, *WARN]
        objects = compile_all(['support', *groups].map { |name| ["tests/embedding/#{name}.c", path("embedding/#{name}.o"), flags] })
        # heap/shared_threads runs two executors on two threads (the test, not the library, starts them).
        link(path('embedding-test'), [*objects, library], ['-pthread'], before: @cflags)
      end
    end

    def protocol_engine_adapter
      test_program('protocol-engine-adapter', 'protocol/engine-adapter.c', deps: ['protocol/host-protocol-states.inc'])
    end

    # examples/aot-server, linked as its comment says (the archive and no flag), runs a build of
    # order-total.ts; the archive holds no compiler.
    def aot_server_test
      server = link(path('aot-server'), ['examples/aot-server/server.c', runtime_library], before: ['-Iinclude', *@cflags, *WARN])
      image = path('order-total.tsb')
      command = ["./#{tool}", 'build', '-o', image, 'examples/aot-server/order-total.ts']
      make(image, ['examples/aot-server/order-total.ts', tool], command) { sh!(*command) }
      members = Toolchain::Tool[:llvm_ar].run('t', file(runtime_library)).lines.map(&:strip)
      raise Failed, 'libtinyscript-runtime.a holds compiler.o' if members.include?('compiler.o')

      totals = sh!("./#{server}", image, stdin: "3 1999 10\n1 250 0\n").split
      raise Failed, "aot-server gave #{totals.join(' ')}, not 5397 250" unless totals == %w[5397 250]
    end

    # The three-parameter rule (tools/lint/rules/): the rules' tests, then a scan that fails on any finding.
    def lint
      ast_grep = Toolchain::Tool[:ast_grep].path
      run!(ast_grep, 'test', '--skip-snapshot-tests')
      run!(ast_grep, 'scan')
    end

    # Both sides of the host protocol against its vectors.
    def protocol_test
      vectors = host_protocol_vectors('host-protocol', 'spec/host-protocol.xml')
      adapter = protocol_engine_adapter
      node = Toolchain::Tool[:node].path
      run!(node, 'protocol/harness.mjs', '--side=host', "--vectors=#{vectors}", '--', node, 'protocol/host-adapter.mjs')
      run!(node, 'protocol/harness.mjs', '--side=engine', "--vectors=#{vectors}", '--', "./#{adapter}")
    end

    # The ESTree projection gives a tree for every benchmark program (mise run estree compares the
    # trees with acorn's over test262).
    def estree_run
      program = estree_test
      lines = sh!("./#{program}", stdin: BENCHMARKS.map { |sample| "module #{sample}\n" }.join, quiet: true).lines
      wrong = lines.reject { |line| line.split("\t", 3)[1] == 'json' }
      raise Failed, "estree-test:\n#{wrong.join}" unless lines.size == BENCHMARKS.size && wrong.empty?

      say("estree-test: #{lines.size} programs projected")
    end

    def spec_scripts
      run!('sh', 'tests/ir-spec.sh', @sxml)
      run!('sh', 'tests/operator-spec.sh', @sxml)
    end

    # Everything a commit passes: the lint, the build, the specification, the grammars' totality,
    # every test program and the command-line cases.
    def test
      lint
      all
      spec
      grammar_totality
      aot_server_test
      programs = [embedding_test, intl_host_test, regexp_engine_test, ir_test]
      protocol_test
      run!('ruby', 'mise/tasks/cases', '--binary', "./#{tool}", env: { 'SXML' => @sxml })
      run!("./#{programs[0]}")
      run!("./#{programs[1]}")
      run!("./#{programs[2]}", 'tests/regexp-vectors.txt')
      run!("./#{programs[3]}")
      run!(Toolchain::Tool[:node].path, 'tests/resume-delivery.mjs', programs[3])
      run!(Toolchain::Tool[:node].path, 'tests/resume-dispatch.mjs', programs[3])
      estree_run
      spec_scripts
    end

    # What land requires to pass (mise/lib/tinyscript/checks.rb), beside the suites it counts.
    def test_gates
      lint
      all
      spec
      grammar_totality
      aot_server_test
      embedding_test
      run!("./#{regexp_engine_test}", 'tests/regexp-vectors.txt')
      run!("./#{ir_test}")
      estree_run
      scxml_test
      datamodel_test
      spec_scripts
    end

    # --- the SCXML datamodel ------------------------------------------------

    # A library of its own over include/tinyscript.h and core's public headers, freestanding as src/
    # is. XML content is parsed with tinyxml's txml, compiled in.
    def datamodel_library
      once(:datamodel_library) do
        dom = path('datamodel-dom.inc')
        make(dom, ['datamodel/dom.ts'], 'bytes') do
          lines = file('datamodel/dom.ts').binread.bytes.each_slice(16).map { |slice| "#{slice.join(',')},\n" }
          file(dom).write(lines.join)
        end
        txml = '../tinyxml/include'
        objects = compile_all([['datamodel/datamodel.c', path('datamodel/datamodel.o'),
                                [*datamodel_cpp, *@cflags, *WARN, *FREESTANDING]],
                               ["#{txml}/txml.c", path('datamodel/txml.o'), ["-I#{txml}", *@cflags, '-std=c11', '-w']]])
        archive(path('libtinyscript-datamodel.a'), objects)
      end
    end

    def datamodel_cpp = ['-Iinclude', '-Idatamodel', "-I#{@build}", "-I#{@core}/include", '-I../tinyxml/include']
    def core_link = ["-L#{@core_lib}", *CORE_LIBRARIES]

    # The library's own tests, through core's system (test.c may use the C library).
    def datamodel_test
      link(path('datamodel-test'), ['datamodel/test.c', datamodel_library, library], core_link,
           before: [*datamodel_cpp, *@cflags, *WARN])
    end

    def scxml_test
      includes = %w[-Iinclude -Idatamodel -Itests] + %w[include src tests/support].map { |dir| "-I#{@core}/#{dir}" }
      link(path('scxml-test'), ['tests/scxml.c', "#{@core}/src/basic_http/basic_http.c", datamodel_library, library],
           core_link, before: [*includes, *@cflags, *WARN])
    end

    # The datamodel test, the fixtures and the W3C suite.
    def scxml
      run!("./#{datamodel_test}")
      run!("./#{scxml_test}", *FIXTURES)
      run!('sh', 'tests/scxml-suite.sh', "./#{scxml_test}", @w3c, *@w3c_cases)
    end

    def scxml_survey = run!('sh', 'tests/scxml-suite.sh', "./#{scxml_test}", @w3c)

    # The W3C suite, counted: its failures do not fail the goal.
    def count_w3c = check('sh', 'tests/scxml-suite.sh', "./#{scxml_test}", @w3c, *@w3c_cases)

    # The conformance driver (../tinyactors-test/docs/driver.md): core's ta-conform, compiled from
    # core's tree, with tests/scxml-conform.c in place of its datamodel.c, offering the adapter as
    # "tinyscript"; then the scenarios a session's storage must pass.
    def scxml_conform
      objects = compile_all(%w[conform vectors scenario w3c].map do |name|
        ["#{@core}/tools/conform/#{name}.c", path("conform/#{name}.o"), ["-I#{@core}/include", "-I#{@core}/tests", *@cflags, '-std=c11']]
      end)
      includes = %w[-Iinclude -Idatamodel -Itests] + %w[include src tests tools/conform].map { |dir| "-I#{@core}/#{dir}" }
      program = link(path('scxml-conform'), ['tests/scxml-conform.c', *objects, datamodel_library, library],
                     ["-L#{@core_lib}", *CONFORM_LIBRARIES, '-lm', '-pthread'], before: [*includes, *@cflags, *WARN])
      run!('sh', 'tests/scxml-conform.sh', "./#{program}", *SCENARIOS)
    end

    # --- transcripts and benchmarks -----------------------------------------

    # QuickJS-ng, a benchmark and transcript peer only.
    def quickjs_objects
      once(:quickjs_objects) do
        compile_all(QUICKJS_UNITS.map do |name|
          ["#{QUICKJS}/#{name}.c", path("benchmark/#{name}.o"), [*@cflags, '-std=c11', '-D_GNU_SOURCE', "-I#{QUICKJS}"]]
        end)
      end
    end

    def replay
      link(path('replay'), ['tests/replay.c', 'tests/transcripts/replay-data.c', library], ['-lm'],
           before: [*cpp, '-Itests', *@cflags, *WARN], deps: ['tests/transcripts/replay-data.h'])
    end

    def replay_quickjs
      link(path('replay-quickjs'), ['tests/replay-quickjs.c', 'tests/transcripts/replay-data.c', *quickjs_objects],
           ['-lm', '-pthread'], before: [*@cflags, '-std=c11', '-Wall', '-Wextra', '-Werror', "-I#{QUICKJS}", '-Itests'],
                                deps: %w[replay-data.h timers-quickjs.h encoding-quickjs.h].map { |name| "tests/transcripts/#{name}" })
    end

    def transcript_command = ['sh', 'tests/transcripts/run.sh', "./#{replay}", "./#{replay_quickjs}"]
    def transcript_environment = { 'SXML' => @sxml, 'OUT' => path('transcripts') }
    def transcripts = run!(*transcript_command, env: transcript_environment)

    # The transcripts, counted: their failures do not fail the goal.
    def count_transcripts = check(*transcript_command, env: transcript_environment)

    def engines
      link(engines_path, ['bench/engines.c', library, *quickjs_objects], ['-lm', '-pthread'],
           before: [*cpp, *@cflags, '-std=c11', "-I#{QUICKJS}"])
    end

    def profiles
      link(path('benchmark/profiles'), ['bench/profiles.c', library, *quickjs_objects], ['-lm', '-pthread'],
           before: [*cpp, *@cflags, '-std=c11', "-I#{QUICKJS}"])
    end

    def bench
      harness = engines
      BENCHMARKS.each { |sample| run!("./#{harness}", sample) }
    end

    def callgrind = run!('sh', 'bench/callgrind.sh', "./#{engines}", path('benchmark/callgrind'), *BENCHMARKS)

    # Upstream QuickJS ($UPSTREAM_QUICKJS, default ../quickjs), a benchmark peer only, with its
    # required signed-overflow semantics, built apart from the vendored QuickJS-ng.
    def upstream_engines
      upstream = ENV.fetch('UPSTREAM_QUICKJS', '../quickjs')
      version = file("#{upstream}/VERSION").read.strip
      objects = compile_all(%w[quickjs dtoa libregexp libunicode cutils].map do |name|
        ["#{upstream}/#{name}.c", path("benchmark/upstream/#{name}.o"),
         [*@cflags, '-std=gnu11', '-fwrapv', '-D_GNU_SOURCE', "-DCONFIG_VERSION=\"#{version}\"", "-I#{upstream}"]]
      end)
      link(path('benchmark/upstream/engines'), ['bench/engines.c', library, *objects], ['-lm', '-pthread'],
           before: [*cpp, *@cflags, '-std=gnu11', '-DTA_BENCH_PEER="QuickJS"', "-I#{upstream}"])
    end

    def callgrind_upstream
      run!('sh', 'bench/callgrind.sh', upstream_engines, path('benchmark/upstream/callgrind'), *BENCHMARKS,
           env: { 'TA_BENCH_PEER' => 'QuickJS' })
    end

    # --- the WebAssembly runtimes -------------------------------------------

    # The C library and parsers shared by the two kinds of WebAssembly runtime. Each links its
    # own built-ins image and glue: compiled code for guests, register code for the suites.
    def wasm_library_objects(compiled_guest: false)
      once(compiled_guest ? :wasm_guest_library_objects : :wasm_library_objects) do
        library_objects
        # Every full module carries the compiler, but only dynamic code runs it.
        runtime_flags = [*cpp, *WASM_FLAGS]
        flags = [*cpp, '-Oz', *WASM_COMMON]
        grammar_output(path('typescript-grammar.c'), TYPESCRIPT_GRAMMARS, '--schemes')
        library = sources('src/*.c').reject { |source| source == 'src/builtins-bc.c' }.map do |source|
          name = File.basename(source, '.c')
          if compiled_guest && %w[interpreter visit-fast].include?(name)
            [source, path("wasm32/guest/#{name}.o"), [*runtime_flags, '-DTA_COMPILED_GUEST']]
          else
            [source, path("wasm32/#{name}.o"), compiler_unit?(name) ? flags : runtime_flags]
          end
        end
        units = [*library,
                 *sources('../tinyparse/src/*.c').reject { |source| File.basename(source) == 'cli.c' }
                   .map { |source| [source, path("wasm32/parse/#{File.basename(source, '.c')}.o"), flags] },
                 [path('javascript-parser.c'), path('wasm32/javascript-parser.o'),
                  ['-I../tinyparse/src', '-isystem', 'tools/wasm-runtime/include', *flags]],
                 [path('typescript-grammar.c'), path('wasm32/typescript-grammar.o'), flags],
                 ['tools/wasm-runtime/typescript-vm.c', path('wasm32/typescript-vm.o'), [*flags, *WARN]]]
        compile_all(units, compile: Toolchain::Target.release('wasm32-freestanding').compile_command)
      end
    end

    # Only the suites use this interpreter; neither distributed guest runtime embeds it.
    def suites_runtime
      once(:suites_runtime) do
        objects = wasm_library_objects
        wasm = Toolchain::Target.release('wasm32-freestanding').compile_command
        flags = [*cpp, '-Itools/wasm-runtime', *WASM_FLAGS, *WARN]
        objects += compile_all([['src/builtins-bc.c', path('wasm32/builtins-bc.o'), flags],
                                ['tools/suites/interpreter.c', path('wasm32/suites-interpreter.o'), flags]], compile: wasm)
        output = path('tinyscript-interpreter.wasm')
        command = [*wasm, '-Wl,--no-entry', '-Wl,--gc-sections', '-Wl,--strip-debug',
                   '-Wl,-z,stack-size=1048576', *objects, '-o', output]
        make(output, objects, command) { sh!(*command) }
        output
      end
    end

    # tinyscript-runtime.wasm (docs/wasm-host.md): the library for wasm32-freestanding with the glue
    # that exports its intrinsics to a --target wasm module, and tinyscript-runtime-core.wasm, the
    # same without the compile at run time. TypeScript parses on tinyparse's VM from the packed
    # grammar (tools/wasm-runtime/typescript-vm.c says why).
    def runtimes
      once(:runtimes) do
        objects = wasm_library_objects(compiled_guest: true)
        builtins_command = ["./#{path('compile-builtins')}", 'builtins', path('builtins-names.txt'),
                            path('builtins-wasm.inc'), path('builtins.wasm')]
        make(path('builtins-wasm.inc'), [path('compile-builtins'), path('builtins-names.txt'), *sources('builtins/*.ts')],
             builtins_command) { sh!(*builtins_command) }
        wasm = Toolchain::Target.release('wasm32-freestanding').compile_command
        flags = [*cpp, *WASM_FLAGS]
        generate = link(path('wasm32/generate'), ['tools/wasm-runtime/generate.c'], before: [*cpp, *@cflags, *WARN])
        capture_into(path('wasm32/wasm-runtime-exports.inc'), [generate], "./#{generate}")
        units = [['tools/wasm-runtime/builtins.c', path('wasm32/builtins-image.o'), flags],
                 ['tools/wasm-runtime/runtime.c', path('wasm32/runtime.o'), ["-I#{path('wasm32')}", *flags, *WARN]]]
        objects += compile_all(units, compile: wasm)
        assemble = Toolchain::Tool[:clang].command('-target', 'wasm32', '-mexception-handling')
        throw = path('wasm32/throw.o')
        make(throw, ['tools/wasm-runtime/throw.s'], assemble) { sh!(*assemble, '-c', 'tools/wasm-runtime/throw.s', '-o', throw) }
        no_compiler = compile_all([['tools/wasm-runtime/no-compiler.c', path('wasm32/no-compiler.o'), [*flags, *WARN]]], compile: wasm)
        full = [*objects, throw]
        core = [*full.reject { |object| object == path('wasm32/compiler.o') }, *no_compiler]
        { 'tinyscript-runtime.wasm' => full, 'tinyscript-runtime-core.wasm' => core }.map do |name, inputs|
          command = [*wasm, *WASM_LINK, *inputs, '-o', path(name)]
          make(path(name), inputs, command) { sh!(*command) }
        end
      end
    end

    # --- running and freshness --------------------------------------------

    def say(text) = @log.puts(text)

    # Runs `command` in root; raises Failed with its output when it fails, else answers the output.
    def sh!(*command, env: {}, stdin: nil, quiet: false)
      say(command.flatten.map(&:to_s).shelljoin) unless quiet
      output, status = Open3.capture2e(env, *command.flatten.map(&:to_s), chdir: @root.to_s, stdin_data: stdin.to_s)
      raise Failed, "#{command.flatten.map(&:to_s).shelljoin} failed:\n#{output}" unless status.success?

      output
    end

    # Runs `command` in root, its output into the log; answers whether it passed.
    def check(*command, env: {})
      say(command.flatten.map(&:to_s).shelljoin)
      system(env, *command.flatten.map(&:to_s), chdir: @root.to_s, out: @log, err: @log)
    end

    def file(name) = @root.join(name)

    def key_file(target) = @out.join('.keys', target.to_s.delete_prefix("#{@build}/").tr('/', '%'))

    # Whether `target` is up to date: it exists, no input is newer, and it was made by `key`.
    def fresh?(target, inputs, key)
      made = file(target)
      return false unless made.exist?

      stamp = made.mtime
      return false unless key_file(target).file? && key_file(target).read == key

      inputs.all? { |input| file(input).exist? && file(input).mtime <= stamp }
    end

    # Makes `target` with the block unless it is fresh. The key, written once the block has
    # made it, is the command (or what else decides the output).
    def make(target, inputs, key = '')
      key = key.is_a?(Array) ? key.flatten.map(&:to_s).shelljoin : key.to_s
      return target if fresh?(target, inputs, key)

      FileUtils.mkdir_p(file(target).dirname)
      FileUtils.rm_f(key_file(target))
      yield
      FileUtils.mkdir_p(key_file(target).dirname)
      key_file(target).write(key)
      target
    end

    # Writes what `command` prints to `target`.
    def capture_into(target, inputs, *command, env: {})
      make(target, inputs, command) do
        file("#{target}.tmp").binwrite(sh!(*command, env: env))
        File.rename(file("#{target}.tmp"), file(target))
      end
    end

    # A file each goal makes once per run.
    def once(name)
      return @done[name] if @done.key?(name)

      @done[name] = yield
    end

    def compiler = @host.compile_command
    def cpp = ['-Iinclude', '-Isrc', "-I#{@build}", '-I../tinyparse/include']

    # Compiles each [source, object, flags] whose object is stale, `@jobs` at once.
    def compile_all(units, compile: compiler)
      stale = units.reject do |source, object, flags|
        dependency = file(object).sub_ext('.d')
        headers = dependency.file? ? headers_of(dependency) : []
        fresh?(object, [source, *headers], [*compile, *flags, source].shelljoin)
      end
      queue = Queue.new
      stale.each { |unit| queue << unit }
      queue.close
      failures = Queue.new
      Array.new([@jobs, stale.size].min) do
        Thread.new do
          while (unit = queue.pop)
            source, object, flags = unit
            begin
              make_object(compile, source, object, flags)
            rescue Failed => e
              failures << e.message
            end
          end
        end
      end.each(&:join)
      raise Failed, failures.pop unless failures.empty?

      units.map { |_source, object, _flags| object }
    end

    def make_object(compile, source, object, flags)
      FileUtils.mkdir_p(file(object).dirname)
      FileUtils.rm_f(key_file(object))
      sh!(*compile, *flags, '-MMD', '-MP', '-MF', object.sub(/\.o\z/, '.d'), '-c', source, '-o', object)
      FileUtils.mkdir_p(key_file(object).dirname)
      key_file(object).write([*compile, *flags, source].shelljoin)
    end

    # The headers a -MMD file lists (make syntax: `\` continuations, `target: inputs`).
    def headers_of(dependency)
      text = dependency.read.gsub(/\\\n/, ' ')
      text.lines.first.to_s.split(/(?<!\\): /, 2).last.to_s.split(/(?<!\\)\s+/).reject(&:empty?)
          .map { |entry| entry.gsub('\ ', ' ') }
          .reject { |entry| entry.end_with?(':') }
    end

    # A program linked by the host compiler from `inputs` (sources, objects, archives), with the
    # flags `before` them and `flags` after; `deps` are the other files it is made again for.
    def link(target, inputs, flags = [], before: [], deps: [])
      command = [*compiler, *before, *inputs, *flags, '-o', target]
      make(target, [*inputs, *deps], command) { sh!(*command) }
    end

    # A file that records that the block's checks passed on `inputs`.
    def stamp(target, inputs)
      make(target, inputs, 'stamp') do
        yield
        FileUtils.touch(file(target))
      end
    end

    # Runs `command` in root, its output into the log; raises Failed when it fails.
    def run!(*command, env: {})
      raise Failed, "#{command.flatten.map(&:to_s).shelljoin} failed" unless check(*command, env: env)
    end

    def sources(pattern) = Dir.glob(pattern, base: @root.to_s).sort
  end
end
