//! The per-process network list on macOS (ADR 0007, NetworkStatistics). Live tests: they skip when the private
//! framework is not available. The traffic is a local TCP loopback transfer made inside the test, so nothing
//! leaves the machine.
#![cfg(target_os = "macos")]

use std::io::{Read, Write};
use std::net::{TcpListener, TcpStream};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex, MutexGuard, PoisonError};
use std::thread;
use std::time::{Duration, Instant};

use vitalis_sensors::macos::net_processes::NetProcessSampler;
use vitalis_sensors::{NetProcessRow, Reason, Sampled};

/// The tests share the process and its sockets, so they run one at a time.
fn serial() -> MutexGuard<'static, ()> {
    static LOCK: Mutex<()> = Mutex::new(());
    LOCK.lock().unwrap_or_else(PoisonError::into_inner)
}

fn now_ms(start: Instant) -> u64 {
    u64::try_from(start.elapsed().as_millis()).unwrap_or(u64::MAX)
}

/// A TCP transfer on the loopback interface that runs until dropped: one thread writes, one reads and drops.
struct Transfer {
    stop: Arc<AtomicBool>,
    threads: Vec<thread::JoinHandle<()>>,
}

impl Transfer {
    fn start() -> Transfer {
        let listener = TcpListener::bind("127.0.0.1:0").expect("a loopback port");
        let address = listener.local_addr().expect("the local address");
        let stop = Arc::new(AtomicBool::new(false));
        let reader_stop = Arc::clone(&stop);
        let reader = thread::spawn(move || {
            let (mut stream, _) = listener.accept().expect("the writer connects");
            stream
                .set_read_timeout(Some(Duration::from_millis(200)))
                .expect("a read timeout");
            let mut buffer = vec![0u8; 256 * 1024];
            while !reader_stop.load(Ordering::Relaxed) {
                match stream.read(&mut buffer) {
                    Ok(0) => break,
                    Ok(_) => {}
                    Err(error)
                        if matches!(
                            error.kind(),
                            std::io::ErrorKind::WouldBlock | std::io::ErrorKind::TimedOut
                        ) => {}
                    Err(_) => break,
                }
            }
        });
        let writer_stop = Arc::clone(&stop);
        let writer = thread::spawn(move || {
            let mut stream = TcpStream::connect(address).expect("the reader accepts");
            let chunk = vec![0x5au8; 64 * 1024];
            // A few megabytes per second is enough: the writer pauses between bursts.
            while !writer_stop.load(Ordering::Relaxed) {
                for _ in 0..16 {
                    if stream.write_all(&chunk).is_err() {
                        return;
                    }
                }
                thread::sleep(Duration::from_millis(20));
            }
        });
        Transfer {
            stop,
            threads: vec![reader, writer],
        }
    }
}

impl Drop for Transfer {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Relaxed);
        for thread in self.threads.drain(..) {
            let _ = thread.join();
        }
    }
}

fn this_process(rows: &Sampled<Vec<NetProcessRow>>) -> Option<&NetProcessRow> {
    rows.as_ref()
        .ok()?
        .iter()
        .find(|row| row.pid == std::process::id())
}

/// Samples every 100 ms until `done` accepts a reading or 5 s have passed, and returns the last reading. Each
/// rate is the growth since the previous call, so the polling does not need a longer wait than the traffic.
fn sample_until(
    sampler: &mut NetProcessSampler,
    start: Instant,
    done: impl Fn(&Sampled<Vec<NetProcessRow>>) -> bool,
) -> Sampled<Vec<NetProcessRow>> {
    let deadline = Instant::now() + Duration::from_secs(5);
    loop {
        let reading = sampler.sample(now_ms(start));
        if done(&reading) || Instant::now() >= deadline {
            return reading;
        }
        thread::sleep(Duration::from_millis(100));
    }
}

