# frozen_string_literal: true

require 'fileutils'
require 'json'
require 'open3'
require 'pathname'
require 'rexml/document'
require 'rexml/formatters/pretty'
require 'time'

REPO = Pathname.new(__dir__).join('../../../../..').expand_path
require REPO.join('mise/lib/toolchain').to_s

SITE = Pathname.new(__dir__).join('../..').expand_path
DIR = Pathname.new(__dir__).expand_path
WORKLOAD = DIR.join('workload.js')
BUILD = SITE.join('build/round-robin')
OUTPUT = DIR.join('results.xml')
SCHEMA = SITE.join('schema/round-robin.xsd')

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

def cpu_model
  if File.readable?('/proc/cpuinfo')
    line = File.readlines('/proc/cpuinfo').find { |l| l.start_with?('model name') }
    return line.split(':', 2).last.strip if line
  end
  'host CPU'
end

clang = Toolchain::Tool[:clang].path
llvm_ar = Toolchain::Tool[:llvm_ar].path
sxml = Toolchain::Tool[:sxml].path
node = Toolchain::Tool[:node].path

ts_build = BUILD.join('ts')
qjs_build = BUILD.join('qjs')
native_bin = BUILD.join('native')
FileUtils.mkdir_p(ts_build)
FileUtils.mkdir_p(qjs_build)

puts 'round-robin: building libtinyscript.a and quickjs-ng...'
ts_rel = ts_build.relative_path_from(REPO.join('tinyscript')).to_s
run_cmd!('make', '-C', REPO.join('tinyscript'), '-j4',
         "BUILD=#{ts_rel}", "CC=#{clang}", "AR=#{llvm_ar}", "SXML=#{sxml}",
         "#{ts_rel}/libtinyscript.a")

qjs_dir = REPO.join('tinyactors-core/third_party/quickjs-ng')
qjs_version = qjs_dir.join('VERSION').read.split.first
qjs_objects = %w[quickjs libregexp libunicode dtoa].map do |name|
  src = qjs_dir.join("#{name}.c")
  obj = qjs_build.join("#{name}.o")
  unless obj.file? && obj.mtime >= src.mtime
    run_cmd!(clang, '-O2', '-D_GNU_SOURCE', %(-DCONFIG_VERSION="#{qjs_version}"),
             '-c', src, '-o', obj)
  end
  obj
end

run_cmd!(clang, '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
         "-I#{REPO.join('tinyscript/include')}", '-isystem', qjs_dir,
         DIR.join('native.c'), ts_build.join('libtinyscript.a'), *qjs_objects,
         '-lm', '-o', native_bin)

rows = []
puts 'round-robin: running tinyscript (100, 100k, 1,000,000 live instances) and quickjs-ng (100, 1,000)...'
native_out = capture_stdout!(native_bin, WORKLOAD)
native_out.each_line do |line|
  next if line.strip.empty?

  row = JSON.parse(line)
  rows << row
  if row['rssBytes']
    rss_mb = (row['rssBytes'].to_f / 1_000_000.0).round(1)
    live_mb = (row['sessionsLiveBytes'].to_f / 1_000_000.0).round(1)
    per_b = (row['sessionsLiveBytes'].to_f / row['sessions']).round(1)
    puts "  #{row['engine']} #{row['scenario']}: live=#{live_mb} MB (#{per_b} B/realm), rss=#{rss_mb} MB, #{row['usPerEvent']} us/ev, checksum=#{row['checksum']}"
  end
end

puts 'round-robin: running quickjs-wasi (100) and djs (100)...'
wasm_out = capture_stdout!(node, DIR.join('wasm.mjs'), WORKLOAD)
wasm_out.each_line do |line|
  next if line.strip.empty?

  rows << JSON.parse(line)
end

by_engine = rows.group_by { |r| r['engine'] }

# Verify identical checksum across all 4 engines on the shared rr-100 run.
ref100 = by_engine.fetch('tinyscript').find { |r| r['scenario'] == 'rr-100' }
%w[tinyscript quickjs-ng djs quickjs-wasi].each do |eng|
  got = by_engine.fetch(eng).find { |r| r['scenario'] == 'rr-100' }
  raise "#{eng} missing rr-100" unless got
  next if got['checksum'] == ref100['checksum']

  raise "#{eng} checksum mismatch on rr-100: #{got['checksum']} vs #{ref100['checksum']}"
end

commit = capture_stdout!('git', 'rev-parse', '--short=8', 'HEAD').strip
today = Time.now.utc.strftime('%Y-%m-%d')
pkg = JSON.parse(SITE.join('examples/playground/package.json').read)
qjs_wasi_ver = pkg.dig('dependencies', 'quickjs-wasi')
djs_ver = pkg.dig('dependencies', '@earendil-works/djs')
node_ver = capture_stdout!(node, '--version').strip

