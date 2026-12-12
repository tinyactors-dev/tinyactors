# frozen_string_literal: true

require 'fileutils'
require 'json'
require 'open3'
require 'optparse'
require 'pathname'
require 'rexml/document'
require 'rexml/formatters/pretty'
require 'time'

REPO = Pathname.new(__dir__).join('../../../../..').expand_path
require REPO.join('mise/lib/toolchain').to_s

SITE = Pathname.new(__dir__).join('../..').expand_path
DIR = Pathname.new(__dir__).expand_path
BUILD = SITE.join('build/real-libraries')
BUNDLES = BUILD.join('bundles')
SCHEMA = REPO.join('website/kit/schema/bars.xsd')

IBEX_TAG = 'standalone-v0.1.1'
IBEX_TARGETS = {
  'x86_64-linux' => 'linux-x64',
  'aarch64-linux' => 'linux-arm64',
  'aarch64-macos' => 'macos-arm64',
}.freeze

LIBRARIES = [
  { id: 'zod', label: 'Zod v4', file: 'zod.ts' },
  { id: 'react', label: 'React 19', file: 'react.jsx', alias_react_edge: true },
  { id: 'xstate', label: 'XState v6', file: 'xstate.js' },
  { id: 'diff', label: 'jsdiff', file: 'diff.js' },
  { id: 'valibot', label: 'Valibot', file: 'valibot.ts' },
  { id: 'preact', label: 'Preact 11', file: 'preact.jsx' },
  { id: 'marked', label: 'Marked', file: 'marked.js' },
  { id: 'semver', label: 'Semver', file: 'semver.js' },
  { id: 'yaml', label: 'YAML', file: 'yaml.js' },
].freeze

ENGINE_LABELS = {
  'tinyscript' => 'tinyscript (native)',
  'ibex' => 'Ibex (interpreter)',
  'quickjs-wasi' => 'quickjs-wasi',
  'djs' => 'djs',
  'tinyscript-wasm' => 'tinyscript (wasm)',
  'node' => 'Node.js (V8 JIT)',
  'hermes' => 'Hermes',
}.freeze

options = {
  engines: %w[tinyscript ibex],
  libs: nil,
  out: nil,
  cold_boot: false,
}

OptionParser.new do |opts|
  opts.banner = 'Usage: measure.rb [options]'
  opts.on('--engines LIST', 'Comma-separated engines (tinyscript,ibex,quickjs-wasi,djs,tinyscript-wasm,node,hermes,all)') do |v|
    options[:engines] = v == 'all' ? %w[tinyscript ibex quickjs-wasi djs tinyscript-wasm] : v.split(',').map(&:strip)
  end
  opts.on('--libs LIST', 'Comma-separated library subset (e.g. zod,react,xstate)') do |v|
    options[:libs] = v.split(',').map(&:strip)
  end
  opts.on('--out PATH', 'Output XML file (validated against kit/schema/bars.xsd)') { |v| options[:out] = Pathname.new(v).expand_path(SITE) }
  opts.on('--cold-boot', 'Also measure cold process startup and peak RSS for CLI engines') { options[:cold_boot] = true }
end.parse!

options[:engines].each do |eng|
  abort("unknown engine #{eng.inspect}; valid: #{ENGINE_LABELS.keys.join(', ')}") unless ENGINE_LABELS.key?(eng)
end

selected_libs = if options[:libs]
                  LIBRARIES.select { |l| options[:libs].include?(l[:id]) }.tap do |matched|
                    abort("unknown --libs filter #{options[:libs].join(',')}") if matched.empty?
                  end
                else
                  LIBRARIES
                end

out_path = options[:out] || if options[:engines] == %w[tinyscript ibex]
                              SITE.join('data/real-libraries-ibex.xml')
                            elsif options[:engines] == %w[tinyscript quickjs-wasi djs tinyscript-wasm]
                              SITE.join('data/real-libraries.xml')
                            else
                              BUILD.join("results-#{options[:engines].join('-')}.xml")
                            end

