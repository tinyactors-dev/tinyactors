# frozen_string_literal: true

require 'fileutils'
require 'json'
require 'open3'
require 'pathname'
require 'rexml/document'
require 'rexml/formatters/pretty'
require 'time'
require 'tmpdir'
require 'zlib'

REPO = Pathname.new(__dir__).join('../../../../..').expand_path
require REPO.join('mise/lib/toolchain').to_s

SITE = Pathname.new(__dir__).join('../..').expand_path
DIR = Pathname.new(__dir__).expand_path
WORKLOAD = DIR.join('workload.js')
BUILD = SITE.join('build/session-memory')
OUTPUT = SITE.join('examples/session-memory/results.xml')
SCHEMA = SITE.join('schema/session-memory.xsd')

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

def gzip_bytes(bytes)
  io = StringIO.new
  gz = Zlib::GzipWriter.new(io)
  gz.write(bytes)
  gz.close
  io.string.bytesize
end

def cpu_model
  if File.readable?('/proc/cpuinfo')
    line = File.readlines('/proc/cpuinfo').find { |l| l.start_with?('model name') }
    return line.split(':', 2).last.strip if line
  end
  'host CPU'
end

def derive_model(runs, can_offload:)
  idle = runs.fetch('idle-100')
  m100 = runs.fetch('5mb-100')
  m10 = runs.fetch('5mb-10')

  base_kib = idle['baseBytes'] / 1024.0
  idle_kib = (idle['sessionsLiveBytes'] / idle['sessions'].to_f) / 1024.0

  slope_100 = (m100['sessionsLiveBytes'] - m100['sessions'] * (idle_kib * 1024.0)) / m100['logicalBytes'].to_f
  slope_10 = (m10['sessionsLiveBytes'] - m10['sessions'] * (idle_kib * 1024.0)) / m10['logicalBytes'].to_f
  heap_mult = [0.0, (slope_100 + slope_10) / 2.0].max

  if can_offload
    off_fixed_kib = (idle['offloadRawBytes'] / idle['sessions'].to_f) / 1024.0
    off_s100 = (m100['offloadRawBytes'] - m100['sessions'] * (off_fixed_kib * 1024.0)) / m100['logicalBytes'].to_f
    off_s10 = (m10['offloadRawBytes'] - m10['sessions'] * (off_fixed_kib * 1024.0)) / m10['logicalBytes'].to_f
    off_raw_mult = [0.0, (off_s100 + off_s10) / 2.0].max

    gz_fixed_kib = (idle['offloadGzBytes'] / idle['sessions'].to_f) / 1024.0
    gz_s100 = (m100['offloadGzBytes'] - m100['sessions'] * (gz_fixed_kib * 1024.0)) / m100['logicalBytes'].to_f
    gz_s10 = (m10['offloadGzBytes'] - m10['sessions'] * (gz_fixed_kib * 1024.0)) / m10['logicalBytes'].to_f
    off_gz_mult = [0.0, (gz_s100 + gz_s10) / 2.0].max
  else
    off_fixed_kib = 0.0
    off_raw_mult = 0.0
    gz_fixed_kib = 0.0
    off_gz_mult = 0.0
  end

  {
    base_kib: format('%.2f', base_kib),
    idle_kib: format('%.2f', idle_kib),
    heap_multiplier: format('%.2f', heap_mult),
    offload_fixed_kib: format('%.2f', off_fixed_kib),
    offload_raw_multiplier: format('%.2f', off_raw_mult),
    offload_gz_fixed_kib: format('%.2f', gz_fixed_kib),
    offload_gz_multiplier: format('%.2f', off_gz_mult),
  }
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

puts 'session-memory: building libtinyscript.a and quickjs-ng...'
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
Dir.mktmpdir('ts-offload-') do |offload_dir|
  puts 'session-memory: running tinyscript + quickjs-ng (10 & 100 sessions, ~5 MB)...'
  native_out = capture_stdout!(native_bin, WORKLOAD, offload_dir)
  native_out.each_line do |line|
    next if line.strip.empty?

    row = JSON.parse(line)
    if row['engine'] == 'tinyscript'
      gz_total = 0
      row['sessions'].times do |i|
        blob = File.binread(File.join(offload_dir, "#{row['scenario']}-#{i}.bin"))
        gz_total += gzip_bytes(blob)
      end
      row['offloadGzBytes'] = gz_total
    else
      row['offloadGzBytes'] = 0
    end
    rows << row
  end
end

puts 'session-memory: running quickjs-wasi + djs (10 & 100 sessions, ~5 MB)...'
wasm_out = capture_stdout!(node, DIR.join('wasm.mjs'), WORKLOAD)
wasm_out.each_line do |line|
  next if line.strip.empty?

  rows << JSON.parse(line)
end

by_engine = rows.group_by { |r| r['engine'] }.transform_values { |list| list.to_h { |r| [r['scenario'], r] } }

