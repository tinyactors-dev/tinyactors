# frozen_string_literal: true

# What tinyactors-core's tasks share: its layers and their sources, the test
# programs and what they link, and how each kind of build compiles. This
# replaces the CMake build the library came with (docs/layout.md): the layers
# are static archives, built with the pinned toolchain (mise/lib/toolchain/)
# and reused while their bytes are unchanged (mise/lib/cache.rb).
require 'etc'
require 'fileutils'
require 'pathname'
require 'shellwords'
require 'cache'
require 'toolchain'
require 'platform_files'

module Core
  ROOT = Pathname.new(__dir__).join('..').expand_path
  BUILD = ROOT.join('build')
  # The conformance suite: `mise run conform` runs it against ta-conform
  # (tools/conform), and test_datamodel_ecmascript reads its values.txt.
  SUITE = ROOT.join('../tinyactors-test').expand_path

  # A layer is a static archive, libtinyactors_<name>.a. `uses` are the
  # layers it links against (docs/architecture.md section 1); `freestanding`
  # layers compile without the host's C library headers (AGENTS.md), and
  # check:freestanding links them with nothing left undefined. A layer that
  # is `freestanding: :headers` compiles without them too, but calls a layer
  # that is not freestanding (the compiler), so it is left out of that link.
  # `generated` names the GENERATORS whose C files it compiles too.
  Layer = Struct.new(:name, :sources, :uses, :freestanding, :flags, :libraries, :generated, keyword_init: true)

  # Sources the build generates from data, before it compiles what includes
  # them: a generator writes its files into
  # build/<variant>/generated/<directory> from its `inputs`, again whenever
  # one of them changed (their digest is kept beside the files), and never
  # into the source tree. `sources` are the C files among them; `includes`
  # the directories, besides its own, that what compiles them reads headers
  # from.
  Generator = Struct.new(:directory, :inputs, :sources, :includes, :run, keyword_init: true)

  SCHEMA_GENERATOR = 'tools/tinyactors/schema/generate.rb'
  GENERATORS = {
    # The protocol's JSON Schema (tools/tinyactors/run.schema.json) as the
    # tables tools/tinyactors/schema_check.c walks, and its bytes for
    # `tinyactors run --schema` (docs/proposals/cli-json-rpc.md, section 7.8).
    'schema_run' => Generator.new(
      directory: 'tools/tinyactors', inputs: [SCHEMA_GENERATOR, 'tools/tinyactors/run.schema.json'],
      sources: %w[schema_run.c], includes: %w[tools/tinyactors],
      run: lambda do |out|
        require_relative "../#{SCHEMA_GENERATOR}"
        Schema.generate(ROOT.join('tools/tinyactors/run.schema.json'), out, 'schema_run')
      end
    ),
    # The generator's fixture cases (tools/tinyactors/schema/tests), for
    # test_schema_check.
    'schema_fixtures' => Generator.new(
      directory: 'tests/schema', inputs: [SCHEMA_GENERATOR, 'tools/tinyactors/schema/tests/**/*'],
      sources: %w[schema_fixtures.c], includes: %w[tools/tinyactors],
      run: lambda do |out|
        require_relative "../#{SCHEMA_GENERATOR}"
        Schema.generate_fixtures(ROOT.join('tools/tinyactors/schema/tests'), out)
      end
    )
  }.freeze

  # How QuickJS compiles. Without C11 atomics it leaves out `Atomics.wait`
  # and its threads, so it calls no pthread function: a data model is single
  # threaded, and a library that links no C library cannot count on
  # libpthread (root ADR 0001, decision 20).
  QUICKJS_FLAGS = %w[-std=gnu11 -w -fno-strict-aliasing -D_GNU_SOURCE -D__STDC_NO_ATOMICS__=1].freeze

  LAYERS = [
    Layer.new(name: 'base', uses: [], freestanding: true,
              sources: %w[address cbor output format arena pool heap slab journal status version table growable_arena].map { |s| "src/base/#{s}.c" }),
    Layer.new(name: 'image', uses: %w[base], freestanding: true,
              sources: %w[src/image/image.c src/image/event_names.c]),
    # Trace values and the record schema (docs/adr/0006 in the repository root).
    Layer.new(name: 'trace', uses: %w[base], freestanding: true, sources: %w[src/trace/trace.c src/trace/record.c]),
    Layer.new(name: 'core', uses: %w[image trace], freestanding: true,
              sources: %w[core event_pool trace_step datamodel_null].map { |s| "src/core/#{s}.c" }),
    Layer.new(name: 'system', uses: %w[core], freestanding: true,
              sources: %w[system schedule route hibernate effects tracing policy region_layout].map { |s| "src/system/#{s}.c" }),
    Layer.new(name: 'compile', uses: %w[image],
              sources: %w[compile_support xml scxml link compile write].map { |s| "src/compile/#{s}.c" }),
    # Many systems as one (versions, routing, migration jobs, hibernation
    # policy). Freestanding: it allocates only through the ta_allocator its
    # configuration gives it (docs/adr/0005).
    Layer.new(name: 'host', uses: %w[system otlp], freestanding: true, sources: %w[src/host/host.c src/host/telemetry.c src/host/request.c src/host/snapshot_reader.c src/host/definitions.c src/host/session_map.c]),
    Layer.new(name: 'runtime', uses: %w[system compile], sources: %w[src/runtime/runtime.c src/runtime/runtime_hosted.c]),
    # The command line, for the tools: the words read against a program's
    # commands and options, a report written as Markdown, JSON or XML, and
    # JSON text read into CBOR and written from it, its numbers read by a
    # port of Go's strconv, and JSON-RPC 2.0 one message per line for the
    # run server (src/cli). Freestanding; not in a released library.
    Layer.new(name: 'cli', uses: %w[base], freestanding: true,
              sources: %w[arguments report decimal json rpc].map { |s| "src/cli/#{s}.c" }),
    # A statechart drawn: scxmljs's layout of nested boxes and orthogonal
    # routes, ported (src/diagram/diagram.h). Freestanding; not in a
    # released library.
    # What can be known about a chart without running it: lint's findings
    # and the shortest path to a state (src/analysis/analysis.h).
    # Freestanding; not in a released library.
    Layer.new(name: 'analysis', uses: %w[image], freestanding: true, sources: %w[src/analysis/search.c src/analysis/lint.c]),
    Layer.new(name: 'diagram', uses: %w[base], freestanding: true, sources: %w[src/diagram/layout.c src/diagram/fold.c src/diagram/check.c]),
    # The layout as SVG (src/diagram/svg.h), written through the compiler's
    # ta_xml_writer, so compiled without the C library's headers but not
    # linked as freestanding.
    Layer.new(name: 'svg', uses: %w[diagram compile], freestanding: :headers, sources: %w[src/diagram/svg.c]),
    # The tinyactors command's commands (tools/tinyactors): the C library only
    # in its platform file, which the program adds (TOOLS below). It reads
    # snapshots by restoring them into a host (snapshot.c).
    # Its schema checker walks tables generated from the run protocol's
    # JSON Schema (GENERATORS). tinyactors run serves one host with quickjs
    # over JSON-RPC (run, serve, effects).
    Layer.new(name: 'tool', uses: %w[cli svg analysis compile image host datamodel_ecmascript], freestanding: :headers,
              sources: %w[program input compile_command inspect disassemble graph diff lint path canonical snapshot
                          schema_check run serve effects].map { |s| "tools/tinyactors/#{s}.c" },
              generated: %w[schema_run]),
    # The BasicHTTP Event I/O Processor's codec; the transport stays with the host.
    Layer.new(name: 'basic_http', uses: %w[base], freestanding: true, sources: %w[src/basic_http/basic_http.c]),
    # Trace records to OTLP protobuf and back: a codec, like basic_http (docs/adr/0006).
    Layer.new(name: 'otlp', uses: %w[trace image], freestanding: true, sources: %w[src/otlp/otlp.c src/otlp/decode.c]),
    # The vendored engine only: quickjs-libc (std and os modules, I/O) is not built.
    Layer.new(name: 'quickjs', uses: [], libraries: %w[-lm],
              sources: %w[quickjs libregexp libunicode dtoa].map { |s| "third_party/quickjs-ng/#{s}.c" },
              flags: QUICKJS_FLAGS),
    # The SCXML ECMAScript data model; link it like a tree-sitter language.
    Layer.new(name: 'datamodel_ecmascript', uses: %w[image quickjs],
              sources: %w[src/datamodel_ecmascript/datamodel_ecmascript.c]),
    # The tests' data model (tests/support), linked by the test programs only.
    Layer.new(name: 'test_datamodel', uses: %w[image], libraries: %w[-lm], sources: %w[tests/support/datamodel_test.c])
  ].to_h { |layer| [layer.name, layer] }.freeze

  DIST = ROOT.join('dist')

  # The libraries a release ships (root ADR 0001, decision 19), each as a
  # header, an amalgamation, a static and a shared library per native target
  # and a wasm module, all built from dist/ (mise run amalgamate):
  #
  #   tinyactors          the freestanding layers: no C library; base through
  #                       system never allocate; the host allocates only
  #                       through the ta_allocator it was given
  #   tinyactors_runtime  the compiler and the runtime conveniences, on the C
  #                       library's allocator; built on tinyactors's public
  #                       API alone
  #   tinyactors_datamodel_ecmascript
  #                       the ECMAScript data model with QuickJS inside, opted
  #                       into as a tree-sitter grammar is beside the
  #                       tree-sitter runtime; built on tinyactors's public
  #                       API alone
  #
  # `headers` are its public headers (include/tinyactors/), in the order the
  # amalgamated header has them; `uses` the libraries it builds on.
  # `libc` says whether it calls the C library: its wasm module, for
  # browsers, then compiles wasi-libc in for it and is checked to import
  # nothing, since a browser supplies no imports; tinyactors's is built for
  # wasm32-freestanding.
  #
  # `cflags` are flags its amalgamations compile with beyond a release's.
  Library = Struct.new(:name, :headers, :layers, :uses, :libc, :cflags, keyword_init: true) do
    def header = DIST.join("#{name}.h")
    def amalgamation = DIST.join("#{name}.c")
    # The amalgamation of its platform files for `suffix` (`wasm`, `hosted`).
    def platform_amalgamation(suffix) = DIST.join("#{name}_#{suffix}.c")
    def api = ROOT.join("include/#{name}.api.json")

    # What compiles its amalgamation for `platform` (nil, `hosted`, `wasm`)
    # on this machine.
    def target(platform)
      return Toolchain::Target.host unless platform == 'wasm'

      libc ? Toolchain::Target.zig('wasm32-wasi') : Toolchain::Target.release('wasm32-freestanding')
    end

    # Its C sources: its layers' and their platform files (PlatformFiles),
    # each with its platform (nil for a portable file).
    def sources
      listed = layers.flat_map { |layer| LAYERS.fetch(layer).sources }
      platform = layers.flat_map do |layer|
        PlatformFiles::SUFFIXES.flat_map { |suffix| Dir[ROOT.join("src/#{layer}/*_#{suffix}.c").to_s] }
      end
      (listed + platform.map { |path| Pathname.new(path).relative_path_from(ROOT).to_s }).uniq.sort
    end
  end

  LIBRARIES = [
    Library.new(name: 'tinyactors', layers: %w[base image trace core system host basic_http otlp], uses: [],
                libc: false,
                headers: %w[types.h allocator.h table.h arena.h address.h cbor.h trace.h stats.h image.h datamodel.h system.h core.h host.h
                            basic_http.h otlp.h wasm.h]),
    Library.new(name: 'tinyactors_runtime', layers: %w[compile runtime], uses: %w[tinyactors], libc: true,
                headers: %w[compile.h runtime.h]),
    Library.new(name: 'tinyactors_datamodel_ecmascript', layers: %w[datamodel_ecmascript quickjs], uses: %w[tinyactors],
                libc: true, headers: %w[datamodel_ecmascript.h], cflags: QUICKJS_FLAGS)
  ].freeze

  def self.library(name) = LIBRARIES.find { |library| library.name == name } || abort("unknown library #{name}")

  # The CRelease::Project of a library (mise/lib/c_release.rb): its files in
  # dist/ and include/, the version macros of types.h, and whether it uses
  # the C library.
  def self.release_project(library)
    require 'c_release'
    CRelease::Project.new(name: library.name, prefix: 'ta', header: library.header, amalgamation: library.amalgamation,
                          api: library.api, version_header: VERSION_HEADER, libc: library.libc,
                          cflags: library.cflags || [])
  end

  # The version both libraries have: TA_VERSION_* in include/tinyactors/types.h.
  VERSION_HEADER = ROOT.join('include/tinyactors/types.h')

  def self.version
    text = VERSION_HEADER.read
    %w[MAJOR MINOR PATCH].map { |part| text[/^#define TA_VERSION_#{part} (\d+)$/, 1] or abort("types.h has no TA_VERSION_#{part}") }
                         .join('.')
  end

  # A test program: its sources, the layers it links, and its defines. Each
  # runs from its own directory under the build, so programs that write files
  # can run side by side (AGENTS.md, "Tests run in parallel"). A `full` one
  # has an exhaustive mode, which `mise run test --full` asks for with
  # `--full` (AGENTS.md, "Where a new test goes"). An `alone` one compares
  # timings, so it runs after the others, by itself (AGENTS.md, "Tests run in
  # parallel"). `libraries` are what it links beyond its layers' (`-lm` for
  # a program that calls the math library itself, as its layers' are).
  # `generated` names the GENERATORS whose C files it compiles too.
  Program = Struct.new(:name, :sources, :uses, :defines, :arguments, :cxx, :full, :alone, :libraries, :generated,
                       keyword_init: true)

  def self.unit(name, *uses, defines: {}, full: false, alone: false, generated: [])
    Program.new(name: name, sources: ["tests/unit/#{name}.c"], uses: uses, defines: defines, full: full, alone: alone,
                generated: generated)
  end

  ECMASCRIPT = %w[datamodel_ecmascript quickjs].freeze
  # The C library functions QuickJS calls, in the ECMAScript library:
  # allocation (malloc_usable_size, which glibc and musl both have;
  # libSystem's malloc_size on macOS), strings and numbers, the clock and
  # local time for Date, stdio for its debugging dumps, and the math
  # library, which glibc keeps in libm: a program links -lm (ADR 0001,
  # decision 20). The datamodel itself adds strncmp: a module's name
  # against the hash of the image it loads from.
  ECMASCRIPT_LIBC = %w[abort acos acosh asin asinh atan atan2 atanh calloc cbrt ceil clock_gettime cos cosh exp expm1
                       floor fmod fprintf fputc free frexp fwrite gettimeofday hypot localtime_r log log10 log1p log2
                       malloc memchr memmove modf pow printf realloc round scalbn sin sinh snprintf sscanf strchr
                       strcmp strlen strncmp strrchr strstr strtod tan tanh trunc vsnprintf].freeze
  PROGRAMS = [
    unit('test_base', 'base'),
    unit('test_status', 'base'),
    unit('test_cli_arguments', 'cli'),
    unit('test_cli_report', 'cli'),
    # The schema checker against the generator's fixture cases.
    unit('test_schema_check', 'tool', generated: %w[schema_fixtures]),
    # Numbers' text as doubles against tests/json/numbers (--full: more round
    # trips, and parse-number-fxx-test-data once `mise run json:corpus`
    # fetched it).
    unit('test_cli_decimal', 'cli', full: true,
                                    defines: { 'TA_JSON_NUMBERS' => ROOT.join('tests/json/numbers'),
                                               'TA_JSON_NUMBERS_CORPUS' => BUILD.join('parse-number-fxx-test-data') }),
    unit('test_cli_json', 'cli', defines: { 'TA_VALUES' => SUITE.join('suites/protocol/values.txt'),
                                            'TA_JSON_VALUES' => ROOT.join('tests/json/values.txt') }),
    unit('test_cli_rpc', 'cli'),
    unit('test_diagram', 'svg'),
    unit('test_analysis', 'analysis', 'compile'),
    unit('test_table', 'base'),
    unit('test_session_map', 'host'),
    unit('test_growable_arena', 'base'),
    unit('test_headers', 'base'),
    Program.new(name: 'test_headers_cxx', sources: %w[tests/unit/test_headers.cpp], uses: %w[base], cxx: true),
    unit('test_image', 'compile'),
    unit('test_compile', 'compile'),
    # Runs the tinyactors program the build made beside it.
    unit('test_tool', 'host', 'runtime', 'compile', *ECMASCRIPT, defines: { 'TA_TEST_TEMPORARY_DIRECTORY' => :scratch,
                                                       'TA_TEST_PROGRAMS' => :programs,
                                                       'TA_TEST_DIAGRAMS' => :diagrams,
                                                       'TA_TEST_TRANSCRIPTS' => :transcripts,
                                                       'TA_TEST_REPOSITORY' => :repository }),
    # tinyactors run in this process, its allocator refusing at each count.
    unit('test_run_memory', 'tool', defines: { 'TA_TEST_TRANSCRIPTS' => :transcripts }),
    unit('test_compile_scale', 'compile', alone: true), # compile times at n and 8n
    unit('test_core', 'core', 'compile', 'test_datamodel', *ECMASCRIPT),
    unit('test_system', 'system', 'compile', 'test_datamodel'),
    unit('test_tracing', 'system', 'compile', 'test_datamodel'),
    unit('test_scenarios', 'system', 'compile', 'test_datamodel'),
    unit('test_runtime', 'runtime', 'test_datamodel', defines: { 'TA_TEST_TEMPORARY_DIRECTORY' => :scratch }),
    unit('test_send_growth', 'runtime', *ECMASCRIPT, defines: { 'TA_TEST_TEMPORARY_DIRECTORY' => :scratch }),
    unit('test_datamodel_ecmascript', 'system', 'compile', *ECMASCRIPT,
         defines: { 'TA_VALUES' => SUITE.join('suites/protocol/values.txt') }),
    unit('test_e2e', 'runtime', 'test_datamodel', defines: { 'TA_TEST_TEMPORARY_DIRECTORY' => :scratch }),
    unit('test_hibernate', 'system', 'compile', 'test_datamodel', *ECMASCRIPT),
    unit('test_migrate', 'system', 'compile', 'test_datamodel', *ECMASCRIPT),
    unit('test_durable', 'host', 'runtime', 'compile', *ECMASCRIPT),
    unit('test_host', 'host', 'runtime', 'compile', *ECMASCRIPT),
    # The host's memory: accounting, a fixed arena, and refusals (--full: each
    # allocation of the workload refused in turn).
    unit('test_host_memory', 'host', 'compile', *ECMASCRIPT, full: true),
    unit('test_address', 'base'),
    unit('test_journal', 'base'),
    unit('test_cbor', 'base'),
    unit('test_host_inputs', 'host', 'runtime', 'compile', *ECMASCRIPT),
    unit('test_host_datamodels', 'host', 'runtime', 'compile', *ECMASCRIPT),
    # Modules of an "ecmascript" chart: loaded at attach from the image, shared, refused by name.
    unit('test_modules', 'host', 'runtime', 'compile', *ECMASCRIPT),
    # Pools filled during a run by actors' own sends: grown between runs, never a crash.
    unit('test_host_growth', 'host', 'runtime', 'compile', *ECMASCRIPT),
    # Strings past TA_SYSTEM_MAX_STRING: refused at the input, error.execution in a chart.
    unit('test_host_strings', 'host', 'runtime', 'compile', *ECMASCRIPT),
    unit('test_host_guard', 'host', 'runtime', 'compile', *ECMASCRIPT),
    unit('test_host_telemetry', 'host', 'runtime', 'compile', *ECMASCRIPT),
    unit('test_host_definitions', 'host', 'runtime', 'compile', *ECMASCRIPT),
    unit('test_host_request', 'host', 'runtime', 'compile', *ECMASCRIPT),
    unit('test_host_effects', 'host', 'runtime', 'compile', *ECMASCRIPT),
    unit('test_remote', 'host', 'runtime', 'compile', *ECMASCRIPT),
    unit('test_otlp', 'otlp', 'system', 'compile', *ECMASCRIPT),
    unit('test_trace', 'trace'),
    # The torture chamber's event loop; it calls ceil, from the math library.
    Program.new(name: 'test_torture_loop', sources: %w[tests/unit/test_torture_loop.c tools/torture/loop.c], uses: [],
                defines: {}, libraries: %w[-lm])
  ].freeze

  # Programs that are built but run by their own tasks.
  TOOLS = [
    # The C reference implementation of the conformance suite's driver
    # protocol (../tinyactors-test/docs/driver.md); `mise run conform` runs
    # the suite against it.
    Program.new(name: 'ta-conform', uses: %w[host runtime compile basic_http test_datamodel] + ECMASCRIPT,
                sources: %w[conform.c datamodel.c vectors.c scenario.c w3c.c].map { |s| "tools/conform/#{s}" },
                defines: {}),
    # The tinyactors command (docs/cli.md): the tool layer's commands over
    # the platform file, the only one of it that uses the C library.
    # A development build says which commit it is (a release's says the library's version).
    Program.new(name: 'tinyactors', uses: %w[tool], sources: %w[tools/tinyactors/platform.c],
                defines: { 'TA_TOOL_VERSION' => :version }),
    # The torture chamber's host (tools/torture/README.md).
    Program.new(name: 'torture-bench', uses: %w[host runtime compile otlp] + ECMASCRIPT,
                sources: %w[bench.c net.c loop.c].map { |s| "tools/torture/#{s}" },
                defines: { 'BENCH_SOURCE_DIR' => ROOT.join('tools/torture'), 'BENCH_WEB_DIR' => ROOT.join('web/torture'),
                           'BENCH_REPO_DIR' => ROOT }),
    # What each capacity adds to a segment's region, by ta_system_layout;
    # `mise run layout` checks it against the types' debug information.
    Program.new(name: 'ta-layout', uses: %w[system compile], sources: %w[tools/layout/layout.c], defines: {}),
    # What sessions add to the "ecmascript" datamodel's heap and tables;
    # `mise run layout` checks it against quickjs's types.
    Program.new(name: 'ta-layout-quickjs', uses: %w[system compile] + ECMASCRIPT, sources: %w[tools/layout/quickjs.c],
                defines: {}),
    # What each host operation costs at a population, counted by callgrind
    # for the scaling gate (tools/scale/README.md, `mise run scale`).
    Program.new(name: 'ta-scale', uses: %w[host runtime compile], sources: %w[tools/scale/scale.c], defines: {})
  ].freeze

  WARNINGS = %w[-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion -Wcast-align
                -fno-strict-aliasing -Werror].freeze
  C_WARNINGS = %w[-std=c11 -Wstrict-prototypes -Wmissing-prototypes].freeze
  INCLUDES = ['-Iinclude', '-Isrc', '-Itests', '-isystem', 'third_party/quickjs-ng'].freeze
  # Without the host's C library headers: clang's own stdint.h and stddef.h
  # remain, and anything else fails to compile, on every host.
  FREESTANDING = %w[-ffreestanding -nostdlibinc -fno-builtin-malloc].freeze

  # How a build compiles: `dev` is what the tests run (sanitizers, debug
  # assertions), `release` what the tools and benchmarks run. The sanitizer
  # build is -O1, as sanitizers are usually run: fast enough for the whole
  # suite, and frames stay close to a release build's.
  VARIANTS = {
    'dev' => { flags: %w[-g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all -DTA_DEBUG],
               link: %w[-fsanitize=address,undefined] },
    'release' => { flags: %w[-O2 -DNDEBUG], link: [] },
    # The release build with debug information, macros included: `mise run
    # layout` reads the region's types and constants from its DWARF.
    'debuginfo' => { flags: %w[-O2 -DNDEBUG -g -fdebug-macro], link: [] },
    # As the bindings compile core's amalgamation (-O2, no NDEBUG, so
    # quickjs keeps its ENABLE_DUMPS fields), with debug information:
    # `mise run layout` reads quickjs's types from it and measures its heap.
    'bindings' => { flags: %w[-O2 -g -fdebug-macro], link: [] },
    # The test programs as WebAssembly (wasm32-wasi, the pinned zig), run
    # under wasmtime (mise run check:wasm).
    'wasi' => { flags: %w[-Os], link: [], wasi: true }
  }.freeze


  module_function

  def variant(name)
    VARIANTS.fetch(name) { abort "unknown build #{name.inspect}: #{VARIANTS.keys.join(', ')}" }
  end

  # What the build compiles for: this machine or wasm32-wasi.
  def target(variant_name)
    variant(variant_name)[:wasi] ? Toolchain::Target.zig('wasm32-wasi') : Toolchain::Target.host
  end

  def directory(variant_name) = BUILD.join(variant_name)

  def archive_path(variant_name, layer) = directory(variant_name).join("lib/libtinyactors_#{layer}.a")

  def program_path(variant_name, program) = directory(variant_name).join("bin/#{program}")

  # The layers `uses` needs, each before the layers it uses, as a static link
  # wants them.
  def link_order(uses)
    ordered = []
    visit = lambda do |name|
      return if ordered.include?(name)

      LAYERS.fetch(name).uses.each { |used| visit.call(used) }
      ordered << name
    end
    uses.each { |name| visit.call(name) }
    ordered.reverse
  end

  def compile_command(variant_name, layer: nil, cxx: false, defines: {}, generated: layer&.generated)
    # C++ is only the check that the public headers are valid C++: it links
    # no C++ library, so it leaves out UBSan's vptr check, which needs one.
    flags = layer&.flags || [*WARNINGS, *(cxx ? %w[-x c++ -std=c++17 -fno-sanitize=vptr] : C_WARNINGS)]
    flags = [*flags, *FREESTANDING] if layer&.freestanding
    [*target(variant_name).compile_command, *flags, *variant(variant_name)[:flags], *INCLUDES,
     *generated_includes(variant_name, generated || []), *defines.map { |key, value| "-D#{key}=\"#{value}\"" }]
  end

  # ---- generated sources ------------------------------------------------------------

  GENERATING = Mutex.new

  def generated_directory(variant_name, name)
    directory(variant_name).join('generated', GENERATORS.fetch(name).directory)
  end

  # Runs generator `name` for the build when an input changed since it last
  # wrote its files, or one of them is missing; the directory it writes.
  def generate(variant_name, name)
    generator = GENERATORS.fetch(name)
    out = generated_directory(variant_name, name)
    inputs = generator.inputs.flat_map { |pattern| Dir[ROOT.join(pattern).to_s] }.select { |path| File.file?(path) }
    key = Cache.digest(inputs.sort.map { |path| Pathname.new(path) })
    stamp = out.join(".#{name}.inputs")
    GENERATING.synchronize do
      next if stamp.file? && stamp.read == key && generator.sources.all? { |source| out.join(source).file? }

      FileUtils.mkdir_p(out)
      begin
        generator.run.call(out)
      rescue StandardError => e
        abort "generate #{name}: #{e.message}"
      end
      stamp.write(key)
    end
    out
  end

  # The C files generators `names` write for the build (generating them),
  # relative to ROOT as the layers' sources are.
  def generated_sources(variant_name, names)
    names.flat_map do |name|
      out = generate(variant_name, name)
      GENERATORS.fetch(name).sources.map { |source| out.join(source).relative_path_from(ROOT).to_s }
    end
  end

  # What a compile of generators `names`' files, or of a file that includes
  # their headers, adds to the include path.
  def generated_includes(variant_name, names)
    names.flat_map do |name|
      ["-I#{generated_directory(variant_name, name).relative_path_from(ROOT)}",
       *GENERATORS.fetch(name).includes.map { |include| "-I#{include}" }]
    end.uniq
  end

  # A layer's sources, the generated ones included.
  def layer_sources(variant_name, layer) = layer.sources + generated_sources(variant_name, layer.generated || [])

  def compile(command, source, object)
    outcome, output = Cache.compile(command, source, object)
    if outcome == :failed
      puts (command + ['-c', source.to_s]).shelljoin
      abort output
    end
    print output
    outcome
  end

  # Compiles every layer of the build into its archive, `jobs` at a time.
  def build_layers(variant_name, layers = LAYERS.keys)
    target = target(variant_name)
    objects_root = directory(variant_name).join('objects')
    work = layers.flat_map do |name|
      layer = LAYERS.fetch(name)
      command = compile_command(variant_name, layer: layer)
      layer_sources(variant_name, layer).map do |source|
        [name, command, source, objects_root.join(name, "#{File.basename(source, '.c')}.o")]
      end
    end
    in_parallel(work) { |_name, command, source, object| compile(command, source, object) }
    layers.each do |name|
      objects = work.select { |entry| entry.first == name }.map { |entry| entry.last.to_s }
      target.archive(objects, into: archive_path(variant_name, name).to_s)
    end
  end

  # HEAD's development version (Release.dev_version), as `mise run release
  # --dev` would publish it.
  def development_version
    require 'release'
    Release.dev_version('tinyactors-core/')
  end

  # Builds `program` against the build's archives.
  def build_program(variant_name, program)
    target = target(variant_name)
    scratch = directory(variant_name).join('scratch', program.name)
    places = { scratch: -> { scratch }, programs: -> { directory(variant_name).join('bin') },
               version: -> { development_version }, diagrams: -> { ROOT.join('tests', 'diagram') },
               transcripts: -> { ROOT.join('tests', 'run') },
               repository: -> { ROOT.join('..') } }
    defines = (program.defines || {}).transform_values { |value| places.key?(value) ? places[value].call : value }
    # It reads the generated headers of the layers it links, and compiles
    # its own generated sources.
    headers = [*link_order(program.uses).flat_map { |name| LAYERS.fetch(name).generated || [] },
               *program.generated].uniq
    command = compile_command(variant_name, cxx: program.cxx, defines: defines, generated: headers)
    sources = program.sources + generated_sources(variant_name, program.generated || [])
    objects = sources.map do |source|
      object = directory(variant_name).join('objects', program.name, "#{File.basename(source).sub(/\.c(pp)?\z/, '')}.o")
      compile(command, source, object)
      object.to_s
    end
    order = link_order(program.uses)
    archives = order.map { |name| archive_path(variant_name, name).to_s }
    libraries = (order.flat_map { |name| LAYERS.fetch(name).libraries || [] } + (program.libraries || [])).uniq
    link = [*objects, *archives, *libraries, *variant(variant_name)[:link]]
    target.program(link, into: program_path(variant_name, program.name).to_s)
  end

  # Runs the block for each item on a thread per CPU; the block's own
  # commands run as child processes, so the threads only wait.
  def in_parallel(items, jobs: Etc.nprocessors)
    queue = Queue.new
    items.each { |item| queue << item }
    failure = nil
    Array.new([jobs, items.size].min) do
      Thread.new do
        while (item = (queue.pop(true) rescue nil))
          begin
            yield item
          rescue SystemExit, StandardError => e
            failure ||= e
          end
        end
      end
    end.each(&:join)
    raise failure if failure
  end

  def run(*command, chdir: ROOT, env: {})
    pid = Process.spawn(env, *command.map(&:to_s), chdir: chdir.to_s)
    _pid, status = Process.wait2(pid)
    exit(status.exitstatus || 1) unless status.success?
  end
end