def run_cmd!(*cmd, chdir: REPO)
  out, status = Open3.capture2e(*cmd.map(&:to_s), chdir: chdir.to_s)
  raise "command failed (#{status.exitstatus}): #{cmd.join(' ')}\n#{out}" unless status.success?

  out
end

def capture_stdout!(*cmd, chdir: REPO)
  out, err, status = Open3.capture3(*cmd.map(&:to_s), chdir: chdir.to_s)
  raise "command failed (#{status.exitstatus}): #{cmd.join(' ')}\n#{err}\n#{out}" unless status.success?

  out
end

def parse_json_line(stdout)
  stdout.lines.reverse_each do |line|
    trimmed = line.strip
    next if trimmed.empty?

    begin
      return JSON.parse(trimmed)
    rescue JSON::ParserError
      next
    end
  end
  raise "no JSON output in:\n#{stdout[0, 300]}"
end

def ensure_ibex_binary!
  return Pathname.new(ENV['IBEX_BIN']) if ENV['IBEX_BIN'] && File.executable?(ENV['IBEX_BIN'])

  host_key = Toolchain::Host.current.to_s
  ibex_target = IBEX_TARGETS.fetch(host_key) do
    raise "no prebuilt Ibex release binary for #{host_key}; set IBEX_BIN to a locally built ibex binary"
  end
  cache_dir = BUILD.join("ibex-#{IBEX_TAG}")
  bin = cache_dir.join(ibex_target, 'ibex')
  return bin if bin.executable?

  FileUtils.mkdir_p(cache_dir)
  archive = cache_dir.join("ibex-stubs-#{ibex_target}.tar.gz")
  url = "https://github.com/expo/ibex/releases/download/#{IBEX_TAG}/ibex-stubs-#{ibex_target}.tar.gz"
  puts "real-libraries: downloading Ibex #{IBEX_TAG} (#{ibex_target})..."
  run_cmd!('curl', '-fsSL', url, '-o', archive)
  run_cmd!(Toolchain::Tool[:tar].path, '-xzf', archive, '-C', cache_dir)
  raise "expected #{bin} inside #{archive}" unless bin.executable?

  bin
end

def ensure_hermes_binary!
  bin = ENV['HERMES_BIN']
  return Pathname.new(bin) if bin && File.executable?(bin)

  abort('hermes engine requires HERMES_BIN pointing to a built Hermes CLI binary (https://github.com/facebook/hermes)')
end

clang = Toolchain::Tool[:clang].path
node = Toolchain::Tool[:node].path
sxml = Toolchain::Tool[:sxml].path
FileUtils.mkdir_p(BUNDLES)

# 1. Install pinned npm benchmark packages if missing.
unless DIR.join('node_modules/zod/package.json').file?
  puts 'real-libraries: installing pinned npm packages...'
  run_cmd!('npm', 'install', '--no-audit', '--no-fund', chdir: DIR)
end

esbuild = DIR.join('node_modules/.bin/esbuild')
use_bun = !esbuild.executable?

# 2. Build tinyscript library & CLI (and WASM runtime if tinyscript-wasm is requested).
ts_root = REPO.join('tinyscript')
ts_build = BUILD.join('ts')
ts_rel = ts_build.relative_path_from(ts_root).to_s
ts_bin = ts_build.join('tinyscript')
ts_lib = ts_build.join('libtinyscript.a')
native_bin = BUILD.join('native')

if options[:engines].include?('tinyscript') || options[:engines].include?('tinyscript-wasm')
  FileUtils.mkdir_p(ts_build)
  goals = %w[library tinyscript]
  goals << 'runtimes' if options[:engines].include?('tinyscript-wasm')
  puts "real-libraries: building tinyscript (#{goals.join(', ')})..."
  run_cmd!('ruby', '-I', ts_root.join('mise/lib'), '-I', REPO.join('mise/lib'),
           ts_root.join('mise/tasks/build'), '--build', ts_rel, *goals, chdir: ts_root)
  run_cmd!(clang, '-O2', '-std=c11', '-Wall', '-Wextra', '-Werror',
           "-I#{ts_root.join('include')}", DIR.join('native.c'), ts_lib, '-o', native_bin)