/// The test process appears with a positive rate while it moves a few megabytes over a loopback socket pair.
#[test]
fn a_loopback_transfer_of_this_process_appears_with_a_positive_rate() {
    let _serial = serial();
    let start = Instant::now();
    let mut sampler = NetProcessSampler::new();
    sampler.set_rows(8);
    let first = sampler.sample(now_ms(start));
    if first == Err(Reason::UnsupportedOs) {
        eprintln!("skipped: the NetworkStatistics framework is not available");
        return;
    }
    assert_eq!(first, Ok(Vec::new()), "the first reading is a gap");

    let transfer = Transfer::start();
    let second = sample_until(&mut sampler, start, |rows| {
        this_process(rows).is_some_and(|row| row.down_bytes_per_s > 0.0 && row.up_bytes_per_s > 0.0)
    });
    let row = this_process(&second).unwrap_or_else(|| panic!("this process is listed: {second:?}"));
    assert!(row.down_bytes_per_s > 0.0, "{row:?}");
    assert!(row.up_bytes_per_s > 0.0, "{row:?}");
    assert!(!row.name.is_empty());
    let rows = second.as_ref().expect("a list");
    assert!(rows.len() <= 8, "the list is capped at the row setting");
    assert!(rows
        .windows(2)
        .all(|pair| pair[0].total_bytes_per_s() >= pair[1].total_bytes_per_s()));

    // A third reading while the transfer still runs is positive again, and then the transfer stops.
    let third = sample_until(&mut sampler, start, |rows| {
        this_process(rows).is_some_and(|row| row.total_bytes_per_s() > 0.0)
    });
    assert!(this_process(&third).is_some_and(|row| row.total_bytes_per_s() > 0.0));
    drop(transfer);

    // Without traffic the process leaves the list after the closed sockets were counted once.
    thread::sleep(Duration::from_millis(300));
    let _ = sampler.sample(now_ms(start));
    thread::sleep(Duration::from_millis(500));
    let quiet = sampler.sample(now_ms(start));
    let quiet_rate = this_process(&quiet).map_or(0.0, NetProcessRow::total_bytes_per_s);
    assert!(
        quiet_rate < 1_000_000.0,
        "no sustained rate after the transfer ended: {quiet:?}"
    );
    sampler.release();
}

/// `release` frees the manager, and a new sample opens a fresh one that starts with a gap.
#[test]
fn release_frees_the_manager_and_the_next_sample_starts_a_gap() {
    let _serial = serial();
    let mut sampler = NetProcessSampler::new();
    if sampler.sample(0) == Err(Reason::UnsupportedOs) {
        eprintln!("skipped: the NetworkStatistics framework is not available");
        return;
    }
    assert!(sampler.is_open());
    sampler.release();
    assert!(!sampler.is_open());
    assert_eq!(sampler.sample(5_000), Ok(Vec::new()));
    assert!(sampler.is_open());
    // Dropping the sampler frees the manager too.
    drop(sampler);
}

/// Many open and close cycles leave nothing behind and do not crash.
#[test]
fn open_and_release_many_times() {
    let _serial = serial();
    let mut sampler = NetProcessSampler::new();
    for round in 0..20u64 {
        if sampler.sample(round * 1_000) == Err(Reason::UnsupportedOs) {
            eprintln!("skipped: the NetworkStatistics framework is not available");
            return;
        }
        sampler.release();
    }
}

/// The cost of one tick in release mode: wall time per `sample` and the CPU time of the whole process per
/// tick (the callbacks run on libdispatch threads, so the process CPU time includes them). Run with
/// `cargo test --release -p vitalis-sensors --test macos_net_processes -- --ignored --nocapture cost`.
#[test]
#[ignore = "a measurement, not a check"]
fn cost_of_one_tick() {
    let _serial = serial();
    let mut sampler = NetProcessSampler::new();
    if sampler.sample(0) == Err(Reason::UnsupportedOs) {
        eprintln!("skipped: the NetworkStatistics framework is not available");
        return;
    }
    let ticks = 60u64;
    let cpu_before = process_cpu_micros();
    let mut wall = Vec::new();
    let start = Instant::now();
    for tick in 1..=ticks {
        let began = Instant::now();
        let _ = sampler.sample(tick * 1_000);
        wall.push(began.elapsed().as_secs_f64() * 1_000.0);
        thread::sleep(Duration::from_millis(1_000));
    }
    let cpu_after = process_cpu_micros();
    wall.sort_by(f64::total_cmp);
    let mean = wall.iter().sum::<f64>() / wall.len() as f64;
    println!(
        "net_processes cost over {ticks} ticks (1 s apart, {:.0} s): wall per sample mean {mean:.2} ms, median {:.2} ms, max {:.2} ms; process CPU per tick {:.2} ms",
        start.elapsed().as_secs_f64(),
        wall[wall.len() / 2],
        wall[wall.len() - 1],
        (cpu_after - cpu_before) as f64 / 1_000.0 / ticks as f64,
    );
    let idle_cpu = {
        sampler.release();
        let before = process_cpu_micros();
        thread::sleep(Duration::from_millis(5_000));
        (process_cpu_micros() - before) as f64 / 1_000.0
    };
    println!("process CPU in 5 s after release: {idle_cpu:.2} ms");
}

/// User plus system CPU time of this process, in microseconds, including every thread.
fn process_cpu_micros() -> u64 {
    let mut usage = std::mem::MaybeUninit::<libc::rusage>::zeroed();
    // SAFETY: `usage` is a valid out pointer for `getrusage`.
    let status = unsafe { libc::getrusage(libc::RUSAGE_SELF, usage.as_mut_ptr()) };
    assert_eq!(status, 0);
    // SAFETY: `getrusage` filled the structure.
    let usage = unsafe { usage.assume_init() };
    let micros = |time: libc::timeval| (time.tv_sec as u64) * 1_000_000 + time.tv_usec as u64;
    micros(usage.ru_utime) + micros(usage.ru_stime)
}
