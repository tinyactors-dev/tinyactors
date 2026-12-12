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
BUILD = SITE.join('build/ibex-memory')
SM_WORKLOAD = SITE.join('examples/session-memory/workload.js')
RR_WORKLOAD = SITE.join('examples/round-robin/workload.js')
SM_OUT = DIR.join('session-memory.xml')
RR_OUT = DIR.join('round-robin.xml')
SM_SCHEMA = SITE.join('schema/session-memory.xsd')
RR_SCHEMA = SITE.join('schema/round-robin.xsd')
IBEX_TAG = ENV.fetch('IBEX_TAG', 'standalone-v0.1.1')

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

def cargo_prefix
  if system('cargo', '--version', out: File::NULL, err: File::NULL)
    ['cargo']
  else
    ['mise', 'exec', 'rust', '--', 'cargo']
  end
end

def ensure_ibex_src
  return Pathname.new(ENV['IBEX_SRC']).expand_path if ENV['IBEX_SRC'] && !ENV['IBEX_SRC'].empty?

  dest = BUILD.join('ibex-src')
  unless dest.join('crates/ibex-vm/Cargo.toml').file?
    FileUtils.rm_rf(dest)
    FileUtils.mkdir_p(BUILD)
    run_cmd!('git', 'clone', '--depth=1', '--branch', IBEX_TAG, 'https://github.com/expo/ibex.git', dest)
  end
  dest
end

def derive_sm_model(runs)
  idle = runs.fetch('idle-100')
  m100 = runs.fetch('5mb-100')
  m10 = runs.fetch('5mb-10')

  base_kib = idle['baseBytes'] / 1024.0
  idle_kib = (idle['sessionsLiveBytes'] / idle['sessions'].to_f) / 1024.0

  slope_100 = (m100['sessionsLiveBytes'] - m100['sessions'] * (idle_kib * 1024.0)) / m100['logicalBytes'].to_f
  slope_10 = (m10['sessionsLiveBytes'] - m10['sessions'] * (idle_kib * 1024.0)) / m10['logicalBytes'].to_f
  heap_mult = [0.0, (slope_100 + slope_10) / 2.0].max

  off_fixed_kib = (idle['offloadRawBytes'] / idle['sessions'].to_f) / 1024.0
  off_s100 = (m100['offloadRawBytes'] - m100['sessions'] * (off_fixed_kib * 1024.0)) / m100['logicalBytes'].to_f
  off_s10 = (m10['offloadRawBytes'] - m10['sessions'] * (off_fixed_kib * 1024.0)) / m10['logicalBytes'].to_f
  off_raw_mult = [0.0, (off_s100 + off_s10) / 2.0].max

  gz_fixed_kib = (idle['offloadGzBytes'] / idle['sessions'].to_f) / 1024.0
  gz_s100 = (m100['offloadGzBytes'] - m100['sessions'] * (gz_fixed_kib * 1024.0)) / m100['logicalBytes'].to_f
  gz_s10 = (m10['offloadGzBytes'] - m10['sessions'] * (gz_fixed_kib * 1024.0)) / m10['logicalBytes'].to_f
  off_gz_mult = [0.0, (gz_s100 + gz_s10) / 2.0].max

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

def write_xml!(doc, path, schema, sxml)
  formatter = REXML::Formatters::Pretty.new(2)
  formatter.compact = true
  out_xml = +''
  formatter.write(doc, out_xml)
  out_xml << "\n"
  path.write(out_xml)
  run_cmd!(sxml, 'validate', "--schema=#{schema}", path)
  puts "ibex-memory: wrote and validated #{path.relative_path_from(REPO)}"
end

sxml = Toolchain::Tool[:sxml].path
ibex_src = ensure_ibex_src
ibex_commit = capture_stdout!('git', 'rev-parse', '--short=8', 'HEAD', chdir: ibex_src).strip
date_str = Time.now.utc.strftime('%Y-%m-%d')

FileUtils.mkdir_p(BUILD)
manifest = BUILD.join('Cargo.toml')
manifest.write(<<~TOML)
  [package]
  name = "ibex-mem-bench"
  version = "0.1.0"
  edition = "2024"

  [[bin]]
  name = "ibex-mem-bench"
  path = "#{DIR.join('src/main.rs')}"

  [dependencies]
  ibex-compile = { path = "#{ibex_src.join('crates/ibex-compile')}" }
  ibex-vm = { path = "#{ibex_src.join('crates/ibex-vm')}" }
  ibex-value = { path = "#{ibex_src.join('crates/ibex-value')}" }
  flate2 = "1"
TOML

run_cmd!(*cargo_prefix, 'build', '--release', '--manifest-path', manifest)
bin = BUILD.join('target/release/ibex-mem-bench')

sm_expected = { 'idle-100' => 200, '5mb-100' => 599_117_600, '5mb-10' => 598_301_420 }
sm_runs = {}
sm_expected.each do |sc, want|
  row = JSON.parse(capture_stdout!(bin, sc, SM_WORKLOAD, '--heap-mb=4').lines.last)
  raise "checksum mismatch on #{sc}: got #{row['checksum']}, expected #{want}" unless row['checksum'] == want

  sm_runs[sc] = row
end

rr_expected = { 'rr-100' => 336_068, 'rr-1k' => 7_689_957 }
rr_runs = {}
rr_expected.each do |sc, want|
  row = JSON.parse(capture_stdout!(bin, sc, RR_WORKLOAD, '--heap-mb=4').lines.last)
  raise "checksum mismatch on #{sc}: got #{row['checksum']}, expected #{want}" unless row['checksum'] == want

  rr_runs[sc] = row
end