end

# 3. Ensure playground node_modules if quickjs-wasi or djs is requested.
if options[:engines].include?('quickjs-wasi') || options[:engines].include?('djs')
  playground = SITE.join('examples/playground')
  run_cmd!('npm', 'ci', '--no-audit', '--no-fund', chdir: playground) unless playground.join('node_modules/.package-lock.json').file?
end

ibex_bin = options[:engines].include?('ibex') ? ensure_ibex_binary! : nil
hermes_bin = options[:engines].include?('hermes') ? ensure_hermes_binary! : nil

# 4. Bundle selected real libraries identically and create a JS warm-call driver for CLI engines.
selected_libs.each do |lib|
  src = DIR.join(lib[:file])
  bundle = BUNDLES.join("#{lib[:id]}-bundle.mjs")
  if use_bun
    entry = src
    if lib[:alias_react_edge]
      entry = DIR.join(".#{lib[:id]}-edge.tmp.jsx")
      entry.write(src.read.gsub('react-dom/server.browser', 'react-dom/server.edge'))
    end
    begin
      args = ['bun', 'build', entry, '--target=browser', '--format=esm',
              '--define', 'process.env.NODE_ENV="production"', '--outfile', bundle]
      args.insert(-3, '--conditions=edge-light') if lib[:alias_react_edge]
      run_cmd!(*args, chdir: DIR)
    ensure
      entry.delete if lib[:alias_react_edge] && entry.exist?
    end
  else
    args = [esbuild, src, '--bundle', '--format=esm',
            '--define:process.env.NODE_ENV="production"', "--outfile=#{bundle}"]
    if lib[:alias_react_edge]
      args << '--conditions=edge-light'
      args << '--alias:react-dom/server.browser=react-dom/server.edge'
    end
    run_cmd!(*args, chdir: DIR)
  end

  driver = BUNDLES.join("#{lib[:id]}-driver.mjs")
  driver.write(<<~JS)
    #{bundle.read}
    const __w0 = main();
    const __w1 = main();
    if (__w0 !== __w1) throw new Error("non-deterministic checksum: " + __w0 + " vs " + __w1);
    const __times = [];
    for (let __i = 0; __i < 11; __i++) {
      const __t0 = performance.now();
      const __r = main();
      const __t1 = performance.now();
      if (__r !== __w0) throw new Error("checksum drift");
      __times.push(__t1 - __t0);
    }
    __times.sort((a, b) => a - b);
    console.log(JSON.stringify({
      checksum: String(__w0),
      medianMs: Number(__times[5].toFixed(3)),
      minMs: Number(__times[0].toFixed(3)),
    }));
    if (typeof process !== 'undefined' && typeof process.exit === 'function') process.exit(0);
  JS
end

# 5. Measure each library across requested engines and verify exact checksum agreement with Node.js.
results = []
puts "\n=== Real-library warm-call benchmark (median of 11 runs, ms; lower is better) ==="
selected_libs.each do |lib|
  bundle = BUNDLES.join("#{lib[:id]}-bundle.mjs")
  driver = BUNDLES.join("#{lib[:id]}-driver.mjs")
  ref = parse_json_line(capture_stdout!(node, driver))
  row = { id: lib[:id], label: lib[:label], source: "examples/real-libraries/#{lib[:file]}", checksum: ref['checksum'], values: {} }

  options[:engines].each do |eng|
    res = case eng
          when 'tinyscript'
            tsb = BUNDLES.join("#{lib[:id]}.tsb")
            run_cmd!(ts_bin, 'build', '-o', tsb, bundle)
            parse_json_line(capture_stdout!(native_bin, tsb))
          when 'ibex'
            parse_json_line(capture_stdout!(ibex_bin, 'run', driver))
          when 'hermes'
            parse_json_line(capture_stdout!(hermes_bin, '-Xes6-block-scoping', driver))
          when 'quickjs-wasi', 'djs'
            parse_json_line(capture_stdout!(node, DIR.join('wasm-runner.mjs'), eng, bundle))
          when 'tinyscript-wasm'
            wasm = BUNDLES.join("#{lib[:id]}.wasm")
            run_cmd!(ts_bin, 'build', '--target', 'wasm', '--runtime', ts_build.join('tinyscript-runtime.wasm'), '-o', wasm, bundle)
            parse_json_line(capture_stdout!(node, DIR.join('wasm-runner.mjs'), 'tinyscript-wasm', wasm))
          when 'node'
            ref
          end
    if res['checksum'] != ref['checksum']
      raise "#{lib[:id]} checksum mismatch on #{eng}: got #{res['checksum']}, expected #{ref['checksum']}"
    end
    row[:values][eng] = res['medianMs']
  end

  summary = options[:engines].map { |e| "#{e}=#{format('%.2f', row[:values][e])}ms" }.join('  ')
  puts format('  %-8s [ok=%-8s]  %s', lib[:id], row[:checksum], summary)
  results << row
