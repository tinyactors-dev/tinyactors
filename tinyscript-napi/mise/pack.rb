# frozen_string_literal: true

# Packaging for @tinyactors/tinyscript (one main npm package with ".", "./node",
# "./wasm" exports, plus 4 optional platform packages for native Node-API addons).
#
# Modeled directly on tinyactors-napi/mise/pack.rb:
# - Cross-compiles tinyscript.node for all 4 native release targets with Zig
#   (Toolchain::Target.release, -g0 -DNDEBUG).
# - Verifies each addon's architecture, zero needed shared libraries, exact
#   Node-API exports, and minimal C library imports via Toolchain::Binary.
# - Ships LICENSE, LICENSE.fdlibm, and UNICODE-LICENSE.txt in every package.
# - Smoke-tests installed tarballs under Node.js, Bun, and Chromium.
require 'fileutils'
require 'json'
require 'tmpdir'
require 'release'
require_relative 'tinyscript_napi'

module TinyscriptNAPI
  module Pack
    NAME = '@tinyactors/tinyscript'
    TAG_PREFIX = 'tinyscript-napi/'
    PACKAGE_JSON = ROOT.join('package.json')
    LICENSE = REPO.join('LICENSE')
    NOTICES = {
      'LICENSE.fdlibm' => TINYSCRIPT.join('LICENSE.fdlibm'),
      'UNICODE-LICENSE.txt' => TINYSCRIPT.join('grammar/UNICODE-LICENSE.txt')
    }.freeze
    RELEASE = BUILD.join('release')
    PACKAGES = BUILD.join('packages')

    # Native release targets -> npm os, cpu, and platform package suffix.
    # Linux addons link zero shared libraries so one file serves both glibc and
    # musl (no `libc` restriction in package.json).
    TARGETS = {
      'aarch64-macos' => { os: 'darwin', cpu: 'arm64', suffix: 'darwin-arm64' },
      'x86_64-macos' => { os: 'darwin', cpu: 'x64', suffix: 'darwin-x64' },
      'x86_64-linux' => { os: 'linux', cpu: 'x64', suffix: 'linux-x64-gnu' },
      'aarch64-linux' => { os: 'linux', cpu: 'arm64', suffix: 'linux-arm64-gnu' }
    }.freeze

    EXPORTS = %w[napi_register_module_v1 node_api_module_get_api_version_v1].freeze
    LIBC = %w[bcmp calloc free malloc memcmp memcpy memmove memset realloc strlen strstr].freeze
    DARWIN = %w[bzero __bzero __memcpy_chk __memmove_chk dyld_stub_binder].freeze
    NODE_API_SYMBOL = /\A(napi_|node_api_)/
    RELEASE_FLAGS = %w[-g0 -DNDEBUG].freeze
    BIND_NOW = { 'LD_BIND_NOW' => '1' }.freeze

    module_function

    def fail!(message)
      abort "pack: #{message}"
    end

    def target_names = TARGETS.keys

    def manifest = JSON.parse(PACKAGE_JSON.read)

    def files = manifest.fetch('files')

    def platform_name(target) = "#{NAME}-#{TARGETS.fetch(target).fetch(:suffix)}"

    def names = [NAME, *target_names.map { |target| platform_name(target) }]

    def tarball_name(name, version) = "#{name.delete_prefix('@').tr('/', '-')}-#{version}.tgz"

    def shared(manifest, version)
      { 'version' => version, **manifest.slice('license', 'homepage', 'repository', 'bugs', 'engines', 'publishConfig') }
    end

    def write_version!(path, version)
      text = ROOT.join('lib/version.mjs').read
      pattern = /^export const packageVersion = '[^']*';$/
      fail!('lib/version.mjs has no packageVersion line') unless text.match?(pattern)
      path.write(text.sub(pattern, "export const packageVersion = '#{version}';"))
    end

    # Builds build/release/<target>/tinyscript.node with Zig and checks its symbols.
    def build(name)
      target = Toolchain::Target.release(name)
      dir = RELEASE.join(name)
      work = dir.join('objects')
      FileUtils.mkdir_p(work)

      ts = TINYSCRIPT
      tp = TINYPARSE
      gen = ts.join('build')

      own_includes = [ts.join('include'), ts.join('src'), gen, tp.join('include')]
      parse_includes = [tp.join('src'), *own_includes]
      addon_includes = [ROOT.join('src'), ts.join('include'), TinyscriptNAPI.node_headers]

      lib_flags = %w[-std=c11 -ffreestanding -fno-builtin -fPIC] + RELEASE_FLAGS
      addon_flags = TinyscriptNAPI::ADDON_FLAGS + %w[-fPIC] + RELEASE_FLAGS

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
        *TinyscriptNAPI.addon_sources.map { |f| [f.to_s, work.join("addon-#{f.basename('.c')}.o"), addon_includes, addon_flags, addon_headers] }
      ]

      TinyscriptNAPI.parallel_compile(units, target: target)
      addon = dir.join('tinyscript.node')
      target.plugin(units.map { |unit| unit[1].to_s }, into: addon.to_s)
      verify!(target, addon)
      addon
    end

    def verify!(target, addon)
      binary = Toolchain::Binary.new(addon)
      binary.must_be_for!(target)
      binary.must_load_only!([])
      binary.must_export_exactly!(EXPORTS)
      libc = target.format.links_libc ? LIBC + DARWIN : LIBC
      binary.must_leave_undefined_only!(binary.undefined.to_a.grep(NODE_API_SYMBOL) + libc)
      node_api = binary.undefined.count { |symbol| symbol.match?(NODE_API_SYMBOL) }
      puts "pack: #{target}: exports #{EXPORTS.join(', ')}; #{node_api} Node-API and " \
           "#{binary.undefined.size - node_api} C library imports"
    rescue Toolchain::Binary::Mismatch => e
      fail!("#{addon.relative_path_from(ROOT)}: #{e.message}. A C library function joins LIBC (mise/pack.rb) " \
            'once it has the same name, arguments and types in glibc and musl, and exists in libSystem')
    end

    def copy_notices(dir)
      FileUtils.cp(LICENSE, dir.join('LICENSE'))
      NOTICES.each { |name, path| FileUtils.cp(path, dir.join(name)) }
    end

    def stage_platform(dir, target, addon, version)
      info = TARGETS.fetch(target)
      name = platform_name(target)
      FileUtils.mkdir_p(dir)
      FileUtils.cp(addon, dir.join('tinyscript.node'))
      copy_notices(dir)
      package = {
        'name' => name,
        'description' => "The #{info[:os]}-#{info[:cpu]} native Node-API addon of #{NAME}",
        **shared(manifest, version),
        'os' => [info[:os]],
        'cpu' => [info[:cpu]],
        'main' => 'tinyscript.node',
        'files' => ['tinyscript.node', 'LICENSE', *NOTICES.keys, 'README.md']
      }
      dir.join('package.json').write("#{JSON.pretty_generate(package)}\n")
      dir.join('README.md').write(<<~README)
        # #{name}

        The #{info[:os]}-#{info[:cpu]} native Node-API addon of [#{NAME}](https://www.npmjs.com/package/#{NAME}).
        Install `#{NAME}`, not this package: it lists each platform addon as an
        optional dependency, and npm, pnpm, and Bun install only the one that
        matches.
      README
    end

    def stage_main(dir, version)
      FileUtils.mkdir_p(dir)
      notice_map = { 'LICENSE' => LICENSE, **NOTICES }
      files.each do |file|
        source = notice_map.fetch(file) { ROOT.join(file) }
        fail!("missing package file #{source}") unless source.exist?
        dest = dir.join(file)
        FileUtils.mkdir_p(dest.dirname)
        FileUtils.cp_r(source, dest)
      end
      write_version!(dir.join('lib/version.mjs'), version)
      staged = manifest.merge(
        'version' => version,
        'optionalDependencies' => target_names.to_h { |target| [platform_name(target), version] }
      )
      dir.join('package.json').write("#{JSON.pretty_generate(staged)}\n")
    end

    def npm_pack(dir, out)
      name, version = JSON.parse(dir.join('package.json').read).values_at('name', 'version')
      ok = system(TinyscriptNAPI.pinned('npm'), 'pack', '--silent', '--pack-destination', out.to_s, dir.to_s,
                  chdir: ROOT.to_s, out: File::NULL)
      fail!("npm pack #{dir} failed") unless ok
      tarball = out.join(tarball_name(name, version))
      fail!("npm pack did not write #{tarball.basename}") unless tarball.file?
      tarball
    end

    def packed_manifest(tarball)
      JSON.parse(Toolchain::Tool[:tar].run('-xzOf', tarball.to_s, 'package/package.json'))
    end

    def same_version!(tarballs, version)
      tarballs.each_value do |tarball|
        found = packed_manifest(tarball).fetch('version')
        fail!("#{tarball.basename} holds version #{found}, not #{version}") unless found == version
      end
      puts "pack: #{tarballs.size} packages, all at #{version}"
    end

    def build_all(names, version:, out:)
      Release.parse_version(version)
      fail!("#{LICENSE} is missing") unless LICENSE.file?
      NOTICES.each_value { |path| fail!("#{path} is missing") unless path.file? }
      TinyscriptNAPI.ensure_tinyscript_generated!
      TinyscriptNAPI.build_wasm
      addons = names.to_h { |name| [name, build(name)] }
      FileUtils.rm_rf(out)
      FileUtils.mkdir_p(out)
      Dir.mktmpdir('tinyscript-pack') do |staging|
        staging = Pathname.new(staging)
        tarballs = addons.to_h do |name, addon|
          dir = staging.join(name)
          stage_platform(dir, name, addon, version)
          [name, npm_pack(dir, out)]
        end
        stage_main(staging.join('main'), version)
        tarballs[NAME] = npm_pack(staging.join('main'), out)
        same_version!(tarballs, version)
        tarballs.each_value do |tarball|
          puts format('pack: %8.1f KiB  %s', tarball.size / 1024.0, tarball.relative_path_from(ROOT))
        end
        tarballs
      end
    end

    # Smoke-tests the installed tarballs in fresh temp directories:
    # - Node.js (npm install) testing ".", "./node", "./wasm", and WASM fallback
    # - Bun (bun add) testing ".", "./node", and "./wasm"
    # - Chromium testing "./wasm" served directly from node_modules/@tinyactors/tinyscript
    def smoke_here!(tarballs)
      here = Toolchain::Host.current.target.name
      platform = tarballs[here] or fail!("this machine's target (#{here}) was not packed: no smoke test")
      main = tarballs.fetch(NAME)
      npm = TinyscriptNAPI.pinned('npm')
      [
        [[npm, 'install', '--no-audit', '--no-fund', '--silent', '--offline'], TinyscriptNAPI.pinned('node'), true],
        [[TinyscriptNAPI.pinned('bun'), 'add', '--silent'], TinyscriptNAPI.pinned('bun'), false]
      ].each do |install, runtime, browser|
        Dir.mktmpdir('tinyscript-smoke') do |dir|
          File.write(File.join(dir, 'package.json'), "{\"name\": \"smoke\", \"private\": true, \"type\": \"module\"}\n")
          FileUtils.cp(ROOT.join('tools/smoke.mjs'), dir)
          TinyscriptNAPI.run(*install, main.to_s, platform.to_s, chdir: dir)
          TinyscriptNAPI.run(runtime, 'smoke.mjs', env: BIND_NOW, chdir: dir)
          next unless browser

          chromium = Pathname.new('/opt/pw-browsers/chromium')
          env = chromium.executable? ? { 'PLAYWRIGHT_CHROMIUM' => chromium.to_s } : {}
          TinyscriptNAPI.run(TinyscriptNAPI.pinned('node'), ROOT.join('tools/smoke-browser.mjs').to_s, dir, env: env)
        end
      end

      # Also verify clean WASM fallback on "." when ONLY main tarball is installed without platform package.
      Dir.mktmpdir('tinyscript-smoke-fallback') do |dir|
        File.write(File.join(dir, 'package.json'), "{\"name\": \"smoke-fallback\", \"private\": true, \"type\": \"module\"}\n")
        TinyscriptNAPI.run(npm, 'install', '--no-audit', '--no-fund', '--silent', '--offline', '--no-optional', main.to_s, chdir: dir)
        File.write(File.join(dir, 'fallback.mjs'), <<~JS)
          import assert from 'node:assert/strict';
          import { load, loadRuntime, open } from '@tinyactors/tinyscript';
          import { open as nodeOpen } from '@tinyactors/tinyscript/node';

          const ts = await load();
          assert.equal(ts.backend, 'wasm');
          const program = ts.compile('export function add(a: number, b: number): number { return a + b; }', { typescript: true });
          const engine = ts.openEngine();
          const session = engine.openSession(program);
          session.call('add', [19, 23]);
          assert.equal(session.run(100_000).status, 'done');
          assert.equal(session.readResult(), 42);
          session.close();
          engine.close();
          program.close();

          const rt = await loadRuntime();
          assert.equal(rt.backend, 'wasm');
          assert.equal(rt.hasCompiler, false);

          assert.throws(() => open(), /not installed/);
          assert.throws(() => nodeOpen(), /not installed/);
          console.log('smoke-fallback: "." falls back cleanly to wasm; "./node" strictly requires native addon');
        JS
        TinyscriptNAPI.run(TinyscriptNAPI.pinned('node'), 'fallback.mjs', chdir: dir)
      end
    end

    CONTAINERS = {
      'node-bookworm' => ['node:22-bookworm-slim', :npm],
      'node-alpine' => ['node:22-alpine', :npm],
      'bun-debian' => ['oven/bun:1', :bun],
      'bun-alpine' => ['oven/bun:1-alpine', :bun]
    }.freeze

    def smoke_in_containers!(tarballs)
      main = tarballs.fetch(NAME)
      tarballs.each do |name, tarball|
        next if name == NAME

        platform = Toolchain::Target.release(name).container_platform or next
        CONTAINERS.each do |label, (image, engine)|
          next if label == 'bun-alpine' && platform == 'linux/amd64'

          install = engine == :npm ? 'npm install --no-audit --no-fund --silent --offline' : 'bun add --silent'
          run_cmd = engine == :npm ? 'node smoke.mjs' : 'bun smoke.mjs'
          script = 'set -e; mkdir /work; cd /work; echo \'{"name":"smoke","private":true,"type":"module"}\' > package.json; ' \
                   "cp /t/smoke.mjs .; #{install} /p/#{main.basename} /p/#{tarball.basename}; #{run_cmd}"
          TinyscriptNAPI.run('docker', 'run', '--rm', '--platform', platform, '-e', 'LD_BIND_NOW=1',
                             '-v', "#{tarball.dirname}:/p:ro", '-v', "#{ROOT.join('tools')}:/t:ro", image, 'sh', '-c', script)
          puts "pack: #{name} in #{label} (#{image}, #{platform}): ok"
        end
      end
    end
  end
end