# Write data/session-memory-ibex.xml
sm_doc = REXML::Document.new
sm_doc << REXML::XMLDecl.new('1.0', 'UTF-8')
sm_root = sm_doc.add_element('session-memory', {
  'xmlns' => 'https://tinyscript.tinyactors.dev/ns/session-memory',
  'commit' => ibex_commit,
  'measured-on' => date_str,
})
sm_root.add_element('about').text =
  "Measured on #{date_str} against expo/ibex #{IBEX_TAG} (#{ibex_commit}) on Linux x64 " \
  'with identical workloads and checksums to examples/session-memory/results.xml: ' \
  '100 idle VMs (0 orders), 100 VMs x 340 orders (~5.01 MB JSON), and 10 VMs x 3,400 orders (~4.93 MB JSON). ' \
  'Live bytes measure actual Linux Private_Dirty physical RAM delta after major GC (max_heap_bytes=4 MiB demand-paged mmap cage); ' \
  'offload bytes measure quiescent IBS0 save_snapshot() output raw and gzipped.'
sm_wl = sm_root.add_element('workload', { 'file' => 'examples/session-memory/workload.js' })
sm_wl.text = 'Order-book session state (orders array of 7-field objects with strings and numbers) mutated across two rounds per session.'
sm_engs = sm_root.add_element('engines')
sm_eng = sm_engs.add_element('engine', {
  'id' => 'ibex',
  'name' => 'Ibex',
  'version' => IBEX_TAG,
  'measured' => 'true',
  'can-offload' => 'true',
  'offload-note' => 'quiescent IBS0 snapshot (save_snapshot)',
})
sm_model = derive_sm_model(sm_runs)
sm_eng.add_element('model', {
  'base-kib' => sm_model[:base_kib],
  'idle-kib' => sm_model[:idle_kib],
  'heap-multiplier' => sm_model[:heap_multiplier],
  'offload-fixed-kib' => sm_model[:offload_fixed_kib],
  'offload-raw-multiplier' => sm_model[:offload_raw_multiplier],
  'offload-gz-fixed-kib' => sm_model[:offload_gz_fixed_kib],
  'offload-gz-multiplier' => sm_model[:offload_gz_multiplier],
})
sm_eng.add_element('note').text =
  'One isolated Ibex Vm per session (max_heap_bytes=4 MiB minimum, demand-paged mmap cage); ' \
  'live bytes are measured Linux Private_Dirty physical RAM after collect_major().'
%w[idle-100 5mb-100 5mb-10].each do |sc|
  r = sm_runs.fetch(sc)
  sm_eng.add_element('run', {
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
write_xml!(sm_doc, SM_OUT, SM_SCHEMA, sxml)

# Write data/round-robin-ibex.xml
rr1k = rr_runs.fetch('rr-1k')
bpi = rr1k['liveBytes'] / rr1k['sessions'].to_f
rr_doc = REXML::Document.new
rr_doc << REXML::XMLDecl.new('1.0', 'UTF-8')
rr_root = rr_doc.add_element('round-robin', {
  'xmlns' => 'https://tinyscript.tinyactors.dev/ns/round-robin',
  'commit' => ibex_commit,
  'measured-on' => date_str,
  'host-ram-gb' => '8',
})
rr_root.add_element('about').text =
  "Measured on #{date_str} against expo/ibex #{IBEX_TAG} (#{ibex_commit}) on Linux x64 " \
  'running examples/round-robin/workload.js with identical checksums (336068 on rr-100, 7689957 on rr-1k). ' \
  'Live bytes measure actual Linux Private_Dirty physical RAM across 1,000 live isolated Ibex VMs (max_heap_bytes=4 MiB demand-paged mmap cage).'
rr_wl = rr_root.add_element('workload', { 'file' => 'examples/round-robin/workload.js' })
rr_wl.text = 'Per-realm customer order session with prototype inheritance, dynamic strings, a 3-slot recent-amounts array, and a nested record replaced on every tick(amount).'
rr_engs = rr_root.add_element('engines')
rr_eng = rr_engs.add_element('engine', {
  'id' => 'ibex',
  'name' => 'Ibex',
  'isolation' => 'isolated Ibex Vm per instance (demand-paged 4 MiB mmap cage)',
  'version' => IBEX_TAG,
})
rr_eng.add_element('model', {
  'base-bytes' => '0',
  'bytes-per-instance' => format('%.2f', bpi),
  'us-per-event' => format('%.4f', rr1k['usPerEvent']),
  'events-per-sec' => rr1k['eventsPerSec'].to_s,
  'measured-max-instances' => '1000',
  'projected-at-1m' => 'true',
})
rr_eng.add_element('note').text =
  'Measured natively in Rust at 1,000 live isolated Ibex VMs; 1,000,000-instance RAM projected linearly because 1M live VMs exceed 8 GB host RAM.'
%w[rr-100 rr-1k].each do |sc|
  r = rr_runs.fetch(sc)
  rr_eng.add_element('run', {
    'scenario' => r['scenario'],
    'sessions' => r['sessions'].to_s,
    'sweeps' => r['sweeps'].to_s,
    'events' => r['events'].to_s,
    'checksum' => r['checksum'].to_s,
    'base-bytes' => r['baseBytes'].to_s,
    'live-bytes' => r['liveBytes'].to_s,
    'elapsed-ns' => r['elapsedNs'].to_s,
    'us-per-event' => format('%.4f', r['usPerEvent']),
  })
end
write_xml!(rr_doc, RR_OUT, RR_SCHEMA, sxml)

# Refresh data/facts.xml from the updated XML sources
require_relative '../../mise/site'
Tinyscript.site.facts!
