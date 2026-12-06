//! Live check of the frame-rate reading (Phase W5, task T110).
//!
//! Run `cargo run -p vitalis-sensors --example fps_probe` on Windows as a member of Performance Log
//! Users, without elevation. The sampler is enabled for 10 seconds. Each second the probe prints the
//! frame rate of the foreground process and the CPU time that this process used in that second. Then
//! the sampler is disabled, and `logman query -ets` confirms that the session `Vitalis-FPS` is gone.
//! The probe installs nothing and changes no system setting.
//!
//! The Windows part is compiled only on Windows. On other systems `main` prints a short notice.

#[cfg(not(windows))]
fn main() {
    println!("The frame-rate probe runs only on Windows.");
}

#[cfg(windows)]
fn main() {
    imp::run();
}

#[cfg(windows)]
mod imp {
    use std::process::Command;
    use std::thread::sleep;
    use std::time::{Duration, Instant};

    use vitalis_sensors::windows::fps_etw::FpsSampler;
    use windows_sys::Win32::Foundation::FILETIME;
    use windows_sys::Win32::System::Threading::{GetCurrentProcess, GetProcessTimes};

    /// How long the sampler stays enabled.
    const SECONDS: u32 = 10;

    /// The session that the sampler must not leave behind.
    const SESSION: &str = "Vitalis-FPS";

    /// Kernel plus user CPU time of this process, in seconds.
    fn cpu_seconds() -> f64 {
        let mut creation = FILETIME {
            dwLowDateTime: 0,
            dwHighDateTime: 0,
        };
        let mut exit = FILETIME {
            dwLowDateTime: 0,
            dwHighDateTime: 0,
        };
        let mut kernel = FILETIME {
            dwLowDateTime: 0,
            dwHighDateTime: 0,
        };
        let mut user = FILETIME {
            dwLowDateTime: 0,
            dwHighDateTime: 0,
        };
        // SAFETY: the pseudo handle of the current process is always valid, and every FILETIME is a
        // valid out pointer.
        unsafe {
            GetProcessTimes(
                GetCurrentProcess(),
                &mut creation,
                &mut exit,
                &mut kernel,
                &mut user,
            )
        };
        // FILETIME counts 100 ns units.
        let ticks = |time: &FILETIME| {
            ((u64::from(time.dwHighDateTime) << 32) | u64::from(time.dwLowDateTime)) as f64
        };
        (ticks(&kernel) + ticks(&user)) / 10_000_000.0
    }

    /// Whether `logman query -ets` lists the session, or `None` when logman cannot run.
    fn session_listed() -> Option<bool> {
        match Command::new("logman").args(["query", "-ets"]).output() {
            Ok(output) => Some(String::from_utf8_lossy(&output.stdout).contains(SESSION)),
            Err(error) => {
                println!("logman could not run: {error}");
                None
            }
        }
    }

    pub fn run() {
        let mut sampler = FpsSampler::new();
        println!("permission: {:?}", sampler.permission());
        println!("session listed before enable: {:?}", session_listed());

        let before_enable = cpu_seconds();
        sampler.set_enabled(true);
        let after_enable = cpu_seconds();
        println!(
            "enable: {:.1} ms CPU",
            (after_enable - before_enable) * 1000.0
        );

        let started = Instant::now();
        let mut last_cpu = after_enable;
        for second in 1..=SECONDS {
            let wake = started + Duration::from_secs(u64::from(second));
            sleep(wake.saturating_duration_since(Instant::now()));
            let reading = match sampler.latest() {
                Ok(reading) => format!("{:.0} fps", reading.fps),
                Err(reason) => format!("unavailable ({reason:?})"),
            };
            let cpu = cpu_seconds();
            println!(
                "t={second:>2} s  {reading}  cpu {:.1} ms this second",
                (cpu - last_cpu) * 1000.0
            );
            last_cpu = cpu;
        }

        let before_disable = cpu_seconds();
        sampler.set_enabled(false);
        let after_disable = cpu_seconds();
        println!(
            "disable: {:.1} ms CPU",
            (after_disable - before_disable) * 1000.0
        );
        println!("session listed after disable: {:?}", session_listed());
        println!("latest while disabled: {:?}", sampler.latest());
    }
}
