# frozen_string_literal: true

require 'digest'
require 'fileutils'
require 'json'
require 'open3'
require 'pathname'
require 'toolchain'
require 'platform_files'
require 'release'
require 'shellwords'

# The C libraries' release (docs/adr/0001-packaging-and-releases.md,
# decisions 4, 6, 9 and 16): every target built with `zig cc` from the
# amalgamation, its symbols verified, tested on this host and under qemu,
# and packed into deterministic tarballs. A project's release task only
# describes the project and calls CRelease.release.
#
# Each native library is one relocatable object: the amalgamation joined
# with zig's compiler-rt, which defines memcpy, memset, memmove, memcmp and
# bcmp (the compiler emits calls to them for aggregate copies whatever the
# flags). Only the public API stays global: everything else, the memory
# functions included, is made local, so a program that links the archive
# keeps its own C library's memcpy and no internal name can clash with its
# own (decision 16, as Ghostty does).
module CRelease
  NATIVE_TARGETS = Toolchain::Target.native_releases.map(&:name).freeze
  MEMORY = %w[memcpy memset memmove memcmp bcmp].freeze
  # zig 0.16's compiler-rt memset is scalar; this one replaces it in every
  # native release object (decision 16: 24% of core's time before, 4% after).
  MEMSET_SOURCE = Pathname.new(__dir__).join('memset.c')

  module_function

  def release_fail!(message)
    abort "release: #{message}"
  end

  # Runs `command`; answers its stdout, and fails the release, with its
  # output, when it fails.
  def capture!(*command, chdir: nil)
    options = chdir ? { chdir: chdir.to_s } : {}
    out, err, status = Open3.capture3(*command.map(&:to_s), **options)
    release_fail!("#{command.join(' ')} failed:\n#{out}#{err}") unless status.success?
    out
  end

  # The pinned tools (Toolchain::Tool), resolved before anything is built,
  # and docker for the container smoke tests.
  def require_tools!(containers:)
    Toolchain::Tool.each(&:path)
    return if !containers || system('sh', '-c', 'command -v docker', out: File::NULL)

    release_fail!('docker is missing; it runs the Linux smoke tests (or pass --skip-containers)')
  end

  # The functions a binary built for `target` exports: every public,
  # implemented, non-inline function of the API description, and those of
  # the target's platform (a `platform` field, decision 9); nil is a
  # native target's. `project` may be an API description's path instead
  # (a dependency's).
  def api_functions(project, target: nil)
    path = project.respond_to?(:api) ? project.api : Pathname.new(project)
    platforms = target ? PlatformFiles.suffixes_for(target) : []
    JSON.parse(path.read).fetch('functions').select do |function|
      function['public'] && !function['static_inline'] && function['implemented'] &&
        (function['platform'].nil? || platforms.include?(function['platform']))
    end.map { |function| function['name'] }.sort
  end

  # MAJOR.MINOR.PATCH from the <MACRO>_VERSION_* macros of its version header.
  def header_version(project)
    text = project.version_header.read
    %w[MAJOR MINOR PATCH].map do |part|
      text[/^#define #{project.macro}_VERSION_#{part} (\d+)$/, 1] or
        release_fail!("#{project.version_header.basename} has no #{project.macro}_VERSION_#{part}")
    end.join('.')
  end

  def set_header_version!(project, version)
    numbers = version.split('.').first(3)
    text = %w[MAJOR MINOR PATCH].zip(numbers).reduce(project.version_header.read) do |header, (part, number)|
      header.sub(/^#define #{project.macro}_VERSION_#{part} \d+$/, "#define #{project.macro}_VERSION_#{part} #{number}")
    end
    project.version_header.write(text)
  end

  # ------------------------------------------------------------------
  # Dependencies (root ADR 0001, "Dependencies between releases")
  #
  # A library that builds on others (the codec on core and txml) ships only
  # its own code: its libraries leave exactly the functions of its
  # dependencies' APIs undefined, and a program links the dependencies'
  # released libraries beside it. The release builds against the
  # dependencies' published releases: it downloads them, and refuses to go
  # on unless their header, amalgamation and API description at HEAD are
  # byte-identical to what was published, so it never ships against an
  # unreleased library.

  # A dependency: `name` its library's name (`txml`), `directory` its
  # project (`tinyxml`), `macro` its version macros' prefix (`TXML`).
  Dependency = Data.define(:name, :directory, :macro) do
    def header = Release::REPO.join(directory, 'include', "#{name}.h")
    def sources = %W[#{name}.h #{name}.c #{name}.api.json].map { |file| Release::REPO.join(directory, 'include', file) }
  end

  # The version of `dependency` at HEAD, from its header.
  def dependency_version(dependency)
    text = dependency.header.read
    %w[MAJOR MINOR PATCH].map do |part|
      text[/^#define #{dependency.macro}_VERSION_#{part} (\d+)$/, 1] or
        release_fail!("#{dependency.header.basename} has no #{dependency.macro}_VERSION_#{part}")
    end.join('.')
  end

  # Downloads `dependency`'s published release of its version at HEAD, from
  # its release repository (Release.release_repository), into
  # <out>/dependencies/<name>/, checks every file against its SHA256SUMS,
  # unpacks it, and fails unless the published header, amalgamation and API
  # description equal HEAD's. Answers { name:, version:, api:, targets: {
  # target name => unpacked directory } }.
  def fetch_dependency!(dependency, out)
    version = dependency_version(dependency)
    repository = Release.release_repository(dependency.directory)
    tag = "#{repository} v#{version}"
    base = "#{dependency.name}-#{version}"
    dir = out.join('dependencies', dependency.name)
    FileUtils.rm_rf(dir)
    FileUtils.mkdir_p(dir)
    wanted = ["#{base}.json", 'SHA256SUMS', "#{base}-src.tar.gz", *NATIVE_TARGETS.map { |name| "#{base}-#{name}.tar.gz" }]
    capture!('gh', 'release', 'download', "v#{version}", '--repo', repository, '--dir', dir,
             *wanted.flat_map { |file| ['--pattern', file] })
    sums = dir.join('SHA256SUMS').read.lines.to_h { |line| line.split.reverse }
    wanted.reject { |file| file == 'SHA256SUMS' }.each do |file|
      expected = sums[file] or release_fail!("#{tag}: SHA256SUMS does not list #{file}")
      actual = Digest::SHA256.file(dir.join(file)).hexdigest
      release_fail!("#{tag}: #{file} does not match SHA256SUMS") unless actual == expected
    end
    wanted.select { |file| file.end_with?('.tar.gz') }.each { |file| Toolchain::Tool[:tar].run('-xzf', dir.join(file), '-C', dir) }
    published = dir.join("#{base}-src")
    dependency.sources.each do |source|
      next if published.join(source.basename).file? && published.join(source.basename).binread == source.binread

      release_fail!("#{dependency.directory} at HEAD differs from its published #{version} (#{source.basename}); " \
                    "release #{dependency.directory} first")
    end
    puts "release: builds against #{dependency.name} #{version}: #{tag} matches HEAD"
    { name: dependency.name, version: version, api: published.join("#{dependency.name}.api.json"),
      targets: NATIVE_TARGETS.to_h { |name| [name, dir.join("#{base}-#{name}")] } }
  end

  # The released libraries of `dependencies` for `target`: include
  # directories, static archives and shared libraries.
  def dependency_libraries(dependencies, target)
    dependencies.map do |dependency|
      dir = dependency[:targets].fetch(target.name)
      shared = Dir[dir.join('lib', target.format.shared_library_glob).to_s].first or
        release_fail!("#{dir.basename} has no shared library")
      { include: dir.join('include'), archive: dir.join('lib', "lib#{dependency[:name]}.a"), shared: Pathname.new(shared) }
    end
  end

  # zig's compiler-rt for `target`, as one object, built once into
  # build/release/compiler-rt/<target>/. `zig cc` cannot bundle it into an
  # archive; `zig build-lib -fcompiler-rt` does, and the object is taken
  # out of that archive.
  def compiler_rt(project, target)
    dir = project.root.join('build/release/compiler-rt', target.name)
    out = dir.join('compiler_rt.o')
    return out if out.file?

    work = dir.join('work')
    FileUtils.rm_rf(work)
    FileUtils.mkdir_p(work)
    stub = work.join('stub.c')
    stub.write("int release_compiler_rt_stub;\n")
    Toolchain::Tool[:zig].run('build-lib', '-target', target.triple, '-OReleaseFast', *target.format.position_independent,
                              '-fcompiler-rt', stub, "-femit-bin=#{work.join('bundle.a')}", chdir: work)
    Toolchain::Tool[:llvm_ar].run('x', work.join('bundle.a'), chdir: work)
    member = Dir[work.join('**/compiler_rt.o').to_s].first or release_fail!("no compiler_rt.o for #{target.name}")
    FileUtils.chmod(0o644, member)
    FileUtils.mv(member, out)
    FileUtils.rm_rf(work)
    out
  end

  # The amalgamations `target` builds for `project`: the portable one, and
  # its platform amalgamations for the target's suffixes (PlatformFiles), of
  # those it has.
  def amalgamations(project, target)
    platform = PlatformFiles.suffixes_for(target).map { |suffix| project.platform_amalgamation(suffix) }.select(&:file?)
    [project.amalgamation, *platform]
  end

  # The library's one release object for `target`: its amalgamations
  # compiled with the API at default visibility, joined with compiler-rt,
  # stripped of debug info, and with only the API left global.
  def release_object(project, target, dir)
    FileUtils.mkdir_p(dir)
    api = api_functions(project, target: target)
    flags = %w[-g0 -ffunction-sections -fdata-sections]
    compiled = amalgamations(project, target).map do |source|
      target.compile(source, into: dir.join("#{source.basename('.c')}.o"),
                             includes: [project.header.dirname, *project.includes],
                             defines: ["#{project.api_macro}=__attribute__((visibility(\"default\")))"],
                             flags: [*flags, *project.cflags])
    end
    # The vectorized memset takes the place of compiler-rt's weak, scalar one
    # (MEMSET_SOURCE; decision 16).
    memset = target.compile(MEMSET_SOURCE, into: dir.join('memset.o'), flags: flags)
    # Rooted at the API: only the compiler-rt functions the library calls
    # stay, where the format's linker collects garbage.
    joined = target.combine([*compiled, memset, compiler_rt(project, target)], into: dir.join("#{project.name}-joined.o"),
                                                                             keep: api)
    exports = dir.join('exports.txt')
    exports.write(api.map { |name| "#{target.format.symbol(name)}\n" }.join)
    object = dir.join("#{project.name}.o")
    Toolchain::Tool[:llvm_objcopy].run('--strip-debug', "--keep-global-symbols=#{exports}", joined, object)
    [object, exports]
  end

    # Builds `target`'s static and shared library into <out>/<target>/:
    # include/<name>.h, lib/lib<name>.a, and lib<name>.so.<major>.<minor>
    # with a lib<name>.so symlink (Linux) or lib<name>.<major>.<minor>.dylib
    # (macOS). The shared library's name follows the minor version on 0.x.
    # A library with `dependencies` (fetch_dependency!) leaves their functions
    # undefined in its archive, and links its shared library against their
    # released shared libraries, so it names them (their sonames, or their
    # @rpath install names on macOS) and a program that links it needs
    # nothing else to find them.
    def build_native(project, target_name, version, out, dependencies: [])
      target = Toolchain::Target.release(target_name)
      needed = dependency_libraries(dependencies, target).map { |other| other[:shared] }
      dir = out.join(target_name)
      FileUtils.rm_rf(dir)
      object, exports = release_object(project, target, dir.join('work'))
      lib = dir.join('lib')
      archive = target.archive([object], into: lib.join("lib#{project.name}.a"))
      major, minor, = version.split('.')
      shared = target.shared_library([object, *needed], library: project.name, version: "#{major}.#{minor}", dir: lib,
                                                        exports: exports)
      FileUtils.mkdir_p(dir.join('include'))
      FileUtils.cp(project.header, dir.join('include'))
      { target: target, dir: dir, object: object, archive: archive.path, shared: shared.path,
        shared_name: shared.basename.to_s, needed: needed.map { |path| path.basename.to_s },
        cflags: target.cflags + %w[-g0 -ffunction-sections -fdata-sections] }
    end

    def expect_equal!(what, actual, expected)
      return if actual == expected

      release_fail!("#{what}:\n  unexpected: #{(actual - expected).join(' ')}\n  missing:    #{(expected - actual).join(' ')}")
    end

    # The symbol checks of decision 16 for one target's libraries. `external`
    # are the dependencies' API functions, which a dependent's libraries
    # leave undefined and nothing else may. What the platform's runtime adds
    # (libSystem, ld64's symbols) is the object format's to allow.
  # `libc` are the C library functions a `libc` library may import on this
  # target (Library#libc_imports): a Linux library links no C library, so they
  # bind to the program's, glibc or musl (decision 10's rule, as the Node
  # addon follows it); each must have the same name and signature in both.
  def verify_native!(project, build, external: [], libc: [])
    target = build[:target]
    expected = api_functions(project, target: target)
    allowed = external + libc
    Toolchain::Binary.new(build[:archive]).must_export_exactly!(expected).must_leave_undefined_only!(allowed)
                     .must_keep_local!(MEMORY)
    Toolchain::Binary.new(build[:shared]).must_export_exactly!(expected).must_leave_undefined_only!(allowed)
                     .must_load_only!(build[:needed]).must_be_named!(build[:shared_name]).must_be_for!(target)
    # The archive holds exactly the release object, which is checked.
    Toolchain::Binary.new(build[:object]).must_be_for!(target)
    puts "release: #{target.name}: #{project.name} exports the #{expected.size} API functions; undefined symbols allowed" \
         "#{external.empty? ? '' : " (the dependencies' #{external.size} API functions among them)"}" \
         "#{libc.empty? ? '' : " and #{libc.size} C library functions"}; memory functions local; architecture right"
  end

  # Links each [label, inputs, arguments] test (inputs: its objects, and any
  # library flags it needs) against the packed static and shared library of
  # this machine's target, with its C compiler, and runs it from the project
  # root.
  def host_tests!(project, build, tests, dependencies: [])
    Toolchain::Host.current.must_run!(build[:target], 'the host tests')
    dir = build[:dir].join('host-tests')
    FileUtils.mkdir_p(dir)
    lib = build[:archive].dirname
    others = dependency_libraries(dependencies, build[:target])
    failed = []
    { 'static' => [build[:archive].to_s, *others.map { |other| other[:archive].to_s }],
      # By path: the linker records the library's soname (or @rpath
      # install name), and the rpath finds it.
      'shared' => [build[:shared].to_s, "-Wl,-rpath,#{lib}",
                   *others.flat_map { |other| [other[:shared].to_s, "-Wl,-rpath,#{other[:shared].dirname}"] }] }.each do |kind, library|
      tests.each do |label, inputs, arguments|
        # The C library's own libraries (-lm) go after the packed ones: on
        # glibc a library that leaves libm's IFUNCs (atan) undefined is
        # relocated after libm only when libm comes after it.
        system_libraries, objects = Array(inputs).partition { |input| input.to_s.start_with?('-l') }
        binary = Toolchain::Target.host.program([*objects, *library, *system_libraries], into: dir.join("#{label}-#{kind}"))
        # A dependent's shared library names its dependencies; the loader
        # finds them on the library path, as it would installed ones.
        paths = [lib, *others.map { |other| other[:shared].dirname }].join(':')
        out, status = Open3.capture2e({ 'LD_LIBRARY_PATH' => paths }, binary.to_s, *arguments, chdir: project.root.to_s)
        next if status.success?

        warn out
        failed << "#{label} (#{kind})"
      end
    end
    release_fail!("tests failed against the packed library: #{failed.join(', ')}") unless failed.empty?
    with = dependencies.empty? ? '' : " with those of #{dependencies.map { |d| "#{d[:name]} #{d[:version]}" }.join(' and ')}"
    puts "release: #{tests.size} tests passed against the packed #{build[:target]} static and shared library#{with}"
  end

  # Builds `smoke` (one C file using the public API) for `build`'s Linux
  # target against its static and its shared library, and runs both in a
  # container of that architecture: under qemu for the other one. Docker
  # must be usable by the current user.
  def container_smoke!(build, smoke, dependencies: [])
    target = build[:target]
    dir = build[:dir].join('smoke')
    FileUtils.mkdir_p(dir)
    include = build[:dir].join('include')
    others = dependency_libraries(dependencies, target)
    includes = [include, *others.map { |other| other[:include] }].map { |path| "-I#{path}" }
    target.program([smoke, build[:archive], *others.map { |other| other[:archive] }], into: dir.join('smoke-static'),
                                                                                       flags: ['-O2', '-static', *includes])
    # The dependencies' shared libraries go beside the program, which finds
    # them through $ORIGIN inside the container.
    others.each { |other| FileUtils.cp(other[:shared], dir) }
    # zig's linker has no -l:<file>; the path records the soname all the same.
    target.program([smoke, build[:shared], *others.map { |other| dir.join(other[:shared].basename) }],
                   into: dir.join('smoke-shared'), flags: ['-O2', *includes, '-Wl,-rpath,$ORIGIN/../lib', '-Wl,-rpath,$ORIGIN'])
    platform = target.container_platform
    out = capture!('docker', 'run', '--rm', '--platform', platform, '-v', "#{build[:dir]}:/r:ro", 'alpine:3',
                   'sh', '-c', '/r/smoke/smoke-static && LD_LIBRARY_PATH=/r/lib:/r/smoke /r/smoke/smoke-shared')
    puts "release: #{target.name} in a #{platform} container, static and shared: #{out.lines.map(&:strip).uniq.join('; ')}"
  end

  # ------------------------------------------------------------------
  # WebAssembly (decisions 4 and 6)

  WASM = 'wasm32-freestanding'

  # The standalone module <out>/wasm32-freestanding/<name>.wasm: the
  # amalgamation and the platform amalgamation <name>_wasm.c (the module's
  # allocator among it), linked with no entry point, exporting the API, the
  # platform's functions included, and its memory, and importing nothing.
  # zig's default wasm CPU has bulk memory, so copies need no memcpy
  # (decision 16).
  #
  # A library that builds on others in the same release (`uses`, Projects)
  # ships one module with them, since a module cannot call into another's
  # memory: their portable amalgamations, its own, and its wasm platform
  # amalgamation, which stands in for theirs (decision 19).
  #
  # The modules are for browsers, which supply no imports. A `libc`
  # library's module takes its C library from wasi-libc, compiled in, and
  # must still import nothing (verify_wasm!): its wasm platform files define
  # whatever WASI functions wasi-libc would import (decision 20). It exports
  # _initialize beside the API, which runs the C library's constructors; a
  # host calls it once first, as the web binding does. `link_flags` go to
  # the linker beside those (the web binding exports its function table).
  def build_wasm(project, out, uses: [], link_flags: [])
    api_target = Toolchain::Target.release(WASM)
    target = project.libc ? Toolchain::Target.zig('wasm32-wasi') : api_target
    dir = out.join(api_target.name, project.name)
    FileUtils.rm_rf(dir)
    work = dir.join('work')
    platform = project.platform_amalgamation('wasm')
    release_fail!("#{platform.basename} is missing: run mise run amalgamate") unless platform.file?
    sources = [*uses.map { |used| [used.amalgamation, used] }, [project.amalgamation, project], [platform, project]]
    objects = sources.map do |source, owner|
      target.compile(source, into: work.join("#{source.basename('.c')}.o"),
                             includes: [project.header.dirname, *project.includes, *uses.map { |used| used.header.dirname }],
                             defines: ["#{project.api_macro}=__attribute__((visibility(\"default\")))"],
                             flags: ['-g0', *owner.cflags])
    end
    exports = [*uses, project].flat_map { |library| api_functions(library, target: api_target) }.uniq.sort
    wasm = target.wasm_module(objects, into: dir.join("#{project.name}.wasm"), exports: exports,
                                       flags: [*(project.libc ? %w[-mexec-model=reactor] : []), *link_flags]).path
    FileUtils.mkdir_p(dir.join('include'))
    [*uses, project].each { |library| FileUtils.cp(library.header, dir.join('include')) }
    { target: api_target, dir: dir, wasm: wasm, extra: [wasm], asset: 'wasm32', exports: exports,
      initialize: project.libc, triple: target.triple, cflags: target.cflags + %w[-g0] }
  end

  # The imports and exports of a wasm module, as [[module, name, kind]] and
  # [[name, kind]], read from its binary: the import section (2) and the
  # export section (7).
  def wasm_interface(path)
    bytes = path.binread.bytes
    release_fail!("#{path} is not a wasm module") unless bytes[0, 4] == [0, 0x61, 0x73, 0x6d]
    at = 8
    leb = lambda do
      value = 0
      shift = 0
      loop do
        byte = bytes[at]
        at += 1
        value |= (byte & 0x7f) << shift
        shift += 7
        break if byte < 0x80
      end
      value
    end
    name = lambda do
      length = leb.call
      text = bytes[at, length].pack('C*').force_encoding('UTF-8')
      at += length
      text
    end
    kinds = %w[function table memory global tag]
    imports = []
    exports = []
    while at < bytes.size
      id = bytes[at]
      at += 1
      size = leb.call
      finish = at + size
      if id == 2
        leb.call.times do
          module_name = name.call
          field = name.call
          kind = bytes[at]
          at += 1
          imports << [module_name, field, kinds[kind]]
          limits = lambda do
            flags = leb.call
            leb.call
            leb.call if flags & 1 == 1
          end
          case kind
          when 0 then leb.call               # a function: its type index
          when 1 then at += 1; limits.call   # a table: its element type, its limits
          when 2 then limits.call            # a memory: its limits
          when 3 then at += 2                # a global: its value type, mutability
          else at += 1                       # a tag: its attribute, then its type
               leb.call
          end
        end
      elsif id == 7
        leb.call.times do
          export = name.call
          kind = bytes[at]
          at += 1
          leb.call
          exports << [export, kinds[kind]]
        end
      end
      at = finish
    end
    [imports, exports]
  end

  # The module imports nothing and exports exactly the API (its own and that
  # of the libraries it holds), the platform's functions, its memory, and a
  # libc module's _initialize; then `test`, a lambda from the module's path to a
  # command, runs it.
  def verify_wasm!(build, test: nil)
    imports, exports = wasm_interface(build[:wasm])
    release_fail!("#{build[:wasm].basename} imports #{imports.map { |i| i.first(2).join('.') }.join(', ')}") unless imports.empty?
    expected = build[:exports].map { |name| [name, 'function'] } + [%w[memory memory]]
    expected << %w[_initialize function] if build[:initialize]
    expect_equal!("#{build[:wasm].basename} exports", exports.sort, expected.sort)
    puts "release: #{build[:wasm].basename}: imports nothing, exports the #{build[:exports].size} functions and memory" \
         "#{build[:initialize] ? " (and _initialize, the C library's constructors)" : ''}"
    capture!(*test.call(build[:wasm])).lines.each { |line| puts "release: #{line.strip}" } if test
  end

  # ------------------------------------------------------------------
  # Packing

  # A deterministic .tar.gz of `dirname` under `parent`: sorted entries,
  # one mtime, owner and group 0, no timestamp or name in the gzip header.
  def tarball(parent, dirname, out, epoch)
    tar = Toolchain::Tool[:tar].run('--sort=name', "--mtime=@#{epoch}", '--owner=0', '--group=0', '--numeric-owner',
                                    '--mode=u=rwX,go=rX', '--format=gnu', '-C', parent, '-cf', '-', dirname, binary: true)
    out.binwrite(Toolchain::Tool[:gzip].run('-n', '-9', stdin: tar, binary: true))
    out
  end

  def sha256_tree(dir)
    Dir[dir.join('**/*').to_s].sort.select { |path| File.file?(path) && !File.symlink?(path) }.to_h do |path|
      [Pathname.new(path).relative_path_from(dir).to_s, Digest::SHA256.file(path).hexdigest]
    end
  end

  # Stages and packs one library's assets into `assets`: its source
  # tarball, a tarball per build, and its manifest last. The release writes
  # one SHA256SUMS for every library's assets.
  def pack(project, version:, builds:, sources:, readme:, assets:, commit:, epoch:, dependencies: [], notices: {})
    staging = assets.join('staging', project.name)
    FileUtils.mkdir_p(staging)
    base = "#{project.name}-#{version}"
    packed = []
    manifest_targets = {}

    source_dir = staging.join("#{base}-src")
    FileUtils.mkdir_p(source_dir)
    (sources + [Release::REPO.join('LICENSE'), readme]).each { |file| FileUtils.cp(file, source_dir) }
    notices.each { |name, file| FileUtils.cp(file, source_dir.join(name)) }
    packed << tarball(staging, source_dir.basename, assets.join("#{base}-src.tar.gz"), epoch)

    builds.each do |build|
      target = build[:target]
      label = build[:asset] || target.name
      staged = staging.join("#{base}-#{label}")
      FileUtils.mkdir_p(staged)
      FileUtils.cp_r(build[:dir].join('include'), staged)
      FileUtils.cp_r(build[:dir].join('lib'), staged) if build[:dir].join('lib').directory?
      build[:extra]&.each { |file| FileUtils.cp(file, staged) }
      FileUtils.cp(Release::REPO.join('LICENSE'), staged)
      notices.each { |name, file| FileUtils.cp(file, staged.join(name)) }
      packed << tarball(staging, staged.basename, assets.join("#{base}-#{label}.tar.gz"), epoch)
      manifest_targets[label] = {
        'triple' => build[:triple] || target.triple,
        'cflags' => build.fetch(:cflags),
        'files' => sha256_tree(staged)
      }
    end

    manifest = assets.join("#{base}.json")
    manifest.write("#{JSON.pretty_generate(
      'name' => project.name,
      'version' => version,
      'commit' => commit,
      'source_date_epoch' => epoch.to_i,
      'zig' => Toolchain::Tool[:zig].identity,
      'api' => Digest::SHA256.file(project.api).hexdigest,
      **(dependencies.empty? ? {} : { 'dependencies' => dependencies.to_h { |d| [d[:name], d[:version]] } }),
      'targets' => manifest_targets,
      'assets' => packed.to_h { |file| [file.basename.to_s, Digest::SHA256.file(file).hexdigest] }
    )}\n")
    packed << manifest
    FileUtils.rm_rf(staging)
    packed
  end

  # ------------------------------------------------------------------
  # The command

  # One library of a release: `project`, its `tests` against the packed
  # library ([label, inputs, arguments], host_tests!), its container
  # `smoke` program, the `sources` of its source tarball, the libraries of
  # the same release it builds on (`uses`, by name), and, when it ships a
  # wasm module, `wasm_test`, a lambda from the module's path to the command
  # that tests it (true for none).
  #
  # `libc_imports` is a lambda from a target to the C library functions a
  # `libc` library may import there (verify_native!). `notices` are the
  # licenses of the code it bundles, by file name (`LICENSE.quickjs`), in
  # every tarball beside the repository's LICENSE.
  Library = Data.define(:project, :tests, :smoke, :sources, :uses, :wasm_test, :libc_imports, :notices) do
    def initialize(project:, tests:, smoke:, sources:, uses: [], wasm_test: nil, libc_imports: ->(_target) { [] },
                   notices: {})
      super
    end

    def name = project.name
  end

  # One program of a release, beside its libraries: built from `sources`
  # (C files, compiled with `includes`) for each native target with zig cc,
  # statically where the target's C library allows it (musl on Linux), so
  # it loads nothing but the platform's runtime (libSystem on macOS). Its
  # `smoke` (lists of arguments) runs from a directory holding `files`
  # ({name => text}), on this machine and in a container of each Linux
  # target; each must exit 0. It is packed as
  # <asset>-<version>-<target>.tar.gz, one directory holding bin/<name>,
  # LICENSE, its notices and the README, which is what `mise install` of the release
  # repository's github: backend takes: an asset named after the
  # repository wins its choice among the release's archives. A source is a
  # path, or a path and the flags it compiles with besides the program's
  # (a vendored library's own, such as QuickJS's). A target builds the
  # portable sources and its own platform files (PlatformFiles: `clock_macos.c`
  # only for macOS). A `library` ({name:, sources:, headers:, undefined:}),
  # when given, is a static archive built beside it for each target, from
  # sources given as the program's are (reusing the program's objects for
  # the same entries), that may leave undefined only `undefined` and the
  # platform's runtime; the tarball holds it as lib/<name> and its headers
  # in include/. `notices` are the licenses of the code it bundles, by file
  # name (`LICENSE.fdlibm`), in every tarball beside the repository's
  # LICENSE, as a Library's are. `includes` may also be a target => paths
  # callable; `link_flags` is a target => flags callable, for a pinned
  # prebuilt SDK linked into the program only.
  Program = Data.define(:name, :asset, :sources, :includes, :smoke, :files, :library, :notices, :link_flags) do
    def initialize(library: nil, notices: {}, link_flags: ->(_target) { [] }, **fields)
      super(library: library, notices: notices, link_flags: link_flags, **fields)
    end
  end

  def build_program(program, target_name, out)
    target = Toolchain::Target.release(target_name)
    dir = out.join(target_name)
    FileUtils.rm_rf(dir)
    flags = %w[-std=c11 -O2 -g0]
    includes = program.includes.respond_to?(:call) ? program.includes.call(target) : program.includes
    link_flags = program.link_flags.call(target)
    compiled = {}
    compile = lambda do |entries|
      entries.select { |entry| PlatformFiles.select([Array(entry).first], target: target).any? }.map do |entry|
        compiled[entry] ||= begin
          source, own = entry.is_a?(Array) ? entry : [entry, []]
          object = dir.join('work', "#{compiled.size}-#{File.basename(source, '.c')}.o")
          target.compile(source, into: object, includes: includes, flags: flags + own)
          object.to_s
        end
      end
    end
    binary = dir.join('bin', program.name)
    # Archives follow the objects that reference them, before the final
    # platform libraries. -s leaves out symbols and debug information.
    target.program([*compile.call(program.sources), *link_flags], into: binary, flags: %w[-O2 -g0 -s])
    library = program.library && target.archive(compile.call(program.library[:sources]),
                                                into: dir.join('lib', program.library[:name]).to_s)
    FileUtils.rm_rf(dir.join('work'))
    { target: target, dir: dir, binary: binary, library: library }
  end

  def verify_program!(program, build)
    Toolchain::Binary.new(build[:binary]).must_be_for!(build[:target]).must_load_only!([])
    puts "release: #{build[:target].name}: #{program.name} loads nothing but the platform's runtime; architecture right"
    return unless (library = build[:library])

    # An archive's members name each other's symbols as undefined; what none of them defines is what it needs.
    needed = library.undefined - library.defined - program.library[:undefined] - library.format.runtime_undefined(shared: false)
    release_fail!("#{library.basename} for #{build[:target].name} leaves undefined: #{needed}") unless needed.empty?
    puts "release: #{build[:target].name}: #{library.basename} needs no more than #{program.library[:undefined].join(', ')}"
  end

  def smoke_directory(program, build)
    dir = build[:dir].join('smoke')
    FileUtils.rm_rf(dir)
    FileUtils.mkdir_p(dir)
    program.files.each { |name, text| dir.join(name).write(text) }
    dir
  end

  # Runs the smoke on this machine, which must be the build's target.
  def program_host_smoke!(program, build)
    dir = smoke_directory(program, build)
    program.smoke.each { |arguments| capture!(build[:binary].to_s, *arguments, chdir: dir.to_s) }
    puts "release: #{program.name} #{build[:target].name}: #{program.smoke.size} commands ran on this machine"
  end

  # Runs the smoke in an Alpine container of the build's Linux target (under
  # qemu for the other architecture): the binary is static, so musl or not,
  # nothing but the kernel is needed.
  def program_container_smoke!(program, build)
    smoke_directory(program, build)
    script = program.smoke.map { |arguments| (["/r/bin/#{program.name}"] + arguments).shelljoin }.join(' && ')
    platform = build[:target].container_platform
    capture!('docker', 'run', '--rm', '--platform', platform, '-v', "#{build[:dir]}:/r", '-w', '/r/smoke', 'alpine:3',
             'sh', '-c', script)
    puts "release: #{program.name} #{build[:target].name} in a #{platform} container: #{program.smoke.size} commands ran"
  end

  def pack_program(program, version:, builds:, readme:, assets:, commit:, epoch:)
    staging = assets.join('staging', program.asset)
    FileUtils.mkdir_p(staging)
    base = "#{program.asset}-#{version}"
    packed = []
    targets = {}
    builds.each do |build|
      staged = staging.join("#{base}-#{build[:target].name}")
      FileUtils.mkdir_p(staged.join('bin'))
      FileUtils.cp(build[:binary], staged.join('bin'))
      if build[:library]
        FileUtils.cp_r(build[:dir].join('lib'), staged)
        FileUtils.mkdir_p(staged.join('include'))
        program.library[:headers].each { |header| FileUtils.cp(header, staged.join('include')) }
      end
      FileUtils.cp(Release::REPO.join('LICENSE'), staged)
      program.notices.each { |name, file| FileUtils.cp(file, staged.join(name)) }
      FileUtils.cp(readme, staged.join('README.md'))
      packed << tarball(staging, staged.basename, assets.join("#{staged.basename}.tar.gz"), epoch)
      targets[build[:target].name] = { 'triple' => build[:target].triple, 'files' => sha256_tree(staged) }
    end
    manifest = assets.join("#{base}.json")
    manifest.write("#{JSON.pretty_generate(
      'name' => program.name, 'asset' => program.asset, 'version' => version, 'commit' => commit,
      'source_date_epoch' => epoch.to_i, 'zig' => Toolchain::Tool[:zig].identity, 'targets' => targets,
      'assets' => packed.to_h { |file| [file.basename.to_s, Digest::SHA256.file(file).hexdigest] }
    )}\n")
    FileUtils.rm_rf(staging)
    packed + [manifest]
  end

  # Builds, verifies, smoke-tests and packs `program` for every native target.
  def release_program(program, version:, out:, containers:, readme:, assets:, commit:, epoch:)
    builds = NATIVE_TARGETS.map { |name| build_program(program, name, out.join('targets', program.asset)) }
    builds.each { |build| verify_program!(program, build) }
    host = builds.find { |build| build[:target] == Toolchain::Host.current.target }
    program_host_smoke!(program, host) if host
    if containers
      builds.select { |build| build[:target].container_platform }.each { |build| program_container_smoke!(program, build) }
    else
      puts "release: --skip-containers: no Linux container smoke test of #{program.name} ran"
    end
    pack_program(program, version: version, builds: builds, readme: readme, assets: assets, commit: commit, epoch: epoch)
  end

  # Stages 3 to 5 of a release for `libraries`, each after those it uses:
  # build every native target and the wasm module, verify them, and pack
  # them into <out>/assets/ with one SHA256SUMS. `dependencies` are fetched
  # releases of other projects (fetch_dependency!). Answers the assets,
  # SHA256SUMS last. A release calls it between tagging and publishing; on
  # its own it is a dry run of the build without the checks.
  def build_libraries(libraries, version:, out:, containers:, readme:, commit:, epoch:, dependencies: [], programs: [])
    assets = out.join('assets')
    FileUtils.rm_rf(assets)
    packed = []
    built = {}
    libraries.each do |library|
      project = library.project
      used = library.uses.map { |name| built.fetch(name) { release_fail!("#{library.name} uses #{name}, which comes later") } }
      others = dependencies + used.map { |entry| entry[:dependency] }
      external = others.flat_map { |other| api_functions(other[:api]) }.uniq.sort
      targets = out.join('targets', project.name)
      natives = NATIVE_TARGETS.map { |name| build_native(project, name, version, targets, dependencies: others) }
      natives.each do |build|
        verify_native!(project, build, external: external, libc: library.libc_imports.call(build[:target]))
      end
      host = natives.find { |build| build[:target] == Toolchain::Host.current.target }
      host_tests!(project, host, library.tests, dependencies: others) unless library.tests.empty?
      if containers
        natives.select { |build| build[:target].container_platform }
               .each { |build| container_smoke!(build, library.smoke, dependencies: others) }
      else
        puts "release: --skip-containers: no Linux container smoke test of #{project.name} ran"
      end
      builds = natives
      if library.wasm_test
        wasm = build_wasm(project, out.join('targets'), uses: used.map { |entry| entry[:project] })
        verify_wasm!(wasm, test: library.wasm_test == true ? nil : library.wasm_test)
        builds += [wasm]
      end
      packed += pack(project, version: version, builds: builds, sources: library.sources, readme: readme,
                              assets: assets, commit: commit, epoch: epoch, dependencies: others,
                              notices: library.notices)
      built[library.name] = {
        project: project,
        dependency: { name: project.name, version: version, api: project.api,
                      targets: natives.to_h { |build| [build[:target].name, build[:dir]] } }
      }
    end
    programs.each do |program|
      packed += release_program(program, version: version, out: out, containers: containers, readme: readme,
                                         assets: assets, commit: commit, epoch: epoch)
    end
    FileUtils.rm_rf(assets.join('staging'))
    sums = Release.write_sha256sums(packed.map(&:to_s), assets.join('SHA256SUMS'))
    packed + [Pathname.new(sums)]
  end
  
  # `mise run release -- <version> [--publish] [--skip-containers]` for a C
  # project's libraries, released together under one tag. The stages (ADR
  # 0001, "The release command"):
  #
  # 1. check: a clean main in step with origin, the tag free, the changelog,
  #    the project's `checks` (its amalgamations and test suite);
  # 2. version: the version macros set and `regenerate` run when they
  #    differ; with --publish, committed as release(<dir>): v<version> and
  #    tagged; a dry run restores the files instead;
  # 3. build every native target of each library, and its wasm module;
  # 4. verify: symbols, architectures, `tests` against the packed libraries
  #    of this machine's target, `smoke` in a container for each Linux
  #    target, the wasm module's interface and its test;
  # 5. pack: deterministic tarballs, a manifest per library and one
  #    SHA256SUMS in build/release/<version>/assets/;
  # 6. publish (--publish): push the commit and tag, then the snapshot to
  #    the project's release repository and the GitHub release there
  #    (Release.push_and_release!).
  #
  # A failure after the commit and tag, before anything is pushed, undoes
  # them. The first library's version macros are the release's.
  #
  # A library that `uses` another of the same release is built against it:
  # its libraries leave that one's API functions undefined, its shared
  # library names that one's, and its tests and smoke link both (decision
  # 17's rules, without a download). `dependencies` (CRelease::Dependency)
  # are libraries of other projects, released before: fetched and matched
  # against HEAD in the check stage, and treated the same way.
  #
  # `--build-only` runs stages 3 to 5 alone, for a look at the packaging
  # before a release: no checks, no version set, nothing committed, into
  # build/release/<version>/ all the same.
  def release(libraries:, directory:, title:, argv:, checks:, regenerate:, readme:, dependencies: [], programs: [])
    publish = !argv.delete('--publish').nil?
    containers = argv.delete('--skip-containers').nil?
    build_only = !argv.delete('--build-only').nil?
    release_fail!("usage: mise run release -- <version> [--publish | --build-only] [--skip-containers]") unless argv.size == 1
    version = argv.first
    prefix = "#{directory}/"
    first = libraries.first.project
    require_tools!(containers: containers)
    if build_only
      release_fail!('--build-only publishes nothing; leave out --publish') if publish
      out = first.root.join('build/release', version)
      fetched = dependencies.map { |dependency| fetch_dependency!(dependency, out) }
      assets = build_libraries(libraries, version: version, out: out, containers: containers, readme: readme,
                                          commit: Release.git('rev-parse', 'HEAD').to_s.strip,
                                          epoch: Release.git('show', '-s', '--format=%ct', 'HEAD').to_s.strip,
                                          dependencies: fetched, programs: programs)
      puts "release: built #{libraries.map(&:name).join(', ')} #{version} without the checks or a version set; " \
           "#{assets.size} assets in #{out.join('assets').relative_path_from(Release::REPO)}"
      return
    end

    # 1. Check.
    Release.check_tree!(scope: [directory, 'mise'])
    tag = Release.check_version!(prefix, version)
    release_fail!("#{version} is a prerelease; C releases are MAJOR.MINOR.PATCH") if Release.parse_version(version)[3]
    Release.check_changelog!(prefix: prefix, version: version)
    Release.check_snapshot!(directory)
    checks.each { |command| Release.run(*command, chdir: first.root) }

    out = first.root.join('build/release', version)
    fetched = dependencies.map { |dependency| fetch_dependency!(dependency, out) }
    notes = out.join('notes.md')
    FileUtils.mkdir_p(out)
    notes.write(Release.notes(prefix: prefix, version: version, title: title))
    subject = "release(#{directory}): v#{version}"
    changed = []
    committed = false
    tagged = false
    pushing = false # from the push on, origin may have the tag
    pushed = false
    begin
      # 2. Version.
      if header_version(first) != version
        set_header_version!(first, version)
        regenerate.each { |command| Release.run(*command, chdir: first.root) }
        changed = Release.git('status', '--porcelain').to_s.lines.map { |line| line[3..].strip }
      end
      if publish
        if changed.empty?
          Release.run('git', 'tag', '--annotate', '--cleanup=verbatim', tag, '--file', notes.to_s)
        else
          Release.commit_and_tag!(paths: changed.map { |path| Release::REPO.join(path) }, subject: subject,
                                  tag: tag, notes_file: notes)
          committed = true
        end
        tagged = true
      end
      commit = Release.git('rev-parse', 'HEAD').to_s.strip
      epoch = Release.git('show', '-s', '--format=%ct', 'HEAD').to_s.strip

      # 3. Build, 4. verify, 5. pack.
      assets = out.join('assets')
      assets_list = build_libraries(libraries, version: version, out: out, containers: containers, readme: readme,
                                                commit: commit, epoch: epoch, dependencies: fetched, programs: programs)

      unless publish
        puts <<~DRY
          release: dry run for #{libraries.map(&:name).join(' and ')} #{version} passed; nothing was committed, tagged or uploaded.
            would tag:     #{tag}
            assets:        #{assets_list.map { |file| file.basename.to_s }.join(', ')}
            in:            #{assets.relative_path_from(Release::REPO)}
            notes:         #{notes.relative_path_from(Release::REPO)}
          Publish with: mise run //#{directory}:release -- #{version} --publish
        DRY
        return
      end

      # 6. Publish.
      pushing = true
      Release.push_and_release!(tag: tag, title: title, notes_file: notes, assets: assets_list)
      pushed = true
      puts "release: published #{libraries.map(&:name).join(' and ')} #{version}, tagged #{tag}"
    ensure
      if tagged && !pushed && pushing && Release.pushed?(tag) != false
        warn "release: #{tag} may be on origin, so the local commit and tag stay; check, and finish with: " \
             "mise run release:mirror -- #{tag} --assets #{out.join('assets').relative_path_from(Release::REPO)}"
      elsif tagged && !pushed
        if committed
          Release.undo_commit_and_tag!(subject: subject, tag: tag)
        else
          Release.git('tag', '--delete', tag)
        end
        warn "release: undid the local #{committed ? 'commit and ' : ''}tag #{tag}; nothing was pushed"
      end
      unless committed
        changed.each { |path| Release.git('checkout', '--', path) }
      end
    end
  rescue Toolchain::Error => e
    release_fail!(e.message)
  end
end