# Verify identical checksums and logical payload bytes across every measured engine.
%w[idle-100 5mb-100 5mb-10].each do |sc|
  ref = by_engine.fetch('tinyscript').fetch(sc)
  by_engine.each do |eng, map|
    got = map.fetch(sc)
    if got['checksum'] != ref['checksum'] || got['logicalBytes'] != ref['logicalBytes']
      raise "#{eng} diverged on #{sc}: checksum=#{got['checksum']} vs #{ref['checksum']}, bytes=#{got['logicalBytes']} vs #{ref['logicalBytes']}"
    end
  end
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
    version: commit,
    measured: true,
    can_offload: true,
    offload_note: 'session-only offload (ta_tinyscript_session_offload)',
    note: 'One shared Program and Engine (~564 KiB base) with allocator-backed sessions; live bytes include compacting-GC headroom and UTF-16LE strings; offload writes live session state only.',
  },
  {
    id: 'quickjs-wasi',
    name: 'quickjs-wasi',
    version: qjs_wasi_ver,
    measured: true,
    can_offload: true,
    offload_note: 'build-tied linear-memory VM snapshots',
    note: 'One WASI WebAssembly VM per session (Node.js); live RAM is WebAssembly linear memory and snapshot writes full linear memory.',
  },
  {
    id: 'djs',
    name: 'djs',
    version: djs_ver,
    measured: true,
    can_offload: true,
    offload_note: 'portable run snapshots (Run.snapshot)',
    note: 'One WASM Sandbox per session paused at an async host call (Node.js); live RAM is WebAssembly linear memory and offload uses Run.snapshot().',
  },
  {
    id: 'quickjs-ng',
    name: 'QuickJS-ng',
    version: qjs_version,
    measured: true,
    can_offload: false,
    offload_note: 'no portable live session offload',
    note: 'Native C11 with one isolated JSRuntime + JSContext per session (tracked via JS_NewRuntime2 custom allocator after JS_RunGC).',
  },
  {
    id: 'isolates',
    name: 'V8 isolates',
    version: 'upstream estimate',
    measured: false,
    can_offload: false,
    offload_note: 'no portable live session offload',
    note: 'Not measured in this harness (no standalone C11 V8 embed); uses published ~3 MiB idle isolate baseline plus ~3.8x JSON heap estimate.',
    fallback_model: {
      base_kib: '0.00',
      idle_kib: '3072.00',
      heap_multiplier: '3.80',
      offload_fixed_kib: '0.00',
      offload_raw_multiplier: '0.00',
      offload_gz_fixed_kib: '0.00',
      offload_gz_multiplier: '0.00',
    },
  },
]

doc = REXML::Document.new
doc << REXML::XMLDecl.new('1.0', 'UTF-8')
root = doc.add_element('session-memory', {
  'xmlns' => 'https://tinyscript.tinyactors.dev/ns/session-memory',
  'commit' => commit,
  'measured-on' => today,
})
root.add_element('about').text =
  "Measured on #{today} at commit #{commit} on #{cpu_model} (#{node_ver}): " \
  "100 idle sessions (0 orders), 100 concurrent sessions x 340 mutable orders (~5.01 MB JSON), " \
  "and 10 concurrent sessions x 3,400 mutable orders (~4.93 MB JSON). " \
  "Every session initializes orders, runs two mutation rounds, checks an identical checksum across all engines, " \
  "collects garbage, and measures live allocated RAM and raw/gzipped offload blobs."
workload_el = root.add_element('workload', { 'file' => 'examples/session-memory/workload.js' })
workload_el.text = 'Order-book session state (orders array of 7-field objects with strings and numbers) mutated across two rounds per session.'

engines_el = root.add_element('engines')
engines_meta.each do |meta|
  el = engines_el.add_element('engine', {
    'id' => meta[:id],
    'name' => meta[:name],
    'version' => meta[:version],
    'measured' => meta[:measured].to_s,
    'can-offload' => meta[:can_offload].to_s,
    'offload-note' => meta[:offload_note],
  })
  runs = by_engine[meta[:id]]
  model = meta[:measured] ? derive_model(runs, can_offload: meta[:can_offload]) : meta[:fallback_model]
  el.add_element('model', {
    'base-kib' => model[:base_kib],
    'idle-kib' => model[:idle_kib],
    'heap-multiplier' => model[:heap_multiplier],
    'offload-fixed-kib' => model[:offload_fixed_kib],
    'offload-raw-multiplier' => model[:offload_raw_multiplier],
    'offload-gz-fixed-kib' => model[:offload_gz_fixed_kib],
    'offload-gz-multiplier' => model[:offload_gz_multiplier],
  })
  el.add_element('note').text = meta[:note]
  next unless runs

  %w[idle-100 5mb-100 5mb-10].each do |sc|
    r = runs.fetch(sc)
    el.add_element('run', {
      'scenario' => r['scenario'],
      'sessions' => r['sessions'].to_s,
      'records' => r['records'].to_s,
      'checksum' => r['checksum'].to_s,
      'logical-bytes' => r['logicalBytes'].to_s,
      'base-bytes' => r['baseBytes'].to_s,
      'live-bytes' => r['sessionsLiveBytes'].to_s,
      'offload-raw-bytes' => r['offloadRawBytes'].to_s,
      'offload-gz-bytes' => r['offloadGzBytes'].to_s,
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
puts "session-memory: wrote and validated #{OUTPUT.relative_path_from(REPO)}"