end

cold_results = []
if options[:cold_boot]
  puts "\n=== Cold process startup (console.log(42), median of 15 runs) ==="
  boot_js = BUNDLES.join('boot42.js')
  boot_js.write("console.log(42);\n")
  cmds = []
  if options[:engines].include?('tinyscript')
    boot_tsb = BUNDLES.join('boot42.tsb')
    run_cmd!(ts_bin, 'build', '-o', boot_tsb, boot_js)
    cmds << ['tinyscript (.tsb)', [ts_bin.to_s, boot_tsb.to_s]]
  end
  if ibex_bin
    boot_ibex = BUNDLES.join('boot42-ibex')
    stub = ibex_bin.dirname.join('ibex-stub-cli')
    run_cmd!(ibex_bin, 'build', '--stub', stub, '-o', boot_ibex, boot_js) if stub.file?
    cmds << ['Ibex (standalone .ibc)', [boot_ibex.to_s]] if boot_ibex.executable?
  end
  if options[:engines].include?('tinyscript')
    cmds << ['tinyscript (.js)', [ts_bin.to_s, boot_js.to_s]]
  end
  if ibex_bin
    cmds << ['Ibex (ibex run)', [ibex_bin.to_s, 'run', boot_js.to_s]]
  end
  if hermes_bin
    cmds << ['Hermes (.js)', [hermes_bin.to_s, boot_js.to_s]]
  end
  cmds << ['Node.js (.js)', [node, boot_js.to_s]]
  cmds.each do |label, cmd|
    times = []
    17.times do |i|
      t0 = Process.clock_gettime(Process::CLOCK_MONOTONIC)
      out = capture_stdout!(*cmd)
      dt = (Process.clock_gettime(Process::CLOCK_MONOTONIC) - t0) * 1000.0
      raise "#{label} did not print 42" unless out.include?('42')
      times << dt if i >= 2
    end
    times.sort!
    cold_results << { label: label, median: times[7], min: times[0] }
    puts format('  %-24s median=%5.2f ms  min=%5.2f ms', label, times[7], times[0])
  end
end

# 6. Emit XML validated against website/kit/schema/bars.xsd (requires >= 2 engines).
if options[:engines].size < 2
  puts "\nreal-libraries: skipping bars.xsd XML output (needs at least 2 engines to form a comparison)"
  exit 0
end

