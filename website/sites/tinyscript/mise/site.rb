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
    # QuickJS. The Makefile's BENCHMARKS lists the programs in the order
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
      files = show.call('Makefile')[/^BENCHMARKS := (.+)$/, 1].split
      fail!("bench/RESULTS.md has #{rows.size} rows, the Makefile #{files.size} benchmarks") unless rows.size == files.size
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
    # the compiler built from them with clang (Tinyscript.make, the host
    # target): build/pin/<commit>/, made once per commit.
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
      make = 'require "tinyscript"; Tinyscript.make("build/tinyscript", build: "build")'
      run('ruby', '-I', pin_dir.join('tinyscript/mise/lib').to_s, '-I', pin_dir.join('mise/lib').to_s, '-e', make, chdir: Kit::REPO)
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

      # tinyparse's generated parsers include unused <stdio.h>/<stdlib.h>; strip them
      # for wasm32-freestanding without touching the checked-in parser generator.
      parsers = %w[javascript-parser.c typescript-parser.c].map do |name|
        target_file = work.join(name)
        text = gen.join(name).read.gsub(/^#include <std(?:io|lib)\.h>\n/, '')
        target_file.write(text) unless target_file.file? && target_file.read == text
        target_file.to_s
      end

      target = Toolchain::Target.release('wasm32-freestanding')
      own = [ts.join('include'), ts.join('src'), gen, tp.join('include')]
      parse = [tp.join('src'), *own]
      flags = %w[-std=c11 -g0 -ffreestanding -fno-builtin -mbulk-memory -ffunction-sections -fdata-sections]
      sources = [
        *Dir[ts.join('src/*.c').to_s].sort.map { |file| [file, own, 'ts'] },
        *Dir[tp.join('src/*.c').to_s].sort.reject { |file| File.basename(file) == 'cli.c' }.map { |file| [file, parse, 'tp'] },
        *parsers.map { |file| [file, parse, 'gen'] },
        [playground_wasm_source.to_s, [ts.join('include')], 'entry']
      ]
      objects = sources.map do |source, includes, kind|
        object = work.join("#{kind}-#{File.basename(source, '.c')}.o")
        unless object.file? && object.mtime >= File.mtime(source)
          target.compile(source, into: object, includes: includes, flags: flags)
        end
        object
      end
      exports = %w[wasm_alloc wasm_free tinyscript_compile tinyscript_start tinyscript_step
                   tinyscript_reply tinyscript_close tinyscript_output_data tinyscript_output_length
                   tinyscript_output_kind]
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
    end

    # Cache vendored playground engines aggressively while keeping Cloudflare's
    # automatic content-hash ETag revalidation: repeat visits reuse all JS
    # modules and WASM blobs without paying round-trips per file.
    def extra_headers
      <<~HEADERS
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
      HEADERS
    end

    # Each image's bytes, compiled now.
    def images
      compiler = compiler!
      out = build.join('images')
      FileUtils.mkdir_p(out)
      IMAGES.to_h do |file, source|
        program = source.start_with?('tinyscript/') ? pin_dir.join(source) : Kit::REPO.join(source)
        text, ok = capture(compiler.to_s, 'compile', '-g', '--out', out.join(file).to_s, program.to_s)
        fail!("tinyscript compile #{source}:\n#{text}") unless ok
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

    # The board on /wip/ (data/wip.xml, committed): the work packets of
    # the plan in the specification at the newest commit of the branch
    # tinyscript is developed on, written by every validate and by mise run
    # wip, whose --push the coordinating session runs after each land to
    # commit it, so a deploy that runs no task shows where the work stands
    # too. It fetches the branch first, and
    # uses what this clone has when it cannot.
    def wip_file = root.join('data/wip.xml')

    def wip!
      branch = spec['branch']
      _, fetched = capture('git', 'fetch', '--quiet', 'origin', branch, chdir: Kit::REPO)
      warn "tinyscript: could not fetch origin/#{branch}; /wip/ shows this clone's" unless fetched
      commit, ok = capture('git', 'rev-parse', "origin/#{branch}", chdir: Kit::REPO)
      fail!("no origin/#{branch} in this clone:\n#{commit}") unless ok
      commit = commit.strip
      date, = capture('git', 'show', '-s', '--format=%cs', commit, chdir: Kit::REPO)
      text, ok = capture('git', 'show', "#{commit}:#{spec['src']}", chdir: Kit::REPO)
      fail!("#{spec['src']} is not in #{commit}:\n#{text}") unless ok
      FileUtils.mkdir_p(build)
      source = build.join('wip-spec.xml')
      source.write(text)
      out, ok = capture('sxml', 'xquery', '--allow-file-access', "--param=spec=#{source.expand_path}", "--param=commit=#{commit}",
                        "--param=date=#{date.strip}", "--param=repository=#{spec['repository']}",
                        "--param=active=#{active_packets(commit).join(' ')}", 'render/wip.xq')
      fail!("render/wip.xq failed:\n#{out}") unless ok
      wip_file.dirname.mkpath
      wip_file.write(%(<?xml version="1.0" encoding="UTF-8"?>\n<!-- Written by mise run wip (or validate) from tinyscript's plan at the branch's newest commit: do not edit. -->\n#{out.sub(/\A<\?xml[^>]*\?>\s*/, '')}))
      puts "tinyscript: the work packets at #{commit[0, 8]} in #{wip_file.relative_path_from(root)}"
    end

    # The packets the work names: every packet id in the subject or body of
    # a commit to tinyscript or tinyparse in the day before `commit`, but
    # the plan's own commits (spec, chore), which route work rather
    # than do it, and a commit naming more than two packets, which only
    # mentions them. The window ends at the commit, so the board of a commit
    # is the same whenever it is made.
    ACTIVE_WINDOW = 24 * 60 * 60

    def active_packets(commit)
      time, = capture('git', 'show', '-s', '--format=%ct', commit, chdir: Kit::REPO)
      log, ok = capture('git', 'log', "--since=@#{time.to_i - ACTIVE_WINDOW}", '--format=%s%x01%b%x00', commit,
                        '--', 'tinyscript', 'tinyparse', chdir: Kit::REPO)
      fail!("git log of #{commit} failed:\n#{log}") unless ok
      log.split("\0").flat_map do |entry|
        subject, body = entry.strip.split("\x01", 2)
        next [] if subject.nil? || subject.match?(/\A(spec|chore)\b/)

        ids = "#{subject} #{body}".scan(/\bp\d-[a-z0-9-]+\b/).uniq
        ids.size > 2 ? [] : ids
      end.uniq.sort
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
    TEST262_AREAS = [['all', 'All of test262, in strict mode', nil], ['language', 'Language syntax and semantics', 'language'],
                     ['built-ins', 'Built-in objects', 'built-ins'], ['annexB', 'Annex B, web compatibility', 'annexB'],
                     ['intl402', 'Internationalization (ECMA-402)', 'intl402']].freeze
    TEST262_SKIPPED = %w[noStrict raw CanBlockIsTrue].freeze

    def test262
      commit = spec['commit']
      show = ->(path) { capture('git', 'show', "#{commit}:tinyscript/#{path}", chdir: Kit::REPO).then { |text, ok| ok ? text : fail!("#{path} is not in #{commit}:\n#{text}") } }
      pin = show.call('test262/pin.txt').lines.to_h { |line| line.split(' ', 2).map(&:strip) }
      checkout = build.join('test262')
      head, ok = capture('git', 'rev-parse', 'HEAD', chdir: checkout) if checkout.join('.git').directory?
      unless ok && head.strip == pin['commit']
        checkout.mkpath
        run('git', 'init', '-q', chdir: checkout)
        capture('git', 'remote', 'add', 'origin', pin['repository'], chdir: checkout)
        run('git', 'fetch', '-q', '--depth', '1', 'origin', pin['commit'], chdir: checkout)
        run('git', 'checkout', '-q', '--force', 'FETCH_HEAD', chdir: checkout)
      end
      failing = show.call('test262/expected-failures.txt').lines.map(&:strip).reject { |line| line.empty? || line.start_with?('#') }.to_set
      tests = Dir.chdir(checkout.join('test')) { Dir.glob('{annexB,built-ins,harness,intl402,language}/**/*.js').reject { |path| path.end_with?('_FIXTURE.js') } }
      run = tests.reject do |path|
        front = checkout.join('test', path).read(encoding: 'UTF-8', invalid: :replace)[%r{/\*---(.*?)---\*/}m, 1].to_s
        flags = front[/^flags:\s*\[([^\]]*)\]/, 1].to_s.split(',').map(&:strip)
        flags.intersect?(TEST262_SKIPPED)
      end
      rows = TEST262_AREAS.map do |id, label, area|
        here = area ? run.select { |path| path.start_with?("#{area}/") } : run
        { id: id, label: label, done: here.count { |path| !failing.include?(path) }, of: here.size }
      end
      { test262: pin['commit'], tinyscript: commit, rows: rows }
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

    # Both progress files (mise run progress).
    def progress!
      { test262_file => [test262, method(:test262_xml)], real_code_file => [real_code, method(:real_code_xml)] }.each do |file, (data, xml)|
        file.dirname.mkpath
        file.write(xml.call(data))
        lead = data[:rows].first
        puts "tinyscript: #{lead[:label]}: #{lead[:done]} of #{lead[:of]}, in #{file.relative_path_from(root)}"
      end
    end

    # The content against this site's schema and the tokens against
    # theirs (the kit's), and the specification against its own schema.
    def sources
      spec!
      @wip ||= wip! || true
      super.merge(
        spec_schema => [spec_file],
        research_schema => [research_file],
        psychoscript_support_schema => [psychoscript_support_file],
        sections_schema => [sections_file],
        protocol_schema => [protocol_file, protocol_v2_file]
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

    # The standalone host protocol specifications (tinyscript/spec/host-protocol*.xml):
    # /docs/protocol/ is generated directly from them.
    def protocol_file = Kit::REPO.join('tinyscript/spec/host-protocol.xml')
    def protocol_v2_file = Kit::REPO.join('tinyscript/spec/host-protocol-v2.xml')
    def protocol_schema = Kit::REPO.join('tinyscript/spec/host-protocol.xsd')

    # The stylesheet reads the specification (render/site.xsl).
    def transform_params
      spec!
      [
        "--param=spec=file://#{spec_file.expand_path}",
        "--param=research=file://#{research_file.expand_path}",
        "--param=psychoscript-support=file://#{psychoscript_support_file.expand_path}",
        "--param=protocol=file://#{protocol_file.expand_path}",
        "--param=protocol-v2=file://#{protocol_v2_file.expand_path}"
      ]
    end

    def version_inputs
      [root.join('render/site.xsl'), research_file, psychoscript_support_file, protocol_file, protocol_v2_file]
    end

    # Competitor logos (research/logos/), served at /assets/logos/.
    def extra_assets(assets)
      logos = root.join('research/logos')
      FileUtils.cp_r(logos, assets.join('logos')) if logos.directory?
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
