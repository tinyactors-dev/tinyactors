use std::io::Write;
use std::time::Instant;

use flate2::write::GzEncoder;
use flate2::Compression;
use ibex_compile::{compile_source, CompileOptions};
use ibex_value::Value;
use ibex_vm::{save_snapshot, Vm, VmConfig};

fn read_proc_kib(path: &str, key: &str) -> u64 {
    let text = std::fs::read_to_string(path).unwrap_or_default();
    for line in text.lines() {
        if let Some(rest) = line.strip_prefix(key) {
            if let Some(num) = rest.split_whitespace().next() {
                if let Ok(v) = num.parse::<u64>() {
                    return v;
                }
            }
        }
    }
    0
}

#[derive(Clone, Copy)]
struct MemSnap {
    rss_bytes: u64,
    private_dirty_bytes: u64,
    vmsize_bytes: u64,
}

fn mem_snap() -> MemSnap {
    MemSnap {
        rss_bytes: read_proc_kib("/proc/self/status", "VmRSS:") * 1024,
        private_dirty_bytes: read_proc_kib("/proc/self/smaps_rollup", "Private_Dirty:") * 1024,
        vmsize_bytes: read_proc_kib("/proc/self/status", "VmSize:") * 1024,
    }
}

fn strip_exports(src: &str) -> String {
    src.replace("export function ", "function ")
}

fn gzip_len(bytes: &[u8]) -> usize {
    let mut enc = GzEncoder::new(Vec::new(), Compression::default());
    enc.write_all(bytes).expect("gzip write");
    enc.finish().expect("gzip finish").len()
}

fn run_session_memory(workload_path: &str, scenario: &str, sessions: usize, records: usize, max_heap_mb: usize) {
    let src = strip_exports(&std::fs::read_to_string(workload_path).expect("read workload.js"));
    let opts = CompileOptions {
        filename: "workload.js".to_string(),
        ..CompileOptions::default()
    };
    let ibc = compile_source(&src, &opts).expect("compile workload.js");

    let cfg = || VmConfig {
        max_heap_bytes: max_heap_mb * 1024 * 1024,
        ..VmConfig::default()
    };

    let before = mem_snap();
    let mut vms: Vec<Vm> = Vec::with_capacity(sessions);
    let mut checksum: u64 = 0;
    let mut logical_bytes: u64 = 0;

    for i in 0..sessions {
        let mut vm = Vm::new(cfg()).expect("vm new");
        vm.run_module(ibc.clone()).expect("run module");
        vm.call_global(
            "init",
            &[Value::from_f64(records as f64), Value::from_f64((i + 1) as f64)],
        )
        .expect("init");
        for round in 1..=2u32 {
            let check = vm
                .call_global("mutate", &[Value::from_f64(round as f64)])
                .expect("mutate");
            if round == 2 {
                checksum += check.as_f64().expect("num") as u64;
            }
        }
        let pb = vm.call_global("payloadBytes", &[]).expect("payloadBytes");
        logical_bytes += pb.as_f64().expect("num") as u64;
        vm.collect_major().expect("collect_major");
        vms.push(vm);
    }

    let after = mem_snap();
    let delta_dirty = after.private_dirty_bytes.saturating_sub(before.private_dirty_bytes);
    let delta_rss = after.rss_bytes.saturating_sub(before.rss_bytes);
    let live_bytes = if delta_dirty > 0 { delta_dirty } else { delta_rss };
    let delta_vm = after.vmsize_bytes.saturating_sub(before.vmsize_bytes);

    let mut snap_raw: u64 = 0;
    let mut snap_gz: u64 = 0;
    for vm in &mut vms {
        let bytes = save_snapshot(vm).expect("save_snapshot");
        snap_raw += bytes.len() as u64;
        snap_gz += gzip_len(&bytes) as u64;
    }

    println!(
        "{{\"kind\":\"session-memory\",\"scenario\":\"{}\",\"sessions\":{},\"records\":{},\"checksum\":{},\"logicalBytes\":{},\"baseBytes\":0,\"sessionsLiveBytes\":{},\"rssDeltaBytes\":{},\"vmSizeDeltaBytes\":{},\"offloadRawBytes\":{},\"offloadGzBytes\":{}}}",
        scenario, sessions, records, checksum, logical_bytes, live_bytes, delta_rss, delta_vm, snap_raw, snap_gz
    );
    drop(vms);
}