def write_bars_xml!(path, about:, competitors:, rows:, sxml:)
  doc = REXML::Document.new
  doc.context[:attribute_quote] = :quote
  doc << REXML::XMLDecl.new('1.0', 'UTF-8')
  root = doc.add_element('comparison', {
    'xmlns' => 'https://www.tinyactors.dev/ns/bars',
    'better' => 'lower',
    'measure' => 'time',
  })
  root.add_element('about').text = about
  competitors.each { |name| root.add_element('competitor').text = name }
  rows.each do |row|
    attrs = { 'id' => row[:id], 'label' => row[:label] }
    attrs['source'] = row[:source] if row[:source]
    el = root.add_element('row', attrs)
    row[:values].each do |v|
      el.add_element('value').text = format('%.2f', v).sub(/\.00\z/, '').sub(/(\.\d)0\z/, '\1')
    end
  end
  FileUtils.mkdir_p(path.dirname)
  formatter = REXML::Formatters::Pretty.new(2)
  formatter.compact = true
  formatter.width = 10_000
  buf = +''
  formatter.write(doc, buf)
  path.write("#{buf}\n")
  run_cmd!(sxml, 'validate', "--schema=#{SCHEMA}", path)
  puts "\nreal-libraries: wrote and validated #{path.relative_path_from(REPO)}"
end

hw = Toolchain::Host.current.hardware
ts_sha = capture_stdout!('git', 'rev-parse', '--short=9', 'HEAD', chdir: REPO).strip
ibex_ver = ibex_bin ? capture_stdout!(ibex_bin, '-V').strip : nil
hermes_ver = hermes_bin ? capture_stdout!(hermes_bin, '--version').lines.first&.strip : nil
date_str = Time.now.utc.strftime('%Y-%m-%d')

engine_desc = options[:engines].map do |eng|
  case eng
  when 'tinyscript' then "tinyscript native C11 (#{ts_sha})"
  when 'ibex' then "Ibex #{IBEX_TAG} (#{ibex_ver})"
  when 'hermes' then "Hermes (#{hermes_ver})"
  when 'quickjs-wasi' then 'quickjs-wasi'
  when 'djs' then 'djs'
  when 'tinyscript-wasm' then "tinyscript merged --target wasm (#{ts_sha})"
  when 'node' then "Node.js #{capture_stdout!(node, '-v').strip}"
  end
end.join(', ')

write_bars_xml!(
  out_path,
  about: "Warm call median in ms (11 runs after 2 warmups, verified identical outputs against Node.js) on #{selected_libs.size} unmodified popular npm libraries (Zod 4.6.7, React 19.3.1 + react-dom/server.edge, XState 6.0.0-beta.8, jsdiff 8.0.4, Valibot 1.6.0, Preact 11.3.0 + preact-render-to-string 6.8.3, Marked 18.4.0, Semver 7.8.6, YAML 2.9.1), measured back-to-back on #{date_str} on #{hw['cores']}-core #{hw['cpu']} (#{hw['arch']}) across #{engine_desc}. Shorter is faster.",
  competitors: options[:engines].map { |eng| ENGINE_LABELS.fetch(eng) },
  rows: results.map { |row| { id: row[:id], label: row[:label], source: row[:source], values: options[:engines].map { |eng| row[:values][eng] } } },
  sxml: sxml,
)

cold_out_path = nil
if cold_results.size >= 2
  cold_out_path = if options[:engines] == %w[tinyscript ibex] && options[:libs].nil?
                    SITE.join('data/cold-boot-ibex.xml')
                  else
                    BUILD.join("cold-boot-#{options[:engines].join('-')}.xml")
                  end
  write_bars_xml!(
    cold_out_path,
    about: "Cold CLI process startup running console.log(42) (median of 15 runs after 2 warmups, ms), measured back-to-back on #{date_str} on #{hw['cores']}-core #{hw['cpu']} (#{hw['arch']}) across #{engine_desc} and Node.js #{capture_stdout!(node, '-v').strip}. Shorter is faster.",
    competitors: cold_results.map { |c| c[:label] },
    rows: [{ id: 'cold-boot', label: 'Cold CLI startup (console.log(42))', values: cold_results.map { |c| c[:median] } }],
    sxml: sxml,
  )
end

data_dir = SITE.join('data')
if out_path.dirname == data_dir || (cold_out_path && cold_out_path.dirname == data_dir)
  run_cmd!(RbConfig.ruby, SITE.join('mise/tasks/facts'), chdir: SITE)
  puts 'real-libraries: refreshed data/facts.xml from updated measurements'
end