engines_meta = [
  {
    id: 'tinyscript',
    name: 'tinyscript',
    isolation: 'isolated session + shared Program & Engine',
    version: commit,
    primary_scenario: 'rr-1m',
    projected_at_1m: false,
    note: 'Measured directly at 1,000,000 live isolated sessions in one C11 process (one shared Program and Engine, allocator-backed session heaps).',
  },
  {
    id: 'quickjs-ng',
    name: 'QuickJS-ng',
    isolation: 'isolated JSRuntime + JSContext per instance',
    version: qjs_version,
    primary_scenario: 'rr-1k',
    projected_at_1m: true,
    note: 'Measured natively in C11 at 1,000 isolated JSRuntime + JSContext instances; 1,000,000-instance RAM and switching speed projected linearly because 1M instances exceed 8 GB host RAM.',
  },
  {
    id: 'djs',
    name: 'djs',
    isolation: 'isolated WASM Sandbox per instance',
    version: djs_ver,
    primary_scenario: 'rr-100',
    projected_at_1m: true,
    note: 'Measured on Node.js at 100 isolated WASM sandboxes yielding through async host calls; projected linearly above 100 because 1M instances exceed 8 GB host RAM.',
  },
  {
    id: 'quickjs-wasi',
    name: 'quickjs-wasi',
    isolation: 'isolated WASI WebAssembly VM per instance',
    version: qjs_wasi_ver,
    primary_scenario: 'rr-100',
    projected_at_1m: true,
    note: 'Measured on Node.js at 100 isolated WASI WebAssembly instances; projected linearly above 100 because 1M instances exceed 8 GB host RAM.',
  },
]

doc = REXML::Document.new
doc << REXML::XMLDecl.new('1.0', 'UTF-8')
root = doc.add_element('round-robin', {
  'xmlns' => 'https://tinyscript.tinyactors.dev/ns/round-robin',
  'commit' => commit,
  'measured-on' => today,
  'host-ram-gb' => '8',
})
root.add_element('about').text =
  "Measured on #{today} at commit #{commit} on #{cpu_model} (#{node_ver}, 8 GB orb, -O2): " \
  "round-robin hot-swap ticks across isolated JS instances running examples/round-robin/workload.js " \
  "with identical checksum (#{ref100['checksum']}) on the shared 100-instance run. " \
  "tinyscript is measured directly up to 1,000,000 live isolated instances; QuickJS-ng (1,000), djs (100), " \
  "and quickjs-wasi (100) are projected linearly above their largest feasible measured count."
wl = root.add_element('workload', { 'file' => 'examples/round-robin/workload.js' })
wl.text = 'Per-realm customer order session with prototype inheritance, dynamic strings, a 3-slot recent-amounts array, and a nested record replaced on every tick(amount) across full round-robin sweeps.'

engines_el = root.add_element('engines')
engines_meta.each do |meta|
  runs = by_engine.fetch(meta[:id])
  primary = runs.find { |r| r['scenario'] == meta[:primary_scenario] } || runs.max_by { |r| r['sessions'] }
  bytes_per = primary['sessionsLiveBytes'] / primary['sessions'].to_f
  us = primary['usPerEvent'].to_f
  eps = (1_000_000.0 / us).round

  el = engines_el.add_element('engine', {
    'id' => meta[:id],
    'name' => meta[:name],
    'isolation' => meta[:isolation],
    'version' => meta[:version],
  })
  el.add_element('model', {
    'base-bytes' => primary['baseBytes'].to_s,
    'bytes-per-instance' => format('%.2f', bytes_per),
    'us-per-event' => format('%.4f', us),
    'events-per-sec' => eps.to_s,
    'measured-max-instances' => primary['sessions'].to_s,
    'projected-at-1m' => meta[:projected_at_1m].to_s,
  })
  el.add_element('note').text = meta[:note]

  runs.each do |r|
    el.add_element('run', {
      'scenario' => r['scenario'],
      'sessions' => r['sessions'].to_s,
      'sweeps' => r['sweeps'].to_s,
      'events' => r['events'].to_s,
      'checksum' => r['checksum'].to_s,
      'base-bytes' => r['baseBytes'].to_s,
      'live-bytes' => r['sessionsLiveBytes'].to_s,
      'elapsed-ns' => r['elapsedNs'].to_s,
      'us-per-event' => format('%.4f', r['usPerEvent'].to_f),
    })
  end
end

formatter = REXML::Formatters::Pretty.new(2)
formatter.compact = true
out_xml = +''
formatter.write(doc, out_xml)
out_xml << "\n"
OUTPUT.write(out_xml)

run_cmd!(sxml, 'validate', "--schema=#{SCHEMA}", OUTPUT)
puts "round-robin: wrote and validated #{OUTPUT.relative_path_from(REPO)}"