fn run_round_robin(workload_path: &str, scenario: &str, sessions: usize, warmup_sweeps: usize, measure_sweeps: usize, max_heap_mb: usize) {
    let src = strip_exports(&std::fs::read_to_string(workload_path).expect("read rr workload.js"));
    let opts = CompileOptions {
        filename: "workload.js".to_string(),
        ..CompileOptions::default()
    };
    let ibc = compile_source(&src, &opts).expect("compile rr workload.js");

    let cfg = || VmConfig {
        max_heap_bytes: max_heap_mb * 1024 * 1024,
        ..VmConfig::default()
    };

    let before = mem_snap();
    let mut vms: Vec<Vm> = Vec::with_capacity(sessions);
    for i in 0..sessions {
        let mut vm = Vm::new(cfg()).expect("vm new");
        vm.run_module(ibc.clone()).expect("run module");
        vm.call_global("init", &[Value::from_f64((i + 1) as f64)]).expect("init");
        vms.push(vm);
    }

    for s in 0..warmup_sweeps {
        for (i, vm) in vms.iter_mut().enumerate() {
            let amt = 17 + ((s + i) % 29);
            vm.call_global("tick", &[Value::from_f64(amt as f64)]).expect("warmup tick");
        }
    }

    let mut checksum: u64 = 0;
    let t0 = Instant::now();
    for s in 0..measure_sweeps {
        for (i, vm) in vms.iter_mut().enumerate() {
            let amt = 17 + ((warmup_sweeps + s + i) % 29);
            let out = vm.call_global("tick", &[Value::from_f64(amt as f64)]).expect("tick");
            checksum += out.as_f64().expect("num") as u64;
        }
    }
    let elapsed_ns = t0.elapsed().as_nanos() as u64;
    let after = mem_snap();

    let delta_dirty = after.private_dirty_bytes.saturating_sub(before.private_dirty_bytes);
    let delta_rss = after.rss_bytes.saturating_sub(before.rss_bytes);
    let live_bytes = if delta_dirty > 0 { delta_dirty } else { delta_rss };
    let delta_vm = after.vmsize_bytes.saturating_sub(before.vmsize_bytes);
    let events = (sessions * measure_sweeps) as u64;
    let us_per_event = (elapsed_ns as f64) / (events as f64) / 1000.0;

    println!(
        "{{\"kind\":\"round-robin\",\"scenario\":\"{}\",\"sessions\":{},\"sweeps\":{},\"events\":{},\"checksum\":{},\"baseBytes\":0,\"liveBytes\":{},\"rssDeltaBytes\":{},\"vmSizeDeltaBytes\":{},\"elapsedNs\":{},\"usPerEvent\":{:.4},\"eventsPerSec\":{}}}",
        scenario,
        sessions,
        measure_sweeps,
        events,
        checksum,
        live_bytes,
        delta_rss,
        delta_vm,
        elapsed_ns,
        us_per_event,
        ((events as f64) * 1e9 / (elapsed_ns as f64)).round() as u64
    );
    drop(vms);
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    let cmd = args.get(1).expect("usage: ibex-mem-bench <scenario> <workload.js> [--heap-mb=N]").as_str();
    let workload_path = args.get(2).expect("missing workload.js path").as_str();
    let max_heap_mb: usize = args
        .iter()
        .find_map(|a| a.strip_prefix("--heap-mb=").and_then(|v| v.parse().ok()))
        .unwrap_or(4);

    match cmd {
        "idle-100" => run_session_memory(workload_path, "idle-100", 100, 0, max_heap_mb),
        "5mb-100" => run_session_memory(workload_path, "5mb-100", 100, 340, max_heap_mb),
        "5mb-10" => run_session_memory(workload_path, "5mb-10", 10, 3400, max_heap_mb),
        "rr-100" => run_round_robin(workload_path, "rr-100", 100, 2, 10, max_heap_mb),
        "rr-1k" => run_round_robin(workload_path, "rr-1k", 1000, 2, 20, max_heap_mb),
        _ => panic!("unknown scenario: {cmd}"),
    }
}
