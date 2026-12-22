# frozen_string_literal: true

# Shared helpers for tinyscript-napi's build, lint, test, pack, and release tasks.
# Builds the native Node-API addon (build/tinyscript.node with Toolchain::Target.host)
# and both zero-import WebAssembly modules (wasm/tinyscript.wasm and
# wasm/tinyscript-runtime.wasm with Toolchain::Target.release('wasm32-freestanding')).
require 'c_release'
require 'digest'
require 'etc'
require 'fileutils'
require 'open3'
require 'pathname'
require 'toolchain'

module TinyscriptNAPI
  ROOT = Pathname.new(__dir__).parent.expand_path
  REPO = ROOT.parent
  TINYSCRIPT = REPO.join('tinyscript')
  TINYPARSE = REPO.join('tinyparse')
  BUILD = ROOT.join('build')
  ADDON = BUILD.join('tinyscript.node')
  WASM_DIR = ROOT.join('wasm')
  WASM = WASM_DIR.join('tinyscript.wasm')
  RUNTIME_WASM = WASM_DIR.join('tinyscript-runtime.wasm')
  MAPPING = ROOT.join('docs/api-map.md')
  RUNTIMES = %w[node bun].freeze

  # Objects belonging solely to the compiler; omitted from tinyscript-runtime.wasm
  # (mirrors tinyscript/mise/lib/tinyscript/build.rb's COMPILE_NAMES).
  COMPILE_NAMES = %w[binding code commonjs compiler discovery emit emit-bc estree hints imports ir ir-opt
                     ir-check ir-wasm literal place protocol resolve shadow source].freeze

  ADDON_FLAGS = %w[-std=c11 -Wall -Wextra -Werror -Wconversion -Wshadow -DNAPI_VERSION=8].freeze
  OPTIMIZE = %w[-O2 -fPIC].freeze

  module_function

  def run(*command, chdir: ROOT, env: {})
    pid = Process.spawn(env, *command.map(&:to_s), chdir: chdir.to_s)
    _pid, status = Process.wait2(pid)
    exit(status.exitstatus || 1) unless status.success?
  end

  def pinned(program)
    path = IO.popen(['mise', 'which', program], chdir: ROOT.to_s, err: File::NULL, &:read).strip
    abort "#{program} is not installed: run `mise install` in #{ROOT}" if path.empty?
    path
  end

  def node_headers = Pathname.new(pinned('node')).dirname.parent.join('include/node')

  def jobs
    Integer(ENV.fetch('JOBS', [Etc.nprocessors / 2, 1].max))
  end

  def addon_sources = ROOT.glob('src/*.c').sort
  def wasm_sources = WASM_DIR.glob('src/*.c').sort

  # Ensures tinyscript's generated headers, builtins-bc.inc, javascript-parser.c,
  # typescript-parser.c, and generate-parser are up to date.
  def ensure_tinyscript_generated!
    run('mise', 'run', 'build', 'library', chdir: TINYSCRIPT)
  end

  def parallel_compile(units, target:)
    stale = units.select do |source, object, _includes, flags, headers|
      stamp = object.sub_ext('.digest')
      digest = Digest::SHA256.hexdigest([
        target.name,
        flags.join(' '),
        *[source, *headers].map { |path| File.file?(path) ? Digest::SHA256.file(path).hexdigest : 'missing' }
      ].join("\n"))
      next false if object.file? && stamp.file? && stamp.read == digest

      true
    end
    return if stale.empty?

    queue = Queue.new
    stale.each { |unit| queue << unit }
    queue.close
    failures = Queue.new
    Array.new([jobs, stale.size].min) do
      Thread.new do
        while (unit = queue.pop)
          source, object, includes, flags, headers = unit
          begin
            FileUtils.mkdir_p(object.dirname)
            target.compile(source.to_s, into: object.to_s, includes: includes.map(&:to_s), flags: flags)
            digest = Digest::SHA256.hexdigest([
              target.name,
              flags.join(' '),
              *[source, *headers].map { |path| File.file?(path) ? Digest::SHA256.file(path).hexdigest : 'missing' }
            ].join("\n"))
            object.sub_ext('.digest').write(digest)
          rescue StandardError => e
            failures << "#{source}: #{e.message}"
          end
        end
      end
    end.each(&:join)
    abort "build: compilation failed:\n#{failures.pop}" unless failures.empty?
  end

  # Builds build/tinyscript.node for this host using Toolchain::Target.host.
  def build_host_addon
    ts = TINYSCRIPT
    tp = TINYPARSE
    gen = ts.join('build')
    work = BUILD.join('host-objects')
    FileUtils.mkdir_p(work)

    own_includes = [ts.join('include'), ts.join('src'), gen, tp.join('include')]
    parse_includes = [tp.join('src'), *own_includes]
    addon_includes = [ROOT.join('src'), ts.join('include'), node_headers]

    lib_flags = %w[-std=c11 -ffreestanding -fno-builtin] + OPTIMIZE
    addon_flags = ADDON_FLAGS + OPTIMIZE

    ts_headers = Dir[ts.join('include/*.h').to_s, ts.join('src/*.h').to_s, gen.join('*.h').to_s, gen.join('*.inc').to_s].sort
    tp_headers = Dir[tp.join('include/*.h').to_s, tp.join('src/*.h').to_s].sort
    addon_headers = Dir[ROOT.join('src/*.h').to_s, ts.join('include/tinyscript.h').to_s].sort

    ts_sources = Dir[ts.join('src/*.c').to_s].sort
    tp_sources = Dir[tp.join('src/*.c').to_s].sort.reject { |f| File.basename(f) == 'cli.c' }

    units = [
      *ts_sources.map { |f| [f, work.join("ts-#{File.basename(f, '.c')}.o"), own_includes, lib_flags, ts_headers] },
      *tp_sources.map { |f| [f, work.join("tp-#{File.basename(f, '.c')}.o"), parse_includes, lib_flags, tp_headers] },
      [gen.join('javascript-parser.c').to_s, work.join('gen-javascript-parser.o'), parse_includes, lib_flags, tp_headers],
      [gen.join('typescript-parser.c').to_s, work.join('gen-typescript-parser.o'), parse_includes, lib_flags, tp_headers],
      *addon_sources.map { |f| [f.to_s, work.join("addon-#{f.basename('.c')}.o"), addon_includes, addon_flags, addon_headers] }
    ]

    host = Toolchain::Target.host
    parallel_compile(units, target: host)
    objects = units.map { |unit| unit[1].to_s }
    host.plugin(objects, into: ADDON.to_s)
    puts format('build: %s (%.1f KiB)', ADDON.relative_path_from(ROOT), ADDON.size / 1024.0)
    ADDON
  end

  # Builds wasm/tinyscript.wasm and wasm/tinyscript-runtime.wasm with zero imports.
  def build_wasm
    ts = TINYSCRIPT
    tp = TINYPARSE
    gen = ts.join('build')
    work = BUILD.join('wasm-objects')
    FileUtils.mkdir_p(work)

    # Emit the TypeScript scheme table for wasm32 (tools/wasm-runtime/typescript-vm.c).
    ts_schemes = work.join('typescript-grammar.c')
    grammar_inputs = [
      gen.join('generate-parser'),
      tp.join('grammars/std/javascript/grammar.scm'),
      tp.join('grammars/std/typescript/grammar.scm'),
      ts.join('grammar/typescript.scm')
    ]
    if !ts_schemes.file? || grammar_inputs.any? { |f| f.mtime > ts_schemes.mtime }
      schemes_out, status = Open3.capture2e(
        gen.join('generate-parser').to_s, '--schemes',
        tp.join('grammars/std/javascript/grammar.scm').to_s,
        tp.join('grammars/std/typescript/grammar.scm').to_s,
        ts.join('grammar/typescript.scm').to_s
      )
      abort "build: generate-parser --schemes failed:\n#{schemes_out}" unless status.success?
      ts_schemes.write(schemes_out)
    end

    target = Toolchain::Target.release('wasm32-freestanding')
    own_includes = [ts.join('include'), ts.join('src'), gen, tp.join('include')]
    parse_includes = [tp.join('src'), *own_includes]
    js_includes = [WASM_DIR.join('src'), ts.join('include')]

    base_flags = %w[-std=c11 -g0 -ffreestanding -fno-builtin -mbulk-memory -ffunction-sections -fdata-sections]
    strict_flags = [*base_flags, '-Wall', '-Wextra', '-Werror', '-Wconversion', '-Wshadow', '-Wpedantic']
    parser_flags = ['-isystem', ts.join('tools/wasm-runtime/include').to_s, *base_flags]

    js_headers = Dir[WASM_DIR.join('src/*.h').to_s].sort
    ts_headers = Dir[ts.join('include/*.h').to_s, ts.join('src/*.h').to_s, gen.join('*.h').to_s, gen.join('*.inc').to_s].sort
    tp_headers = Dir[tp.join('include/*.h').to_s, tp.join('src/*.h').to_s].sort

    ts_sources = Dir[ts.join('src/*.c').to_s].sort
    tp_sources = Dir[tp.join('src/*.c').to_s].sort.reject { |f| File.basename(f) == 'cli.c' }

    units = [
      *ts_sources.map { |f| [f, work.join("ts-#{File.basename(f, '.c')}.o"), own_includes, base_flags, ts_headers] },
      *tp_sources.map { |f| [f, work.join("tp-#{File.basename(f, '.c')}.o"), parse_includes, base_flags, tp_headers] },
      [gen.join('javascript-parser.c').to_s, work.join('gen-javascript-parser.o'), parse_includes, parser_flags, tp_headers],
      [ts_schemes.to_s, work.join('gen-typescript-grammar.o'), own_includes, base_flags, []],
      [ts.join('tools/wasm-runtime/typescript-vm.c').to_s, work.join('gen-typescript-vm.o'), own_includes, strict_flags, tp_headers],
      [ts.join('tools/wasm-runtime/no-compiler.c').to_s, work.join('rt-no-compiler.o'), own_includes, strict_flags, ts_headers],
      [WASM_DIR.join('src/js.c').to_s, work.join('pkg-js.o'), js_includes, strict_flags, js_headers + [ts.join('include/tinyscript.h').to_s]],
      [WASM_DIR.join('src/compile.c').to_s, work.join('pkg-compile.o'), js_includes, strict_flags, js_headers + [ts.join('include/tinyscript.h').to_s]],
      [WASM_DIR.join('src/no-compile.c').to_s, work.join('pkg-no-compile.o'), js_includes, strict_flags, js_headers + [ts.join('include/tinyscript.h').to_s]]
    ]

    parallel_compile(units, target: target)

    exports = %w[wasm/src/js.c wasm/src/compile.c].flat_map do |rel|
      ROOT.join(rel).read.scan(/^TS_JS\s[^{;]*?\b(ts_js_\w+)\s*\(/).flatten
    end.uniq.sort

    link_flags = %w[-Wl,--gc-sections -Wl,--strip-all -Wl,-z,stack-size=1048576]

    full_ts_objects = ts_sources.map { |f| work.join("ts-#{File.basename(f, '.c')}.o") }
    tp_objects = tp_sources.map { |f| work.join("tp-#{File.basename(f, '.c')}.o") }
    full_objects = [
      *full_ts_objects,
      *tp_objects,
      work.join('gen-javascript-parser.o'),
      work.join('gen-typescript-grammar.o'),
      work.join('gen-typescript-vm.o'),
      work.join('pkg-js.o'),
      work.join('pkg-compile.o')
    ]

    runtime_ts_objects = ts_sources.reject do |f|
      base = File.basename(f, '.c')
      COMPILE_NAMES.include?(base) || base.start_with?('lower-tree')
    end.map { |f| work.join("ts-#{File.basename(f, '.c')}.o") }

    runtime_objects = [
      *runtime_ts_objects,
      work.join('rt-no-compiler.o'),
      work.join('pkg-js.o'),
      work.join('pkg-no-compile.o')
    ]

    [
      [WASM, full_objects],
      [RUNTIME_WASM, runtime_objects]
    ].each do |wasm_path, objects|
      target.wasm_module(objects.map(&:to_s), into: wasm_path.to_s, exports: exports, flags: link_flags)
      imports, exported = CRelease.wasm_interface(wasm_path)
      unless imports.empty?
        abort "build: #{wasm_path.basename} imports #{imports.map { |i| i.first(2).join('.') }.join(', ')} (must import nothing)"
      end
      puts format('build: %s (%.1f KiB, %d exports, zero imports)',
                  wasm_path.relative_path_from(ROOT),
                  wasm_path.size / 1024.0,
                  exported.size)
    end
  end
end
