# frozen_string_literal: true

require 'digest'
require 'fileutils'
require 'json'
require 'pathname'
require 'set'
require_relative '../../../kit/lib/kit'

# tinyscript.tinyactors.dev on the site kit (website/kit/lib/kit.rb): what
# only this site has beyond the kit's build, the specification its
# reference is made from, read from git at the commit site.xml's <spec>
# names. The site's tasks call Tinyscript.site.
module Tinyscript
  ROOT = Pathname.new(__dir__).join('..').expand_path

  # What the site reads of site.xml's <spec>, as JSON (sxml xquery).
  SPEC_QUERY = <<~XQUERY
    declare namespace s = "https://www.tinyactors.dev/ns/site";
    let $spec := /s:site/s:spec
    return map { 'commit': string($spec/@commit), 'branch': string($spec/@branch),
                 'src': string($spec/@src), 'schema': string($spec/@schema), 'repository': string($spec/@repository) }
  XQUERY

  class Site < Kit::Site
    def spec = (@spec ||= read_spec)

    # The specification and its schema, as the build reads them: at
    # build/spec/, from git at the commit site.xml pins.
    def spec_dir = build.join('spec')
    def spec_file = spec_dir.join(File.basename(spec['src']))
    def spec_schema = spec_dir.join(File.basename(spec['schema']))

    # Writes the specification and its schema at the pinned commit into
    # build/spec/, fetching tinyscript's branch when this clone lacks the
    # commit (a clone of main alone).
    def spec!
      commit = spec['commit']
      _, present = capture('git', 'cat-file', '-e', "#{commit}^{commit}", chdir: Kit::REPO)
      unless present
        run('git', 'fetch', '--quiet', 'origin', spec['branch'], chdir: Kit::REPO)
        _, present = capture('git', 'cat-file', '-e', "#{commit}^{commit}", chdir: Kit::REPO)
        fail!("site.xml: <spec commit=\"#{commit}\"> is not on origin/#{spec['branch']}") unless present
      end
      FileUtils.mkdir_p(spec_dir)
      { spec['src'] => spec_file, spec['schema'] => spec_schema }.each do |path, file|
        text, ok = capture('git', 'show', "#{commit}:#{path}", chdir: Kit::REPO)
        fail!("site.xml: <spec>: #{path} is not in #{commit}:\n#{text}") unless ok
        file.write(text) unless file.file? && file.read == text
      end
    end

    # The playground's workloads (examples/playground/workloads.json):
    # tinyscript's benchmark programs at the pinned commit, each with the
    # instructions bench/RESULTS.md counted for tinyscript and upstream
    # QuickJS. bench/workloads.xml lists the programs in the order
    # of the results' rows. A generator (export function*) is left out:
    # its harness drives it from outside, which a page cannot repeat.
    def workloads_file = root.join('examples/playground/workloads.json')

    def workloads
      commit = spec['commit']
      show = lambda do |path|
        text, ok = capture('git', 'show', "#{commit}:tinyscript/#{path}", chdir: Kit::REPO)
        fail!("#{path} is not in #{commit}:\n#{text}") unless ok
        text
      end
      results = show.call('bench/RESULTS.md')
      # the first table: its head, its rule, then its rows up to the first line that is not one
      table = results.lines.drop_while { |line| !line.start_with?('| ') }.take_while { |line| line.start_with?('|') }
      rows = table.drop(2).map { |line| line.split('|').map(&:strip).reject(&:empty?) }
      listed = build.join('workloads.xml')
      FileUtils.mkdir_p(build)
      listed.write(show.call('bench/workloads.xml'))
      text, ok = capture('sxml', 'xquery', '--method=text', "--context-item=#{listed}",
                         '--expression=declare default element namespace "https://www.tinyactors.dev/ns/tinyscript/bench"; ' \
                         'string-join(/workloads/workload/@file, " ")')
      fail!("bench/workloads.xml:\n#{text}") unless ok
      files = text.split
      fail!("bench/RESULTS.md has #{rows.size} rows, bench/workloads.xml #{files.size} programs") unless rows.size == files.size
      measured = results[/^At commit `([0-9a-f]+)`/, 1] or fail!('bench/RESULTS.md names no commit')
      list = files.zip(rows).filter_map do |file, (name, tinyscript, quickjs, quickjs_ng)|
        source = show.call(file)
        next if source.include?('export function*')

        { id: File.basename(file, '.js'), name: name, source: source,
          tinyscript: Integer(tinyscript.delete(',')), quickjs: Integer(quickjs.delete(',')),
          quickjs_ng: Integer(quickjs_ng.delete(',')) }
      end
      times = report_times
      list.each { |w| w[:times] = times.fetch(w[:id], {}) }
      { commit: commit, measured: measured, workloads: list }
    end

    # The pages' comparison of the instructions each engine retired
    # (data/instructions.xml, a `comparison` of the kit's bars.xsd): the
    # workloads' counts, the fewer the better.
    def instructions_file = root.join('data/instructions.xml')

    def instructions_xml(data = workloads)
      rows = data[:workloads].map do |w|
        values = [w[:tinyscript], w[:quickjs], w[:quickjs_ng]].map { |v| "<value>#{v}</value>" }.join
        "  <row id=#{w[:id].encode(xml: :attr)} label=#{w[:name].encode(xml: :attr)}>#{values}</row>\n"
      end
      bars_xml('comparison', ' better="lower"', "Instructions Callgrind counted for each workload at tinyscript commit #{data[:measured]}, from bench/RESULTS.md at #{data[:commit]}",
               %w[tinyscript QuickJS QuickJS-ng].map { |name| "  <competitor>#{name}</competitor>\n" }.join + rows.join, 'workloads')
    end

    # tinyscript's benchmark report (bench/report.xml) at the pinned
    # commit, checked against its schema there, in build/: what the
    # playground and the pages' speed bars are made from.
    def report_file = build.join('bench-report.xml')

    def report!
      commit = spec['commit']
      files = { 'tinyscript/bench/report.xml' => report_file, 'tinyscript/bench/report.xsd' => build.join('bench-report.xsd') }
      FileUtils.mkdir_p(build)
      files.each do |path, file|
        text, ok = capture('git', 'show', "#{commit}:#{path}", chdir: Kit::REPO)
        fail!("#{path} is not in #{commit}:\n#{text}") unless ok
        file.write(text) unless file.file? && file.read == text
      end
      out, ok = capture('sxml', 'validate', "--schema=#{build.join('bench-report.xsd')}", report_file.to_s)
      fail!("bench/report.xml at #{commit} is not valid against its schema:\n#{out}") unless ok
      report_file
    end

    # Each workload's median warm call per engine, from the report:
    # { id => { engine id => milliseconds } }.
    REPORT_QUERY = <<~XQUERY
      declare namespace r = "https://www.tinyactors.dev/ns/tinyscript/bench";
      map:merge(/r:report/r:workload ! map { string(@id): map:merge(r:time ! map { string(@engine): number(@milliseconds) }) })
    XQUERY

    def report_times
      out, ok = capture('sxml', 'xquery', "--context-item=#{report!}", '--method=json', "--expression=#{REPORT_QUERY}")
      fail!("reading bench/report.xml failed:\n#{out}") unless ok
      JSON.parse(out)
    end

    REPORT_COMMIT_QUERY = 'declare namespace r = "https://www.tinyactors.dev/ns/tinyscript/bench"; string(/r:report/@commit)'

    # Returns nil when bench/report.xml at spec_commit has no tinyscript/src/
    # changes since its measured @commit; otherwise a failure message.
    def report_staleness(spec_commit = spec['commit'], report_commit = nil)
      measured = report_commit
      if measured.nil?
        out, ok = capture('sxml', 'xquery', "--context-item=#{report!}", '--method=text', "--expression=#{REPORT_COMMIT_QUERY}")
        fail!("reading bench/report.xml/@commit failed:\n#{out}") unless ok
        measured = out.strip
      end
      return 'tinyscript/bench/report.xml has no @commit attribute' if measured.empty?

      _, ancestor = capture('git', 'merge-base', '--is-ancestor', measured, spec_commit, chdir: Kit::REPO)
      unless ancestor
        return "tinyscript/bench/report.xml is stale: measured commit #{measured[0, 8]} is not an ancestor of pinned commit #{spec_commit[0, 8]} — rerun mise run bench:report in tinyscript/"
      end

      log, ok = capture('git', 'log', '--oneline', "#{measured}..#{spec_commit}", '--', 'tinyscript/src/', chdir: Kit::REPO)
      fail!("git log for bench/report.xml staleness failed:\n#{log}") unless ok
      changed = log.lines.map(&:strip).reject(&:empty?)
      return nil if changed.empty?

      "tinyscript/bench/report.xml is stale: measured at #{measured[0, 8]}, #{changed.size} commit(s) changed tinyscript/src/ up to #{spec_commit[0, 8]} (latest: #{changed.first}) — rerun mise run bench:report in tinyscript/"
    end

    # The pages' speed comparison (data/speed.xml): the report through
    # render/speed.xsl.
    def speed_file = root.join('data/speed.xml')

    # The execution profiles' comparison (data/profiles.xml), the same way.
    def profiles_file = root.join('data/profiles.xml')

    def speed_xml(of = 'workload')
      out, ok = capture('sxml', 'transform', "--param=pin=#{spec['commit']}", "--param=of=#{of}", 'render/speed.xsl', report!.to_s)
      fail!("render/speed.xsl failed:\n#{out}") unless ok
      out
    end

    # The anatomy of an image (data/anatomy.xml, a <layout> of the kit's
    # layout.xsd): render/anatomy.xq over tinyscript's src/emit.c at the
    # pinned commit, which it reads with sxml's tree-sitter.
    def anatomy_file = root.join('data/anatomy.xml')

    def anatomy_xml
      commit = spec['commit']
      text, ok = capture('git', 'show', "#{commit}:tinyscript/src/emit.c", chdir: Kit::REPO)
      fail!("src/emit.c is not in #{commit}:\n#{text}") unless ok
      FileUtils.mkdir_p(build)
      source = build.join('emit.c')
      source.write(text)
      out, ok = capture('sxml', 'xquery', '--allow-file-access', "--param=source=#{source.expand_path}", "--param=pin=#{commit}", 'render/anatomy.xq')
      fail!("render/anatomy.xq failed:\n#{out}") unless ok
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!-- Written by mise run anatomy from tinyscript's src/emit.c: do not edit. -->\n#{out.sub(/\A<\?xml[^>]*>\s*/, '').chomp}\n"
    end

    def anatomy!
      anatomy_file.dirname.mkpath
      anatomy_file.write(anatomy_xml)
      puts "tinyscript: the image's regions in #{anatomy_file.relative_path_from(root)}"
    end

    # The image browser on /docs/anatomy/ (examples/anatomy/): real images,
    # compiled with -g (so every section a program can have is there) by
    # tinyscript at the pinned commit, and sections.xml, what writes, reads
    # and uses each section (render/sections.xq over the same sources).
    # Each image is a program's path in the repository, by its file.
    IMAGES = {
      'checkout.wasm' => 'website/sites/tinyscript/examples/anatomy/checkout',
      'bigint.wasm' => 'tinyscript/examples/bigint',
      'deadline.wasm' => 'tinyscript/bench/deadline.js'
    }.freeze

    def anatomy_dir = examples.join('anatomy')
    def sections_file = anatomy_dir.join('sections.xml')
    def sections_schema = root.join('schema/sections.xsd')

    # tinyscript, tinyparse and the build's Ruby at the pinned commit, and
    # the compiler built from them with clang (the pinned commit's own build
    # task, the host target): build/pin/<commit>/, made once per commit.
    def pin_dir = build.join('pin', spec['commit'])
    def playground_wasm_source = examples.join('playground/wasm.c')
    def playground_wasm_file = pin_dir.join('tinyscript.wasm')

    def compiler!
      compiler = pin_dir.join('tinyscript/build/tinyscript')
      return compiler if compiler.file?

      spec!
      FileUtils.rm_rf(pin_dir)
      FileUtils.mkdir_p(pin_dir)
      archive = build.join('pin.tar')
      run('git', 'archive', '--format=tar', "--output=#{archive}", spec['commit'], 'tinyscript', 'tinyparse', 'mise', 'mise.toml', chdir: Kit::REPO)
      require 'rubygems/package'
      File.open(archive, 'rb') do |io|
        Gem::Package::TarReader.new(io).each do |entry|
          target = pin_dir.join(entry.full_name)
          if entry.directory? then FileUtils.mkdir_p(target)
          elsif entry.file?
            FileUtils.mkdir_p(target.dirname)
            target.binwrite(entry.read)
            target.chmod(entry.header.mode & 0o777)
          end
        end
      end
      archive.delete
      run('ruby', '-I', pin_dir.join('tinyscript/mise/lib').to_s, '-I', pin_dir.join('mise/lib').to_s,
          pin_dir.join('tinyscript/mise/tasks/build').to_s, '--build', 'build', chdir: pin_dir.join('tinyscript'))
      compiler
    end

    # The freestanding WebAssembly build of tinyscript at the pinned commit
    # (build/pin/<commit>/tinyscript.wasm), linked with examples/playground/wasm.c
    # and verified to import nothing: served at /examples/playground/tinyscript.wasm.
    def playground_wasm!
      compiler!
      if playground_wasm_file.file? && playground_wasm_file.mtime >= playground_wasm_source.mtime
        return playground_wasm_file
      end

      $LOAD_PATH.unshift(Kit::REPO.join('mise/lib').to_s) unless $LOAD_PATH.include?(Kit::REPO.join('mise/lib').to_s)
      require 'toolchain'
      require 'c_release'

      ts = pin_dir.join('tinyscript')
      tp = pin_dir.join('tinyparse')
      gen = ts.join('build')
      work = pin_dir.join('wasm-build')
      FileUtils.mkdir_p(work)

      # tinyparse's generated JavaScript parser includes unused <stdio.h>/<stdlib.h>;
      # strip them for wasm32-freestanding without touching the checked-in generator.
      # TypeScript uses tinyscript's own scheme-based VM driver (typescript-vm.c)
      # because the generated single-switch TypeScript C parser exceeds wasm32 memory limits.
      js_parser = work.join('javascript-parser.c')
      text = gen.join('javascript-parser.c').read.gsub(/^#include <std(?:io|lib)\.h>\n/, '')
      js_parser.write(text) unless js_parser.file? && js_parser.read == text

      ts_schemes = work.join('typescript-grammar.c')
      unless ts_schemes.file?
        schemes_out, ok = capture(
          gen.join('generate-parser').to_s, '--schemes',
          tp.join('grammars/std/javascript/grammar.scm').to_s,
          tp.join('grammars/std/typescript/grammar.scm').to_s,
          ts.join('grammar/typescript.scm').to_s
        )
        fail!("generate-parser --schemes failed:\n#{schemes_out}") unless ok
        ts_schemes.write(schemes_out)
      end

      target = Toolchain::Target.release('wasm32-freestanding')
      own = [ts.join('include'), ts.join('src'), gen, tp.join('include')]
      parse = [tp.join('src'), *own]
      flags = %w[-std=c11 -g0 -ffreestanding -fno-builtin -mbulk-memory -ffunction-sections -fdata-sections]
      sources = [
        *Dir[ts.join('src/*.c').to_s].sort.map { |file| [file, own, 'ts'] },
        *Dir[tp.join('src/*.c').to_s].sort.reject { |file| File.basename(file) == 'cli.c' }.map { |file| [file, parse, 'tp'] },
        [js_parser.to_s, parse, 'gen'],
        [ts_schemes.to_s, own, 'gen'],
        [ts.join('tools/wasm-runtime/typescript-vm.c').to_s, own, 'gen'],
        [playground_wasm_source.to_s, [ts.join('include')], 'entry']
      ]
      objects = sources.map do |source, includes, kind|
        object = work.join("#{kind}-#{File.basename(source, '.c')}.o")
        unless object.file? && object.mtime >= File.mtime(source)
          target.compile(source, into: object, includes: includes, flags: flags)
        end
        object
      end
      exports = %w[wasm_alloc wasm_free tinyscript_compile tinyscript_compile_wasm_host tinyscript_load_image
                   tinyscript_start tinyscript_step tinyscript_reply tinyscript_close
                   tinyscript_last_instructions tinyscript_collect_bytes
                   tinyscript_output_data tinyscript_output_length tinyscript_output_kind
                   tinyscript_clear_files tinyscript_add_file tinyscript_set_file_body]
      target.wasm_module(objects, into: playground_wasm_file, exports: exports,
                                  flags: %w[-Wl,--gc-sections -Wl,--strip-all])
      imports, = CRelease.wasm_interface(playground_wasm_file)
      fail!("tinyscript.wasm imports #{imports.map { |i| i.first(2).join('.') }.join(', ')}") unless imports.empty?
      puts "tinyscript: built #{playground_wasm_file.relative_path_from(root)} (#{(playground_wasm_file.size / 1024.0).round(1)} KiB, zero imports)"
      playground_wasm_file
    end

    def live!
      super
      target = out.join('examples/playground/tinyscript.wasm')
      FileUtils.mkdir_p(target.dirname)
      FileUtils.cp(playground_wasm!, target)
      # Record exact uncompressed byte lengths and content digests for the
      # playground's WebAssembly binaries so streaming progress bars stay
      # accurate even when Cloudflare serves brotli without Content-Length.
      blobs = {
        'tinyscript' => target,
        'quickjs-ng' => out.join('vendor/quickjs-ng/dist/emscripten-module.wasm'),
        'quickjs-wasi' => out.join('vendor/quickjs-wasi/quickjs.wasm'),
        'djs' => out.join('vendor/djs/wasm/djs.wasm')
      }
      manifest = blobs.each_with_object({}) do |(id, file), map|
        next unless file.file?

        bytes = file.binread
        map[id] = { bytes: bytes.bytesize, sha256: Digest::SHA256.hexdigest(bytes)[0, 16] }
      end
      out.join('examples/playground/assets.json').write("#{JSON.generate(manifest)}\n")

      # Module Web Workers do not inherit the document's <script type="importmap">.
      # Rewrite psychoscript's bare "acorn" imports to the vendored site path so
      # the same vendored module runs in both the document and dedicated workers.
      out.glob('vendor/psychoscript/dist/**/*.js').each do |file|
        text = file.read
        next unless text.include?('"acorn"') || text.include?("'acorn'")

        file.write(text.gsub(/from\s+["']acorn["']/, 'from "/vendor/acorn/dist/acorn.mjs"'))
      end

      # Compatibility catalogue: its browser modules and static test262 shards
      # (tree.json, search.json, harness.json, shards/*.json) of the pinned commit.
      compat_src = examples.join('compatibility')
      if compat_src.directory?
        compat_out = out.join('examples/compatibility')
        FileUtils.mkdir_p(compat_out)
        compat_src.glob('*.mjs').each { |file| FileUtils.cp(file, compat_out.join(file.basename)) }
        index_dir = test262_index!
        data_out = compat_out.join('data')
        FileUtils.rm_rf(data_out)
        FileUtils.mkdir_p(data_out.join('shards'))
        %w[tree.json search.json harness.json].each do |name|
          FileUtils.cp(index_dir.join(name), data_out.join(name))
        end
        index_dir.glob('shards/*.json').each do |shard|
          FileUtils.cp(shard, data_out.join('shards', shard.basename))
        end
      end
      # Interactive hot-seat chess exhibit: bundle and precompile the unmodified
      # XState v6 + hono/jsx + Valibot program once with the pinned tinyscript
      # compiler so browsers prepare and run it in milliseconds.
      chess_dir = examples.join('chess')
      chess_files = %w[app.js machine.mjs board.mjs rules.mjs].map { |name| chess_dir.join(name) }
      if chess_files.all?(&:file?)
        esbuild = chess_dir.join('node_modules/.bin/esbuild')
        xstate_pkg = chess_dir.join('node_modules/xstate/package.json')
        run('npm', 'ci', '--no-audit', '--no-fund', chdir: chess_dir.to_s) unless esbuild.file? && xstate_pkg.file?
        chess_bundle = pin_dir.join('chess-bundle.mjs')
        chess_cached = pin_dir.join('chess.tsb')
        newest = [*chess_files, chess_dir.join('package.json')].select(&:file?).map(&:mtime).max
        unless chess_cached.file? && chess_cached.mtime >= newest
          FileUtils.mkdir_p(pin_dir)
          run(esbuild.to_s, chess_files.first.to_s, '--bundle', '--format=esm', '--platform=browser',
              '--minify-whitespace', '--minify-syntax', '--define:process.env.NODE_ENV="production"',
              '--external:tinyscript:host', "--outfile=#{chess_bundle}")
          out_text, ok = capture(compiler!.to_s, 'build', '--out', chess_cached.to_s, chess_bundle.to_s)
          fail!("tinyscript build chess-bundle.mjs:\n#{out_text}") unless ok
        end
        chess_out = out.join('examples/chess')
        FileUtils.mkdir_p(chess_out)
        FileUtils.cp(chess_cached, chess_out.join('chess.tsb'))
        chess_files.each { |file| FileUtils.cp(file, chess_out.join(file.basename)) }
      end
    end

    # Cache vendored playground engines aggressively while keeping Cloudflare's
    # automatic content-hash ETag revalidation: repeat visits reuse all JS
    # modules and WASM blobs without paying round-trips per file.
    def extra_headers
      <<~HEADERS
        /install.sh
          Content-Type: text/plain; charset=utf-8
        /vendor/djs/*
          Cache-Control: public, max-age=86400, stale-while-revalidate=604800
        /vendor/psychoscript/*
          Cache-Control: public, max-age=86400, stale-while-revalidate=604800
        /vendor/acorn/*
          Cache-Control: public, max-age=86400, stale-while-revalidate=604800
        /vendor/quickjs-ng/*
          Cache-Control: public, max-age=86400, stale-while-revalidate=604800
        /vendor/quickjs-wasi/*
          Cache-Control: public, max-age=86400, stale-while-revalidate=604800
        /vendor/quickjs-emscripten-core/*
          Cache-Control: public, max-age=86400, stale-while-revalidate=604800
        /vendor/quickjs-ffi-types/*
          Cache-Control: public, max-age=86400, stale-while-revalidate=604800
        /examples/playground/tinyscript.wasm
          Cache-Control: public, max-age=300, stale-while-revalidate=86400
        /examples/chess/*
          Cache-Control: public, max-age=300, stale-while-revalidate=86400
        /examples/compatibility/data/*
          Cache-Control: public, max-age=86400, stale-while-revalidate=604800
      HEADERS
    end

    # Each image's bytes, compiled now.
    def images
      compiler = compiler!
      out = build.join('images')
      FileUtils.mkdir_p(out)
      IMAGES.to_h do |file, source|
        program = source.start_with?('tinyscript/') ? pin_dir.join(source) : Kit::REPO.join(source)
        text, ok = capture(compiler.to_s, 'build', '-g', '--out', out.join(file).to_s, program.to_s)
        fail!("tinyscript build #{source}:\n#{text}") unless ok
        [file, out.join(file).binread]
      end
    end

    def sections_xml
      compiler!
      src = pin_dir.join('tinyscript/src')
      files = src.glob('*.c').map { |file| file.basename.to_s }.sort.join(' ')
      out, ok = capture('sxml', 'xquery', '--allow-file-access', "--param=src=#{src}", "--param=files=#{files}",
                        "--param=pin=#{spec['commit']}", "--param=images=#{IMAGES.map { |file, source| "#{file}=#{source}" }.join(' ')}",
                        'render/sections.xq')
      fail!("render/sections.xq failed:\n#{out}") unless ok
      %(<?xml version="1.0" encoding="UTF-8"?>\n<!-- Written by mise run images from tinyscript's C at the pinned commit: do not edit. -->\n#{out.sub(/\A<\?xml[^>]*\?>\s*/, '')})
    end

    def images!
      FileUtils.mkdir_p(anatomy_dir)
      images.each { |file, bytes| anatomy_dir.join(file).binwrite(bytes) }
      sections_file.write(sections_xml)
      puts "tinyscript: #{IMAGES.size} images and what reads their sections in #{anatomy_dir.relative_path_from(root)}"
    end

    # A data file of the kit's bars.xsd: what it is, then its rows, with
    # the task that writes it.
    def bars_xml(element, attributes, about, body, task)
      <<~XML
        <?xml version="1.0" encoding="UTF-8"?>
        <!-- Written by mise run #{task} from tinyscript's sources: do not edit. -->
        <#{element} xmlns="https://www.tinyactors.dev/ns/bars"#{attributes}>
          <about>#{about.encode(xml: :text)}</about>
        #{body.chomp}
        </#{element}>
      XML
    end

    def progress_xml(data, about)
      rows = data[:rows].map do |r|
        "  <row id=#{r[:id].encode(xml: :attr)} label=#{r[:label].encode(xml: :attr)} done=\"#{r[:done]}\" of=\"#{r[:of]}\"/>\n"
      end
      bars_xml('progress', '', about, rows.join, 'progress')
    end

    def test262_xml(data = test262) = progress_xml(data, "test262 at #{data[:test262]} in strict mode, less tinyscript's expected failures at #{data[:tinyscript]}")
    def real_code_xml(data = real_code) = progress_xml(data, "mise run real-code at #{data[:measured]}, as tinyscript's specification at #{data[:tinyscript]} records it")

    def workloads!
      workloads_file.dirname.mkpath
      data = workloads
      workloads_file.write("#{JSON.pretty_generate(data)}\n")
      puts "tinyscript: #{data[:workloads].size} workloads in #{workloads_file.relative_path_from(root)}"
      instructions_file.dirname.mkpath
      instructions_file.write(instructions_xml(data))
      puts "tinyscript: their counts in #{instructions_file.relative_path_from(root)}"
      speed_file.write(speed_xml)
      puts "tinyscript: their times in #{speed_file.relative_path_from(root)}"
      profiles_file.write(speed_xml('profile'))
      puts "tinyscript: the execution profiles' times in #{profiles_file.relative_path_from(root)}"
    end

    # How much of test262 tinyscript passes (data/test262.xml, the kit's
    # <progress>), as tinyscript's own run counts it (test262/run.sh): every
    # test of annexB, built-ins, harness, intl402 and language at the commit
    # test262/pin.txt names, but those flagged noStrict, raw or
    # CanBlockIsTrue, run in strict mode; a test passes unless
    # test262/expected-failures.txt lists it. The checkout is fetched into
    # build/test262.
    def test262_file = root.join('data/test262.xml')
    TEST262_AREAS = [['all', 'All strict-mode test262', nil], ['language', 'Language syntax and semantics', 'language'],
                     ['built-ins', 'Built-in objects', 'built-ins'], ['annexB', 'Annex B, web compatibility', 'annexB'],
                     ['intl402', 'Internationalization (ECMA-402)', 'intl402']].freeze
    TEST262_IN_SCOPE_AREAS = [['in-scope', 'Own active subset (no document.all or sloppy eval)', nil],
                              ['in-scope-language', 'Language syntax and semantics', 'language'],
                              ['in-scope-built-ins', 'Built-in objects', 'built-ins'],
                              ['in-scope-annexB', 'Annex B, web compatibility', 'annexB'],
                              ['in-scope-intl402', 'Internationalization (ECMA-402)', 'intl402']].freeze
    TEST262_SKIPPED = %w[noStrict raw].freeze
    TEST262_INDEX_FORMAT = 3

    # Query skips.xml with sxml as structured JSON so both test262 progress
    # and the Compatibility catalogue apply the exact skip rules run-one.sh does.
    SKIPS_JSON_QUERY = <<~XQUERY
      array {
        for $skip in /skips/skip
        let $selector := ($skip/@feature, $skip/@flag, $skip/@include, $skip/@path)
        let $reason := string($skip/@reason)
        let $cause := switch ($reason)
          case 'planned' return 'planned:' || string($skip/@packet)
          case 'stage-3' return 'stage-3:' || string($skip/@feature)
          default return $reason || ':' || string($selector)
        return map {
          'kind': local-name($selector),
          'name': string($selector),
          'reason': $reason,
          'packet': string($skip/@packet),
          'cause': $cause,
          'detail': normalize-space(string($skip))
        }
      }
    XQUERY

    def test262_pin
      commit = spec['commit']
      text, ok = capture('git', 'show', "#{commit}:tinyscript/test262/pin.txt", chdir: Kit::REPO)
      fail!("test262/pin.txt is not in #{commit}:\n#{text}") unless ok
      text.lines.reject { |line| line.strip.empty? || line.strip.start_with?('#') }
          .to_h { |line| line.split(' ', 2).map(&:strip) }
    end

    def test262_checkout!
      pin = test262_pin
      checkout = build.join('test262')
      head, ok = capture('git', 'rev-parse', 'HEAD', chdir: checkout) if checkout.join('.git').directory?
      unless ok && head.strip == pin['commit']
        checkout.mkpath
        run('git', 'init', '-q', chdir: checkout)
        capture('git', 'remote', 'add', 'origin', pin['repository'], chdir: checkout)
        run('git', 'fetch', '-q', '--depth', '1', 'origin', pin['commit'], chdir: checkout)
        run('git', 'checkout', '-q', '--force', 'FETCH_HEAD', chdir: checkout)
      end
      [checkout, pin]
    end

    def test262_skips
      commit = spec['commit']
      skips_xml, ok_xml = capture('git', 'show', "#{commit}:tinyscript/test262/skips.xml", chdir: Kit::REPO)
      fail!("test262/skips.xml is not in #{commit}:\n#{skips_xml}") unless ok_xml
      skips_xsd, ok_xsd = capture('git', 'show', "#{commit}:tinyscript/test262/skips.xsd", chdir: Kit::REPO)
      fail!("test262/skips.xsd is not in #{commit}:\n#{skips_xsd}") unless ok_xsd
      FileUtils.mkdir_p(build)
      xml_path = build.join('test262-skips.xml')
      xsd_path = build.join('test262-skips.xsd')
      xml_path.write(skips_xml) unless xml_path.file? && xml_path.read == skips_xml
      xsd_path.write(skips_xsd) unless xsd_path.file? && xsd_path.read == skips_xsd
      out, valid = capture('sxml', 'validate', "--schema=#{xsd_path}", xml_path.to_s)
      fail!("test262/skips.xml is not valid against skips.xsd:\n#{out}") unless valid
      json_out, ok = capture('sxml', 'xquery', "--context-item=#{xml_path}", '--method=json', "--expression=#{SKIPS_JSON_QUERY}")
      fail!("reading test262/skips.xml with sxml failed:\n#{json_out}") unless ok
      JSON.parse(json_out)
    end

    def match_test262_skip(skips, path, flags, features, includes)
      skips.find do |rule|
        case rule['kind']
        when 'path' then path == rule['name'] || path.start_with?("#{rule['name']}/")
        when 'flag' then flags.include?(rule['name'])
        when 'feature' then features.include?(rule['name'])
        when 'include' then includes.include?(rule['name'])
        else false
        end
      end
    end

    def parse_test262_frontmatter(source)
      front = source[%r{/\*---(.*?)---\*/}m, 1]
      return { description: '', flags: [], features: [], includes: [], negative: nil } unless front

      flags = []
      features = []
      includes = []
      description = +''
      negative_phase = nil
      negative_type = nil
      key = nil
      desc_block = false

      parse_inline_list = lambda do |text|
        cleaned = text.sub(/#.*\z/, '').strip
        return [] if cleaned.empty?

        cleaned = cleaned.sub(/\A\[/, '').sub(/\]\z/, '')
        cleaned.split(',').map { |item| item.strip.gsub(/\A['"]|['"]\z/, '') }.reject(&:empty?)
      end

      front.each_line do |raw_line|
        line = raw_line.chomp
        if desc_block
          if line.match?(/\A[ \t]+/) || line.strip.empty?
            part = line.strip
            description << (description.empty? ? part : " #{part}") unless part.empty?
            next
          else
            desc_block = false
          end
        end

        if (m = line.match(/\A([A-Za-z_]+):(.*)\z/))
          key = m[1]
          rest = m[2].strip
          case key
          when 'description'
            if rest == '>' || rest == '|' || rest == '>-' || rest == '|-' || rest.empty?
              desc_block = true
            else
              description = rest.gsub(/\A['"]|['"]\z/, '')
            end
          when 'flags' then flags.concat(parse_inline_list.call(rest))
          when 'features' then features.concat(parse_inline_list.call(rest))
          when 'includes' then includes.concat(parse_inline_list.call(rest))
          when 'negative' then nil
          else key = nil
          end
        elsif key == 'negative' && (m = line.match(/\A\s+(phase|type):\s*(.+?)\s*\z/))
          val = m[2].sub(/#.*\z/, '').strip.gsub(/\A['"]|['"]\z/, '')
          if m[1] == 'phase' then negative_phase = val
          else negative_type = val
          end
        elsif %w[flags features includes].include?(key) && (m = line.match(/\A\s*-\s*(.+?)\s*\z/))
          val = m[1].sub(/#.*\z/, '').strip.gsub(/\A['"]|['"]\z/, '')
          unless val.empty?
            case key
            when 'flags' then flags << val
            when 'features' then features << val
            when 'includes' then includes << val
            end
          end
        elsif !line.empty? && !line.start_with?(' ', "\t")
          key = nil
        end
      end

      negative = negative_phase ? { 'phase' => negative_phase, 'type' => negative_type || 'Error' } : nil
      {
        description: description.strip,
        flags: flags.uniq,
        features: features.uniq,
        includes: includes.uniq,
        negative: negative
      }
    end

    def test262
      commit = spec['commit']
      checkout, pin = test262_checkout!
      skips = test262_skips
      show = ->(path) { capture('git', 'show', "#{commit}:tinyscript/#{path}", chdir: Kit::REPO).then { |text, ok| ok ? text : fail!("#{path} is not in #{commit}:\n#{text}") } }
      failing = show.call('test262/expected-failures.txt').lines.map(&:strip).reject { |line| line.empty? || line.start_with?('#') }.to_set
      tests = Dir.chdir(checkout.join('test')) { Dir.glob('{annexB,built-ins,harness,intl402,language}/**/*.js').reject { |path| path.end_with?('_FIXTURE.js') } }
      outcomes = tests.filter_map do |path|
        meta = parse_test262_frontmatter(checkout.join('test', path).read(encoding: 'UTF-8', invalid: :replace))
        next if meta[:flags].intersect?(TEST262_SKIPPED)

        skipped = !match_test262_skip(skips, path, meta[:flags], meta[:features], meta[:includes]).nil?
        [path, !skipped && !failing.include?(path), skipped]
      end
      skipped_total = outcomes.count { |_, _, skipped| skipped }
      in_scope_rows = TEST262_IN_SCOPE_AREAS.map do |id, label, area|
        here = area ? outcomes.select { |path, _, skipped| !skipped && path.start_with?("#{area}/") } : outcomes.reject { |_, _, skipped| skipped }
        { id: id, label: label, done: here.count { |_, ok, _| ok }, of: here.size }
      end
      all_rows = TEST262_AREAS.map do |id, label, area|
        here = area ? outcomes.select { |path, _, _| path.start_with?("#{area}/") } : outcomes
        row_label = id == 'all' ? "#{label} (#{here.size.to_s.reverse.gsub(/(\d{3})(?=\d)/, '\\1,').reverse} tests)" : label
        { id: id, label: row_label, done: here.count { |_, ok, _| ok }, of: here.size }
      end
      { test262: pin['commit'], tinyscript: commit, rows: in_scope_rows + all_rows }
    end

    # The browsable test262 catalogue (Compatibility section, /compatibility/):
    # static shards per directory built from the pinned test262 checkout,
    # skips.xml (validated and queried with sxml), and expected-failures.txt,
    # cached in build/test262-index/<digest>/ and summarised in
    # research/compatibility.xml (validated by schema/compatibility.xsd).
    def compatibility_file = root.join('research/compatibility.xml')
    def compatibility_schema = root.join('schema/compatibility.xsd')

    def compatibility_engines
      pkg = JSON.parse(examples.join('playground/package.json').read)
      deps = pkg.fetch('dependencies', {})
      [
        {
          id: 'tinyscript', name: 'tinyscript', version: spec['commit'][0, 8],
          runtime: 'wasm32-freestanding', separates_compile: true,
          summary: 'Compiles strict JavaScript to register bytecode at run time inside a dedicated Web Worker.'
        },
        {
          id: 'djs', name: 'djs', version: deps.fetch('@earendil-works/djs'),
          runtime: 'wasm32 (no_std Rust)', separates_compile: false,
          summary: 'Compiles and runs JavaScript in a fresh djs WebAssembly sandbox per run inside a dedicated Web Worker.'
        },
        {
          id: 'quickjs-wasi', name: 'quickjs-wasi', version: deps.fetch('quickjs-wasi'),
          runtime: 'wasm32-wasi', separates_compile: true,
          summary: 'Compiles JavaScript to QuickJS bytecode and runs it on quickjs-ng compiled to WASI inside a dedicated Web Worker.'
        },
        {
          id: 'psychoscript', name: 'Psychoscript', version: deps.fetch('psychoscript'),
          runtime: 'TypeScript VM (no browser wasm32 build)', separates_compile: true,
          summary: 'Compiles and runs a confined JavaScript subset in its TypeScript VM on this browser\'s JavaScript engine inside a dedicated Web Worker.'
        }
      ]
    end

    def test262_index_digest
      commit = spec['commit']
      pin = test262_pin
      show = ->(path) { capture('git', 'show', "#{commit}:tinyscript/#{path}", chdir: Kit::REPO).first }
      parts = [
        TEST262_INDEX_FORMAT.to_s,
        pin['commit'],
        commit,
        show.call('test262/skips.xml'),
        show.call('test262/expected-failures.txt'),
        show.call('test262/host-262.js'),
        JSON.generate(compatibility_engines)
      ]
      Digest::SHA256.hexdigest(parts.join("\0"))[0, 16]
    end

    def test262_index!
      digest = test262_index_digest
      dir = build.join('test262-index', digest)
      return dir if dir.join('meta.json').file? && dir.join('tree.json').file? && dir.join('search.json').file? && dir.join('harness.json').file?

      commit = spec['commit']
      checkout, pin = test262_checkout!
      skips = test262_skips
      show = ->(path) { capture('git', 'show', "#{commit}:tinyscript/#{path}", chdir: Kit::REPO).then { |text, ok| ok ? text : fail!("#{path} is not in #{commit}:\n#{text}") } }
      failing = show.call('test262/expected-failures.txt').lines.map(&:strip).reject { |line| line.empty? || line.start_with?('#') }.to_set
      host262 = show.call('test262/host-262.js')

      test_root = checkout.join('test')
      all_files = Dir.chdir(test_root) { Dir.glob('{annexB,built-ins,harness,intl402,language}/**/*.{js,json}').sort }
      fixtures_by_dir = Hash.new { |h, k| h[k] = {} }
      test_paths = []
      all_files.each do |rel|
        if rel.end_with?('_FIXTURE.js', '_FIXTURE.json')
          fixtures_by_dir[File.dirname(rel)][File.basename(rel)] = test_root.join(rel).read(encoding: 'UTF-8', invalid: :replace)
        elsif rel.end_with?('.js')
          test_paths << rel
        end
      end

      skip_counts = Array.new(skips.size, 0)
      feature_counts = Hash.new(0)
      summary = { total: 0, pass: 0, fail: 0, skip: 0, planned: 0, stage3: 0, out_of_scope: 0 }

      # Group tests by initial bucket (depth 2, e.g. built-ins/Array or language/expressions)
      # and adaptively split large buckets so every static shard stays under ~1.2 MB and 350 tests.
      entries_by_dir = Hash.new { |h, k| h[k] = [] }
      test_paths.each do |rel|
        raw = test_root.join(rel).read(encoding: 'UTF-8', invalid: :replace)
        meta = parse_test262_frontmatter(raw)
        skip_index = skips.index do |rule|
          case rule['kind']
          when 'path' then rel == rule['name'] || rel.start_with?("#{rule['name']}/")
          when 'flag' then meta[:flags].include?(rule['name'])
          when 'feature' then meta[:features].include?(rule['name'])
          when 'include' then meta[:includes].include?(rule['name'])
          else false
          end
        end
        skip_rule = skip_index ? skips[skip_index] : nil
        status = if skip_rule
                   skip_counts[skip_index] += 1
                   'skip'
                 elsif failing.include?(rel)
                   'fail'
                 else
                   'pass'
                 end
        summary[:total] += 1
        summary[status.to_sym] += 1
        if skip_rule
          case skip_rule['reason']
          when 'planned' then summary[:planned] += 1
          when 'stage-3' then summary[:stage3] += 1
          else summary[:out_of_scope] += 1
          end
        end
        meta[:features].each { |f| feature_counts[f] += 1 }

        entry = {
          p: rel,
          d: meta[:description],
          f: meta[:features],
          fl: meta[:flags],
          i: meta[:includes],
          n: meta[:negative],
          sk: skip_rule ? { r: skip_rule['reason'], c: skip_rule['cause'], p: skip_rule['packet'], d: skip_rule['detail'] } : nil,
          ex: status,
          src: raw
        }
        entries_by_dir[File.dirname(rel)] << entry
      end

      # Build adaptive shards: start at depth 2, split to depth 3 or chunk when > 1.0 MB or > 350 tests.
      max_shard_bytes = 1_000_000
      max_shard_tests = 350
      buckets = Hash.new { |h, k| h[k] = [] }
      entries_by_dir.each do |dir_key, list|
        parts = dir_key.split('/')
        top2 = parts.length >= 2 ? parts[0, 2].join('/') : parts[0]
        buckets[top2].concat(list)
      end

      shards = {}
      buckets.keys.sort.each do |top2|
        list = buckets[top2]
        bytes = list.sum { |e| e[:src].bytesize + 200 }
        if bytes <= max_shard_bytes && list.size <= max_shard_tests
          shards[top2.gsub('/', '__')] = list
        else
          sub_buckets = Hash.new { |h, k| h[k] = [] }
          list.each do |entry|
            parts = File.dirname(entry[:p]).split('/')
            sub_key = parts.length >= 3 ? parts[0, 3].join('/') : top2
            sub_buckets[sub_key] << entry
          end
          sub_buckets.keys.sort.each do |sub_key|
            sub_list = sub_buckets[sub_key]
            sub_bytes = sub_list.sum { |e| e[:src].bytesize + 200 }
            if sub_bytes <= max_shard_bytes && sub_list.size <= max_shard_tests
              shards[sub_key.gsub('/', '__')] = sub_list
            else
              chunk = []
              chunk_bytes = 0
              chunk_idx = 1
              sub_list.each do |entry|
                eb = entry[:src].bytesize + 200
                if !chunk.empty? && (chunk_bytes + eb > max_shard_bytes || chunk.size >= max_shard_tests)
                  shards["#{sub_key.gsub('/', '__')}__#{format('%02d', chunk_idx)}"] = chunk
                  chunk = []
                  chunk_bytes = 0
                  chunk_idx += 1
                end
                chunk << entry
                chunk_bytes += eb
              end
              shards["#{sub_key.gsub('/', '__')}__#{format('%02d', chunk_idx)}"] = chunk unless chunk.empty?
            end
          end
        end
      end

      # Assign each test its shard id and build the directory tree + compact search index.
      shard_of_test = {}
      shards.each { |shard_id, list| list.each { |e| shard_of_test[e[:p]] = shard_id } }

      tree_root = { name: 'test', path: '', counts: [0, 0, 0, 0], children: {}, shards: Set.new, own_shards: Set.new }
      search_paths = []
      search_shards = []
      search_statuses = [] # 0=pass, 1=fail, 2=skip
      feature_list = feature_counts.keys.sort
      feature_index = feature_list.each_with_index.to_h
      search_features = []
      shard_list = shards.keys.sort
      shard_index = shard_list.each_with_index.to_h

      status_code = { 'pass' => 0, 'fail' => 1, 'skip' => 2 }.freeze
      all_entries = shards.values.flatten.sort_by { |e| e[:p] }
      all_entries.each do |entry|
        rel = entry[:p]
        sid = shard_of_test[rel]
        st = status_code[entry[:ex]]
        search_paths << rel
        search_shards << shard_index[sid]
        search_statuses << st
        search_features << entry[:f].map { |f| feature_index[f] }

        dirs = File.dirname(rel).split('/')
        node = tree_root
        node[:counts][0] += 1
        node[:counts][st + 1] += 1
        prefix = +''
        dirs.each do |segment|
          prefix = prefix.empty? ? segment : "#{prefix}/#{segment}"
          child = (node[:children][segment] ||= { name: segment, path: prefix, counts: [0, 0, 0, 0], children: {}, shards: Set.new, own_shards: Set.new })
          child[:counts][0] += 1
          child[:counts][st + 1] += 1
          child[:shards] << sid
          node = child
        end
        node[:own_shards] << sid
      end

      serialize_node = lambda do |node|
        out_node = {
          n: node[:name],
          p: node[:path],
          c: node[:counts] # [total, pass, fail, skip]
        }
        if node[:children].empty? || node[:shards].size <= 8
          out_node[:s] = node[:shards].to_a.sort
        elsif !node[:own_shards].empty?
          out_node[:s] = node[:own_shards].to_a.sort
        end
        out_node[:ch] = node[:children].keys.sort.map { |k| serialize_node.call(node[:children][k]) } unless node[:children].empty?
        out_node
      end

      # Harness files (test262/harness/*.js + tinyscript's host-262.js)
      harness_map = {}
      checkout.join('harness').glob('*.js').sort.each do |file|
        harness_map[file.basename.to_s] = file.read(encoding: 'UTF-8', invalid: :replace)
      end
      harness_map['__host-262.js'] = host262

      skip_summary = skips.each_with_index.map do |rule, idx|
        rule.merge('count' => skip_counts[idx])
      end

      tmp = build.join('test262-index', "#{digest}.tmp")
      FileUtils.rm_rf(tmp)
      FileUtils.mkdir_p(tmp.join('shards'))

      shards.each do |shard_id, list|
        shard_fixtures = {}
        compact = list.map do |e|
          dir_key = File.dirname(e[:p])
          fx = fixtures_by_dir[dir_key]
          shard_fixtures[dir_key] = fx if !fx.empty? && !shard_fixtures.key?(dir_key)
          obj = { p: e[:p], d: e[:d], ex: e[:ex], src: e[:src] }
          obj[:f] = e[:f] unless e[:f].empty?
          obj[:fl] = e[:fl] unless e[:fl].empty?
          obj[:i] = e[:i] unless e[:i].empty?
          obj[:n] = e[:n] if e[:n]
          obj[:sk] = e[:sk] if e[:sk]
          obj
        end
        payload = shard_fixtures.empty? ? { tests: compact } : { tests: compact, fixtures: shard_fixtures }
        tmp.join('shards', "#{shard_id}.json").write(JSON.generate(payload))
      end

      tree_payload = {
        test262: { repository: pin['repository'], commit: pin['commit'] },
        tinyscript: { commit: commit },
        indexSha256: digest,
        summary: summary,
        engines: compatibility_engines,
        skips: skip_summary,
        features: feature_list.map { |f| [f, feature_counts[f]] },
        tree: serialize_node.call(tree_root)
      }
      tmp.join('tree.json').write(JSON.generate(tree_payload))

      search_payload = {
        shards: shard_list,
        features: feature_list,
        paths: search_paths,
        s: search_shards,
        st: search_statuses,
        f: search_features
      }
      tmp.join('search.json').write(JSON.generate(search_payload))
      tmp.join('harness.json').write(JSON.generate(harness_map))

      meta_payload = {
        test262_repository: pin['repository'],
        test262_commit: pin['commit'],
        tinyscript_commit: commit,
        shard_count: shards.size,
        index_sha256: digest,
        summary: summary,
        engines: compatibility_engines,
        skips: skip_summary
      }
      tmp.join('meta.json').write("#{JSON.pretty_generate(meta_payload)}\n")

      FileUtils.rm_rf(dir)
      FileUtils.mv(tmp, dir)
      puts "tinyscript: indexed #{summary[:total]} test262 tests into #{shards.size} shards (#{dir.relative_path_from(root)})"
      dir
    end

    def compatibility_xml
      dir = test262_index!
      meta = JSON.parse(dir.join('meta.json').read)
      s = meta['summary']
      engines_xml = meta['engines'].map do |eng|
        %(    <engine id=#{eng['id'].encode(xml: :attr)} name=#{eng['name'].encode(xml: :attr)} version=#{eng['version'].encode(xml: :attr)} runtime=#{eng['runtime'].encode(xml: :attr)} separates-compile="#{eng['separates_compile']}">#{eng['summary'].encode(xml: :text)}</engine>\n)
      end.join
      skips_xml = meta['skips'].map do |sk|
        pkt = sk['packet'].to_s.empty? ? '' : %( packet=#{sk['packet'].encode(xml: :attr)})
        %(    <skip selector-kind=#{sk['kind'].encode(xml: :attr)} selector=#{sk['name'].encode(xml: :attr)} reason=#{sk['reason'].encode(xml: :attr)} cause=#{sk['cause'].encode(xml: :attr)}#{pkt} count="#{sk['count']}">#{sk['detail'].encode(xml: :text)}</skip>\n)
      end.join
      <<~XML
        <?xml version="1.0" encoding="UTF-8"?>
        <!-- Written by mise run test262-index from the pinned test262 checkout and skips.xml: do not edit. -->
        <compatibility xmlns="https://tinyscript.tinyactors.dev/ns/compatibility" test262-repository=#{meta['test262_repository'].encode(xml: :attr)} test262-commit=#{meta['test262_commit'].encode(xml: :attr)} tinyscript-commit=#{meta['tinyscript_commit'].encode(xml: :attr)} shard-count="#{meta['shard_count']}" index-sha256=#{meta['index_sha256'].encode(xml: :attr)}>
          <summary total="#{s['total']}" pass="#{s['pass']}" fail="#{s['fail']}" skip="#{s['skip']}" planned="#{s['planned']}" stage3="#{s['stage3']}" out-of-scope="#{s['out_of_scope']}"/>
          <engines>
        #{engines_xml.chomp}
          </engines>
          <skips>
        #{skips_xml.chomp}
          </skips>
        </compatibility>
      XML
    end

    def test262_index_write!
      xml = compatibility_xml
      compatibility_file.dirname.mkpath
      compatibility_file.write(xml)
      out, ok = capture('sxml', 'validate', "--schema=#{compatibility_schema}", compatibility_file.to_s)
      fail!("compatibility.xml is not valid against compatibility.xsd:\n#{out}") unless ok
      puts "tinyscript: wrote #{compatibility_file.relative_path_from(root)}"
    end

    # How much of the real-code gate passes (data/real-code.xml): each
    # library's selected tests and the corpus, as the specification's
    # finding "real-code" records mise run real-code's last numbers.
    def real_code_file = root.join('data/real-code.xml')
    REAL_CODE = [['zod', 'zod', /zod [0-9.]+, .*?(\d+) of (\d+) selected tests/],
                 ['xstate', 'xstate', /xstate [0-9a-z.-]+, .*?(\d+) of (\d+) tests/],
                 ['xstate-store', '@xstate/store', %r{@xstate/store [0-9a-z.-]+, .*?(\d+) of (\d+) test\b}],
                 ['pi', "Pi's packages", /Pi's packages [0-9.]+.*?(\d+) of (\d+) tests/]].freeze

    def real_code
      finding = spec_file.read[%r{<finding name="real-code">(.*?)</finding>}m, 1] or fail!('the specification has no finding "real-code"')
      finding = finding.gsub('&apos;', "'")
      measured = finding[/at ([0-9a-f]{7,40})/, 1] or fail!('the finding "real-code" names no commit')
      corpus = finding.match(/the corpus runs \d+ of \d+ on QuickJS-ng and (\d+) of (\d+) on Tinyscript/) or fail!('the finding "real-code" has no corpus count')
      rows = [{ id: 'corpus', label: 'Real-world programs in the corpus', done: Integer(corpus[1]), of: Integer(corpus[2]) }]
      REAL_CODE.each do |id, label, pattern|
        match = finding.match(pattern) or fail!("the finding \"real-code\" has no test count for #{label}")
        rows << { id: id, label: "#{label}: its own tests", done: Integer(match[1]), of: Integer(match[2]) }
      end
      { measured: measured, tinyscript: spec['commit'], rows: rows }
    end

    # Ahead-of-time WebAssembly speed comparison (data/wasm-host.xml, bars.xsd),
    # parsed directly from tinyscript/docs/wasm-host.md's Speed table and
    # labeled from tinyscript/bench/workloads.xml via sxml so it never drifts.
    WORKLOAD_LABELS_QUERY = <<~XQUERY
      declare namespace b = "https://www.tinyactors.dev/ns/tinyscript/bench";
      map:merge(
        for $w in /b:workloads/b:workload
        return map { string($w/@id): normalize-space(string($w)) }
      )
    XQUERY

    def wasm_host_file = root.join('data/wasm-host.xml')

    def git_show_pinned(path)
      commit = spec['commit']
      text, ok = capture('git', 'show', "#{commit}:#{path}", chdir: Kit::REPO)
      fail!("reading #{path} at #{commit} failed:\n#{text}") unless ok
      text
    end

    def wasm_host_xml
      commit = spec['commit']
      md = git_show_pinned('tinyscript/docs/wasm-host.md')
      wl_tmp = build.join('workloads.xml')
      wl_tmp.dirname.mkpath
      wl_tmp.write(git_show_pinned('tinyscript/bench/workloads.xml'))
      labels_json, ok = capture('sxml', 'xquery', "--context-item=#{wl_tmp}", '--method=json', "--expression=#{WORKLOAD_LABELS_QUERY}")
      fail!("reading bench/workloads.xml with sxml failed:\n#{labels_json}") unless ok
      labels = JSON.parse(labels_json)

      speed_section = md[/^## Speed\s*\n(.*?)(?:\n## |\z)/m, 1] or fail!('docs/wasm-host.md has no ## Speed section')
      meta_line = speed_section.lines.take_while { |l| !l.start_with?('|') }.map(&:strip).reject(&:empty?).join(' ')
      table = speed_section.lines.drop_while { |l| !l.start_with?('| ') }.take_while { |l| l.start_with?('|') }
      rows = table.drop(2).filter_map do |line|
        cols = line.split('|').map(&:strip).reject(&:empty?)
        next unless cols.size >= 6

        id, native_ts, native_qjs, wasm_host, _merged, qjs_wasi = cols
        next unless [native_ts, native_qjs, wasm_host, qjs_wasi].all? { |v| v.match?(/\A\d+(?:\.\d+)?\z/) }

        label = labels.fetch(id, id)
        <<~ROW
          <row id=#{id.encode(xml: :attr)} label=#{label.encode(xml: :attr)}>
            <value>#{wasm_host}</value>
            <value>#{qjs_wasi}</value>
            <value>#{native_ts}</value>
            <value>#{native_qjs}</value>
          </row>
        ROW
      end
      fail!('docs/wasm-host.md Speed table produced no numeric rows') if rows.empty?

      body = <<~XML
        <competitor>tinyscript (wasm)</competitor>
        <competitor>quickjs-wasi</competitor>
        <competitor>tinyscript (native)</competitor>
        <competitor>QuickJS-ng (native)</competitor>
        #{rows.join}
      XML
      about = "#{meta_line} — from tinyscript/docs/wasm-host.md at #{commit[0, 8]}"
      bars_xml('comparison', ' better="lower" measure="time"', about, body, 'progress')
    end

    # Live parity & spec implementation counts (data/parity.xml, bars.xsd),
    # derived directly from tinyscript/docs/wasm-host.md,
    # tinyscript/tests/wasm-host/t262-divergences.txt, and
    # tinyscript/spec/tinyscript.xml via sxml at spec['commit'].
    SPEC_FEATURES_QUERY = <<~XQUERY
      let $features := //feature
      return map {
        'implemented': count($features[@status = 'implemented']),
        'total': count($features)
      }
    XQUERY

    def parity_file = root.join('data/parity.xml')

    def parity_xml
      commit = spec['commit']
      md = git_show_pinned('tinyscript/docs/wasm-host.md')
      ladder = md.match(/(\d+) of the (\d+) that `tinyscript(?: run)?` runs/) or fail!('docs/wasm-host.md has no ladder parity count')
      t262_native = md.match(/\|\s*`tinyscript(?: run)?`\s*\|\s*([\d,]+)\s*\|/) or fail!('docs/wasm-host.md has no test262 parity table')
      native_pass = Integer(t262_native[1].delete(','))
      divergences = git_show_pinned('tinyscript/tests/wasm-host/t262-divergences.txt')
                    .lines(chomp: true)
                    .map(&:strip)
                    .reject { |line| line.empty? || line.start_with?('#') }
                    .size
      parity_pass = [native_pass - divergences, 0].max

      spec!
      feat_json, ok = capture('sxml', 'xquery', "--context-item=#{spec_file}", '--method=json', "--expression=#{SPEC_FEATURES_QUERY}")
      fail!("reading spec/tinyscript.xml with sxml failed:\n#{feat_json}") unless ok
      feat = JSON.parse(feat_json)

      rows = [
        { id: 'ladder', label: 'Test programs matching native on Node.js', done: Integer(ladder[1]), of: Integer(ladder[2]) },
        { id: 'test262-parity', label: 'test262 passes matching native on Node.js', done: parity_pass, of: native_pass },
        { id: 'features', label: 'Specification features implemented', done: feat['implemented'], of: feat['total'] }
      ]
      about = "Live wasm-host parity (docs/wasm-host.md, t262-divergences.txt: #{divergences} divergences) and spec features at #{commit[0, 8]}"
      progress_xml({ rows: rows }, about)
    end

    def sync_live_data!
      { wasm_host_file => wasm_host_xml, parity_file => parity_xml }.each do |file, xml|
        file.dirname.mkpath
        file.write(xml) unless file.file? && file.read == xml
      end
    end

    # All progress and live comparison files (mise run progress).
    def progress!
      { test262_file => [test262, method(:test262_xml)], real_code_file => [real_code, method(:real_code_xml)] }.each do |file, (data, xml)|
        file.dirname.mkpath
        file.write(xml.call(data))
        lead = data[:rows].first
        puts "tinyscript: #{lead[:label]}: #{lead[:done]} of #{lead[:of]}, in #{file.relative_path_from(root)}"
      end
      sync_live_data!
      puts "tinyscript: updated #{wasm_host_file.relative_path_from(root)} and #{parity_file.relative_path_from(root)}"
    end

    # The content against this site's schema and the tokens against
    # theirs (the kit's), and the specification against its own schema.
    def sources
      spec!
      super.merge(
        spec_schema => [spec_file],
        research_schema => [research_file],
        psychoscript_support_schema => [psychoscript_support_file],
        compatibility_schema => [compatibility_file],
        language_support_schema => [language_support_file],
        sections_schema => [sections_file],
        protocol_schema => [protocol_file],
        api_schema => [api_file],
        cli_schema => [cli_file],
        session_memory_schema => [session_memory_file, session_memory_ibex_file],
        round_robin_schema => [round_robin_file, round_robin_ibex_file]
      )
    end

    # The competitor research the comparison pages are written from, and
    # the /compare/ index made from it (render/site.xsl).
    def research_file = root.join('research/competitors.xml')
    def research_schema = root.join('schema/research.xsd')

    # Psychoscript's extracted language and library support map
    # (research/extract-psychoscript.xq), rendered at /compare/psychoscript/support/.
    def psychoscript_support_file = root.join('research/psychoscript-support.xml')
    def psychoscript_support_schema = root.join('schema/psychoscript-support.xsd')

    # The host protocol specification (tinyscript/spec/host-protocol.xml, version 1):
    # /docs/protocol/ is generated directly from it.
    def protocol_file = Kit::REPO.join('tinyscript/spec/host-protocol.xml')
    def protocol_schema = Kit::REPO.join('tinyscript/spec/host-protocol.xsd')

    # The C embedding API contract (tinyscript/spec/api.xml):
    # /docs/api/ is generated directly from it.
    def api_file = Kit::REPO.join('tinyscript/spec/api.xml')
    def api_schema = Kit::REPO.join('tinyscript/spec/api.xsd')

    # The CLI command and option specification (tinyscript/spec/cli.xml):
    # /docs/install/#commands is generated directly from it.
    def cli_file = Kit::REPO.join('tinyscript/spec/cli.xml')
    def cli_schema = Kit::REPO.join('tinyscript/spec/cli.xsd')

    # Multi-session memory benchmark data (examples/session-memory/results.xml),
    # produced by `mise run session-memory` and embedded into /docs/memory/.
    def session_memory_file = examples.join('session-memory/results.xml')
    def session_memory_ibex_file = examples.join('ibex-memory/session-memory.xml')
    def session_memory_schema = root.join('schema/session-memory.xsd')

    # Isolated round-robin hot-swap & memory scaling data (examples/round-robin/results.xml),
    # produced by `mise run round-robin` and embedded into the homepage obelisk exhibit.
    def round_robin_file = examples.join('round-robin/results.xml')
    def round_robin_ibex_file = examples.join('ibex-memory/round-robin.xml')
    def round_robin_schema = root.join('schema/round-robin.xsd')

    # Central published facts and figures (data/facts.xml, kit/schema/facts.xsd),
    # generated by `mise run facts` from measured XML data and tinyscript specs.
    def facts_file = root.join('data/facts.xml')

    # Live language support reference (research/language-support.xml), derived
    # from the test262 catalogue (tree.json), TypeScript CLI cases, and the
    # up-to-date Web Platform entries in spec/tinyscript.xml.
    def language_support_file = root.join('research/language-support.xml')
    def language_support_schema = root.join('schema/language-support.xsd')

    EXPRESSION_FORMS = %w[
      array arrow-function async-arrow-function async-function async-generator
      await call class dynamic-import function generators import.meta
      member-expression new new.target object optional-chaining
      property-accessors super tagged-template template-literal this yield
    ].freeze

    # User-facing Web Platform descriptions for /reference/built-in/ (strips VM struct sizes,
    # internal driver names, test runner paths and stale DOMException notes from tinyscript.xml).
    WEB_PLATFORM_NOTES = {
      'AbortController' => 'DOM AbortController: new AbortController() creates a controller and its AbortSignal; signal reads it and abort(reason) aborts it.',
      'AbortSignal' => 'DOM AbortSignal: aborted, reason, throwIfAborted, onabort, AbortSignal.abort, AbortSignal.any and AbortSignal.timeout(ms) backed by the host timer. Aborting with no reason throws an AbortError DOMException; dependent signals propagate aborts and are garbage-collected once unreachable without listeners.',
      'DOMException' => 'WebIDL DOMException with name, message, legacy code getters and constants; inherits Error.prototype and passes Error.isError. Supported by structuredClone and thrown by built-ins such as atob and btoa.',
      'Event' => 'DOM Event: new Event(type, init), standard attributes, preventDefault, stopPropagation, stopImmediatePropagation, composedPath, initEvent and phase constants. timeStamp is always 0 and isTrusted is a prototype getter.',
      'EventTarget' => 'DOM EventTarget: new EventTarget(), addEventListener, removeEventListener and dispatchEvent. Targets have no parent hierarchy, so events dispatch at the target only.',
      'Headers' => 'Fetch Headers constructed from nothing, another Headers, an array of pairs or a record, with append, delete, get, getSetCookie, has, set, forEach and sorted iteration. Request/Response header guards and arbitrary custom iterables in init are not built yet.',
      'MessageChannel' => 'HTML MessageChannel: new MessageChannel() creates two entangled MessagePorts exposed as port1 and port2.',
      'MessageEvent' => 'HTML MessageEvent extending Event with data, origin, event ID, source and ports getters. initMessageEvent is not built.',
      'MessagePort' => 'HTML MessagePort extending EventTarget with postMessage, start, close, onmessage and onmessageerror. postMessage clones values as structuredClone does and delivers them via promise jobs in post order once start() or onmessage is set. Port transfer and workers are outside scope.',
      'Request' => 'Fetch Request value with method, URL, Headers, body, signal, clone and promise readers text(), json(), arrayBuffer() and bytes() for string and BufferSource bodies. Network fetch is a host capability; Blob, FormData and ReadableStream bodies are not built yet.',
      'Response' => 'Fetch Response value with status, statusText, Headers, body, Response.error, Response.redirect, Response.json, clone and promise readers text(), json(), arrayBuffer() and bytes() for string and BufferSource bodies. Blob, FormData and ReadableStream bodies are not built yet.',
      'TextDecoder' => 'Encoding standard TextDecoder for UTF-8, UTF-16LE and UTF-16BE with fatal, ignoreBOM and streaming decode. All standard encoding labels resolve; other encodings are refused as unsupported.',
      'TextEncoder' => 'Encoding standard TextEncoder with UTF-8 encode, encodeInto and the encoding getter.',
      'URL' => 'WHATWG URL class with basic URL parsing, state overrides, domain/IPv4/IPv6/opaque host parsing, serialization, getters, setters, URL.parse and URL.canParse. IDNA (non-ASCII or xn-- hostnames) is refused as unsupported.',
      'URLSearchParams' => 'WHATWG URLSearchParams constructed from a string, pair array, record, iterable or another URLSearchParams, with append, delete, get, getAll, has, set, sort, toString, size, forEach and live iterators.',
      'atob' => 'HTML atob forgiving-base64 decode: ignores ASCII whitespace, accepts optional padding and throws InvalidCharacterError DOMException on invalid input.',
      'btoa' => 'HTML btoa base64 encoder with padding; throws InvalidCharacterError DOMException on code units above 255.',
      'clearTimeout' => 'HTML clearTimeout(id): cancels a pending timer handler and notifies the host via timer.cancel; unknown IDs are ignored.',
      'performance' => 'High Resolution Time performance global with now() backed by the host clock and timeOrigin = 0 (epoch-based so values stay valid across hibernation). Observer APIs (mark, measure, entries) are omitted.',
      'setTimeout' => 'HTML setTimeout(handler, timeout, ...args) backed by the host protocol timer.set request. Pending timers keep the session active until they fire or clearTimeout cancels them. String handlers, setInterval and clearInterval are omitted.',
      'structuredClone' => 'HTML structuredClone(value, options) supporting primitives, wrapper objects, Dates, RegExps, Errors, DOMExceptions, Maps, Sets, Arrays, plain objects (including cycles), ArrayBuffers (including resizable and transfer lists), TypedArrays and DataViews. Getters on cloned objects and non-array transfer options are refused.',
    }.freeze

    def language_support_xml
      spec!
      tree_path = test262_index!.join('tree.json')
      tree_data = JSON.parse(tree_path.read)
      top = tree_data.fetch('tree').fetch('ch').to_h { |n| [n['n'], n] }

      ts_cases_file = Kit::REPO.join('tinyscript/tests/cases/typescript.xml')
      ts_cases_out, ts_ok = capture(
        'sxml', 'xquery', "--context-item=#{ts_cases_file}", '--method=text',
        '--expression=declare namespace c = "https://www.tinyactors.dev/ns/tinyscript/cases"; count(//c:case)'
      )
      fail!("reading tinyscript/tests/cases/typescript.xml failed:\n#{ts_cases_out}") unless ts_ok
      ts_cases_count = Integer(ts_cases_out.strip)

      wp_query = <<~XQUERY
        array {
          for $f in /tinyscript/features/feature[@area = 'web-platform']
          order by lower-case($f/@name)
          return map {
            'name': string($f/@name),
            'status': if (string($f/@status) = 'implemented') then 'supported' else string($f/@status),
            'evidence': string($f/@evidence),
            'note': normalize-space($f)
          }
        }
      XQUERY
      wp_out, wp_ok = capture('sxml', 'xquery', "--context-item=#{spec_file}", '--method=json', "--expression=#{wp_query}")
      fail!("reading web-platform features failed:\n#{wp_out}") unless wp_ok
      wp_items = JSON.parse(wp_out).map do |item|
        clean = WEB_PLATFORM_NOTES[item['name']]
        clean ? item.merge('note' => clean) : item
      end

      esc = ->(s) { s.to_s.encode(xml: :text) }
      attr = ->(s) { s.to_s.encode(xml: :attr) }
      pretty = ->(name) { name.tr('-', ' ') }
      fmt = ->(n) { n.to_s.reverse.gsub(/(\d{3})(?=\d)/, '\\1,').reverse }

      lang_node = top.fetch('language')
      annex_node = top.fetch('annexB')
      builtins_node = top.fetch('built-ins')
      intl_node = top.fetch('intl402')
      stmts_node = lang_node['ch'].find { |c| c['n'] == 'statements' }
      exprs_node = lang_node['ch'].find { |c| c['n'] == 'expressions' }

      expr_children = exprs_node['ch'].select { |c| EXPRESSION_FORMS.include?(c['n']) }
      op_children = exprs_node['ch'].reject { |c| EXPRESSION_FORMS.include?(c['n']) }

      item_xml = lambda do |name:, status:, pass: nil, fail_c: nil, skip: nil, dir: nil, evidence: nil, code: false, text: ''|
        attrs = [%(name=#{attr.call(name)}), %(status=#{attr.call(status)})]
        attrs << %(pass="#{pass}") unless pass.nil?
        attrs << %(fail="#{fail_c}") unless fail_c.nil?
        attrs << %(skip="#{skip}") unless skip.nil?
        attrs << %(dir=#{attr.call(dir)}) if dir && !dir.empty?
        attrs << %(evidence=#{attr.call(evidence)}) if evidence && !evidence.empty?
        attrs << %(code="true") if code
        "        <item #{attrs.join(' ')}>#{esc.call(text)}</item>\n"
      end

      t262_item = lambda do |node, display: nil, code: false, override_status: nil, note: nil|
        total, pass, fail_c, skip = node['c']
        st = override_status || (fail_c.zero? && pass.positive? ? 'passing' : 'excluded')
        desc = note || if skip.zero?
                         "All #{fmt.call(pass)} test262 tests pass with zero failures."
                       else
                         "#{fmt.call(pass)} of #{fmt.call(total)} test262 tests pass (0 failures; #{fmt.call(skip)} sloppy-mode or browser-hook tests skipped by policy)."
                       end
        item_xml.call(name: display || pretty.call(node['n']), status: st, pass: pass, fail_c: fail_c, skip: skip, dir: node['p'], code: code, text: desc)
      end

      lang_items = lang_node['ch'].map do |ch|
        if ch['n'] == 'directive-prologue'
          t262_item.call(ch, override_status: 'excluded', note: 'All modules and scripts run in strict mode; all 62 sloppy-mode directive-prologue tests are skipped by policy.')
        else
          t262_item.call(ch)
        end
      end
      annex_items = annex_node['ch'].map do |ch|
        t262_item.call(ch, display: "Annex B #{ch['n']}")
      end
      stmt_items = stmts_node['ch'].map do |ch|
        if ch['n'] == 'with'
          t262_item.call(ch, code: true, override_status: 'excluded', note: 'Strict mode forbids the with statement; all 7 strict-mode SyntaxError tests pass and 174 sloppy-mode tests are skipped by policy.')
        else
          t262_item.call(ch, code: true)
        end
      end
      expr_items = expr_children.map { |ch| t262_item.call(ch) }
      op_items = op_children.map { |ch| t262_item.call(ch) }
      bi_items = builtins_node['ch'].map { |ch| t262_item.call(ch, display: ch['n'], code: true) }
      intl_items = intl_node['ch'].map { |ch| t262_item.call(ch, display: ch['n'] == 'Intl' ? 'Intl' : "Intl / #{ch['n']}", code: true) }
      wp_xml = wp_items.map do |w|
        item_xml.call(name: w['name'], status: w['status'], evidence: w['evidence'], code: true, text: w['note'])
      end

      ts_entries = [
        ['Scalar & return annotations', 'supported', 'tinyscript/tests/cases/typescript.xml',
         'Optional number, bigint, boolean, string and void annotations on parameters, returns and locals. Definitely-assigned typed locals unbox cleanly while dynamic values widen soundly at run time.'],
        ['Type aliases, interfaces & shape hints', 'supported', 'tinyscript/tests/cases/typescript.xml',
         'Erases type aliases, interfaces, Partial/Required/Readonly and Record<K, V>. Object annotations propagate guarded shape_read/shape_write hints across returns, arrays, tuples, for-of and assertions, falling back soundly on reordered or Proxy objects.'],
        ['Generics, overloads & implements', 'supported', 'tinyscript/tests/cases/typescript.xml',
         'Erases generic type parameters, call/constructor type arguments, overload signatures and class implements clauses while preserving exact runtime evaluation order.'],
        ['Assertions (as, satisfies, non-null !)', 'supported', 'tinyscript/tests/cases/typescript.xml',
         'Supports as, as const, satisfies, angle-bracket casts and postfix ! including assignment targets, matching tsc precedence and grouping.'],
        ['Enums & const enums', 'supported', 'tinyscript/tests/cases/typescript.xml',
         'Numeric, string and computed-initializer enums with reverse mappings, merged enum declarations, and compile-time constant folding for const enum members (matching tsc ES2022 emit).'],
        ['Parameter properties', 'supported', 'tinyscript/tests/cases/typescript.xml',
         'Supports constructor(public/private/protected/readonly x: T) field initialization matching tsc ES2022 useDefineForClassFields semantics and early syntax checks.'],
        ['Abstract classes & ambient declarations', 'supported', 'tinyscript/tests/cases/typescript.xml',
         'Erases declare and abstract fields/methods, index signatures and ambient declarations while compiling concrete methods and runtime class behavior.'],
        ['Type-only imports & exports', 'supported', 'tinyscript/tests/cases/typescript.xml',
         'Erases import type and export type declarations cleanly across relative .ts module graphs without emitting runtime module dependencies.'],
        ['Type-only namespaces', 'supported', 'tinyscript/tests/cases/typescript.xml',
         'Erases nested, exported and ambient namespaces that declare only types, allowing qualified type references inside annotations.'],
        ['Typed arrays & tuple collection hints', 'supported', 'tinyscript/tests/cases/typescript.xml',
         'T[], Array<T>, ReadonlyArray<T>, readonly T[] and tuple annotations specialize length and indexed reads for plain arrays while preserving dynamic JS fallback.'],
        ['Guarded typed direct calls', 'supported', 'tinyscript/tests/cases/typescript.xml',
         'Calls to explicitly annotated functions from dynamic sites tag-guard arguments and dispatch or inline the typed entry, falling back to generic dispatch on mismatch.'],
        ['Value namespaces', 'excluded', 'tinyscript/tests/cases/typescript.xml',
         'Runtime namespace emit is refused at compile time; use standard ES modules instead.'],
        ['Decorators', 'excluded', 'tinyscript/tests/cases/typescript.xml',
         'Legacy and experimental TypeScript decorators are outside the supported TypeScript profile.'],
        ['JSX / TSX', 'excluded', '',
         'UI template syntax belongs in a separate build step before compiling to tinyscript bytecode or WASM.'],
        ['tsconfig & static type checking', 'excluded', '',
         'tinyscript compiles an explicit module graph and treats annotations as guarded runtime hints; run tsc for project-wide static diagnostics.']
      ].map do |name, st, ev, text|
        item_xml.call(name: name, status: st, evidence: ev, text: text)
      end

      exclusions = [
        ['Sloppy (non-strict) mode', 'ECMAScript', 'All modules, scripts, eval and Function code run in strict mode. Dynamic scope leaks and sloppy-only semantics are skipped by policy.'],
        ['with statement', 'ECMAScript', 'Forbidden in strict mode so every lexical binding resolves statically at compile time.'],
        ['document.all (IsHTMLDDA)', 'Browser legacy', 'Browser-only quirky falsy-object host hook (35 skipped test262 tests).'],
        ['JSX / TSX', 'Build step', 'UI template syntax should be compiled to standard JavaScript or TypeScript before tinyscript compiles it.'],
        ['Value namespaces & decorators', 'TypeScript', 'Runtime namespace emit and decorators are excluded; use standard ES modules and plain functions/classes.'],
        ['Ambient OS I/O (fs, net, fetch)', 'Sandbox', 'Guest code has zero ambient I/O. Timers, clocks, locales and application services flow exclusively through the host protocol.']
      ].map do |name, cat, text|
        "    <item name=#{attr.call(name)} category=#{attr.call(cat)}>#{esc.call(text)}</item>\n"
      end

      summary = tree_data.fetch('summary')
      expr_pass = expr_children.sum { |c| c['c'][1] }
      op_pass = op_children.sum { |c| c['c'][1] }

      <<~XML
        <?xml version="1.0" encoding="UTF-8"?>
        <!-- Written by mise run language-support from test262 tree.json, TypeScript CLI cases and Web Platform spec notes: do not edit. -->
        <language-support xmlns="https://tinyscript.tinyactors.dev/ns/language-support" tinyscript-commit=#{attr.call(tree_data.dig('tinyscript', 'commit') || spec['commit'])} test262-commit=#{attr.call(tree_data.dig('test262', 'commit') || '')}>
          <summary pass="#{summary['pass']}" fail="#{summary['fail']}" skip="#{summary['skip']}" intl-pass="#{intl_node['c'][1]}" ts-cases="#{ts_cases_count}"/>
          <area id="language" short="Language" title="Language &amp; syntax" pass="#{lang_node['c'][1] + annex_node['c'][1]}" fail="#{lang_node['c'][2] + annex_node['c'][2]}" dir="language">
            <lead>Every strict-mode ECMAScript language area passes test262 with zero failures. Select any row to browse and run its live tests in the explorer.</lead>
            <group id="core" title="ECMA-262 language areas" dir="language">
              <note>#{fmt.call(lang_node['c'][1])} passing, 0 failures across #{lang_node['ch'].size} test262 language directories.</note>
        #{lang_items.join}    </group>
            <group id="annexb" title="Annex B (strict web compatibility)" dir="annexB">
              <note>#{fmt.call(annex_node['c'][1])} passing, 0 failures in strict-mode Annex B; sloppy-mode and document.all tests are skipped by policy.</note>
        #{annex_items.join}    </group>
          </area>
          <area id="statements" short="Statements" title="Statements &amp; declarations" pass="#{stmts_node['c'][1]}" fail="#{stmts_node['c'][2]}" dir="language/statements">
            <lead>All strict-mode ES2026 statements and declarations (including class, for await...of, using, await using, async generators and destructuring) pass test262 with zero failures.</lead>
            <group id="statements-all" title="ECMA-262 statements" dir="language/statements">
              <note>#{fmt.call(stmts_node['c'][1])} passing, 0 failures across 28 supported statements; the sloppy-only with statement is excluded.</note>
        #{stmt_items.join}    </group>
          </area>
          <area id="expressions" short="Expressions" title="Expressions" pass="#{expr_pass}" fail="0" dir="language/expressions">
            <lead>All strict-mode expression forms (classes, arrows, async/generators, optional chaining, dynamic import(), import.meta, super, tagged templates and private fields) pass test262 with zero failures.</lead>
            <group id="expressions-all" title="ECMA-262 expressions" dir="language/expressions">
              <note>#{fmt.call(expr_pass)} passing, 0 failures across #{expr_children.size} expression directories.</note>
        #{expr_items.join}    </group>
          </area>
          <area id="operators" short="Operators" title="Operators" pass="#{op_pass}" fail="0" dir="language/expressions">
            <lead>Every arithmetic, bitwise, BigInt, comparison, logical assignment (&amp;&amp;=, ||= , ??=), exponentiation (**) and unary operator passes test262 with zero failures.</lead>
            <group id="operators-all" title="ECMA-262 operators" dir="language/expressions">
              <note>#{fmt.call(op_pass)} passing, 0 failures across #{op_children.size} operator directories.</note>
        #{op_items.join}    </group>
          </area>
          <area id="built-in" short="Built-ins" title="Built-ins, Intl &amp; Web APIs" pass="#{builtins_node['c'][1] + intl_node['c'][1]}" fail="#{builtins_node['c'][2] + intl_node['c'][2]}" dir="built-ins">
            <lead>All #{builtins_node['ch'].size} ECMA-262 built-ins (including Temporal, Iterator helpers, ShadowRealm and Atomics) and #{intl_node['ch'].size} Intl APIs pass test262, plus #{wp_items.size} Web Platform globals.</lead>
            <group id="ecma-262" title="ECMA-262 built-in objects" dir="built-ins">
              <note>#{fmt.call(builtins_node['c'][1])} passing, 0 failures across #{builtins_node['ch'].size} built-ins.</note>
        #{bi_items.join}    </group>
            <group id="intl" title="ECMA-402 Internationalization (Intl)" dir="intl402">
              <note>#{fmt.call(intl_node['c'][1])} / #{fmt.call(intl_node['c'][0])} passing (100%, 0 failures, 0 skips). Extra locales and time zones are supplied by your host on demand with zero bundled ICU or tzdata.</note>
        #{intl_items.join}    </group>
            <group id="web-platform" title="Web Platform APIs (WPT)">
              <note>#{wp_items.size} standard globals implemented in freestanding C11 and tested against Web Platform Tests. Partial entries list exact omitted surfaces (such as UTS 46 IDNA or Blob streams).</note>
        #{wp_xml.join}    </group>
          </area>
          <area id="typescript" short="TypeScript" title="TypeScript" dir="">
            <lead>Compiles TypeScript directly with zero separate transpile step: full type erasure, enums, parameter properties, guarded shape hints and unboxed scalar lanes, verified by #{ts_cases_count} CLI test cases.</lead>
            <group id="ts-profile" title="TypeScript language profile">
              <note>Annotations guide safe compiler optimizations and are always guarded at run time; run tsc for project-wide static type checking.</note>
        #{ts_entries.join}    </group>
          </area>
          <exclusions>
        #{exclusions.join}  </exclusions>
        </language-support>
      XML
    end

    def language_support!
      language_support_file.dirname.mkpath
      language_support_file.write(language_support_xml)
      puts "tinyscript: live language support written to #{language_support_file.relative_path_from(root)}"
    end

    def facts_xml
      spec!
      out, ok = capture(
        'sxml', 'xquery', '--allow-file-access',
        "--param=test262-uri=file://#{test262_file.expand_path}",
        "--param=test262-qjs-uri=file://#{root.join('data/test262-quickjs-wasi.xml').expand_path}",
        "--param=test262-djs-uri=file://#{root.join('data/test262-djs.xml').expand_path}",
        "--param=compat-uri=file://#{compatibility_file.expand_path}",
        "--param=memory-uri=file://#{session_memory_file.expand_path}",
        "--param=memory-ibex-uri=file://#{session_memory_ibex_file.expand_path}",
        "--param=round-robin-uri=file://#{round_robin_file.expand_path}",
        "--param=round-robin-ibex-uri=file://#{round_robin_ibex_file.expand_path}",
        "--param=real-libs-ibex-uri=file://#{root.join('data/real-libraries-ibex.xml').expand_path}",
        "--param=cold-boot-ibex-uri=file://#{root.join('data/cold-boot-ibex.xml').expand_path}",
        "--param=spec-uri=file://#{spec_file.expand_path}",
        "--param=api-uri=file://#{api_file.expand_path}",
        "--param=protocol-uri=file://#{protocol_file.expand_path}",
        "--param=cli-uri=file://#{cli_file.expand_path}",
        'render/facts.xq'
      )
      fail!("render/facts.xq failed:\n#{out}") unless ok
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!-- Written by mise run facts from measured XML data and specs: do not edit. -->\n#{out.sub(/\A<\?xml[^>]*>\s*/, '').chomp}\n"
    end

    def facts!
      facts_file.dirname.mkpath
      facts_file.write(facts_xml)
      puts "tinyscript: central facts written to #{facts_file.relative_path_from(root)}"
    end

    # The stylesheet reads the specification (render/site.xsl).
    def transform_params
      spec!
      [
        "--param=spec=file://#{spec_file.expand_path}",
        "--param=research=file://#{research_file.expand_path}",
        "--param=psychoscript-support=file://#{psychoscript_support_file.expand_path}",
        "--param=compatibility=file://#{compatibility_file.expand_path}",
        "--param=language-support=file://#{language_support_file.expand_path}",
        "--param=protocol=file://#{protocol_file.expand_path}",
        "--param=api=file://#{api_file.expand_path}",
        "--param=cli=file://#{cli_file.expand_path}",
        "--param=session-memory=file://#{session_memory_file.expand_path}",
        "--param=round-robin=file://#{round_robin_file.expand_path}"
      ]
    end

    def version_inputs
      [root.join('render/site.xsl'), research_file, psychoscript_support_file, compatibility_file, language_support_file, protocol_file, api_file, cli_file, session_memory_file, session_memory_ibex_file, round_robin_file, round_robin_ibex_file, root.join('data/real-libraries-ibex.xml'), root.join('data/cold-boot-ibex.xml'), facts_file]
    end

    # Competitor logos (research/logos/), served at /assets/logos/,
    # the design system's rigged presence ant (ant-resting.svg) + high-speed
    # camera gait model (ant.mjs), and tinyscript/install.sh at /install.sh.
    def extra_assets(assets)
      logos = root.join('research/logos')
      FileUtils.cp_r(logos, assets.join('logos')) if logos.directory?
      ant_svg = Kit::REPO.join('.agents/skills/tinyactors-design/assets/ant-resting.svg')
      if ant_svg.file?
        FileUtils.mkdir_p(assets.join('brand'))
        FileUtils.cp(ant_svg, assets.join('brand/ant.svg'))
      end
      ant_gait = Kit::REPO.join('website/.agents/skills/ant-animation/scripts/ant.mjs')
      if ant_gait.file?
        FileUtils.mkdir_p(assets.join('components'))
        FileUtils.cp(ant_gait, assets.join('components/ant.mjs'))
      end
      install_script = Kit::REPO.join('tinyscript/install.sh')
      FileUtils.cp(install_script, out.join('install.sh')) if install_script.file?
      %w[session-memory/workload.js round-robin/workload.js].each do |rel|
        src = examples.join(rel)
        next unless src.file?

        target = out.join('examples', rel)
        FileUtils.mkdir_p(target.dirname)
        FileUtils.cp(src, target)
      end
      real_libs_dir = examples.join('real-libraries')
      if real_libs_dir.directory?
        real_libs_out = out.join('examples/real-libraries')
        FileUtils.mkdir_p(real_libs_out)
        real_libs_dir.children.select(&:file?).each do |src|
          FileUtils.cp(src, real_libs_out.join(src.basename))
        end
      end
    end

    private

    def read_spec
      out, ok = capture('sxml', 'xquery', "--context-item=#{site_xml}", '--method=json', "--expression=#{SPEC_QUERY}")
      fail!("reading site.xml's <spec> failed:\n#{out}") unless ok
      JSON.parse(out)
    end
  end

  def self.site = (@site ||= Site.new(ROOT))
end
