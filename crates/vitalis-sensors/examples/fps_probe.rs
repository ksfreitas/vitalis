//! Live check of the frame-rate reading (Phase W5, task T110), with a diagnostic event histogram.
//!
//! Build once, then run without elevation as a member of Performance Log Users:
//!
//! ```text
//! cargo build -p vitalis-sensors --example fps_probe --release --locked
//! target\release\examples\fps_probe.exe --seconds 8 --pid 1234 --session-name Vitalis-FPS-check --histogram
//! ```
//!
//! The sampler runs for `--seconds` (default 10) in the session `--session-name` (default `Vitalis-FPS`).
//! Each second the probe prints the sampler reading and the foreground process, and the CPU time of the probe.
//! The probe refuses to start when a session with one of its names is already listed by `logman query -ets`:
//! starting a session stops any session with the same name, so a test must use its own name while the
//! application's `Vitalis-FPS` session runs.
//!
//! `--histogram` adds a diagnostic session, `<name>-hist`, that is separate from the sampler. It enables the
//! DxgKrnl, DXGI and Dwm-Core providers with `--keywords` (default: all bits) and counts the events by
//! provider and event ID. For `--pid` (default: the foreground process when the probe starts) it prints the
//! events per second, counted from the event timestamps. The histogram code lives here, not in `fps_etw.rs`.
//! The probe installs nothing and changes no system setting.
//!
//! `--same-image` checks the app-level reading: the app is the process given by `--pid`, else the foreground
//! process when the probe starts. The probe lists the processes that share its image file name, as the sampler
//! does (`fps_etw::same_image_pids`), and times that enumeration (average and worst of ten calls). With
//! `--histogram` it also prints the per-second maximum of DxgKrnl 0x00b8 over those processes, counted from the
//! events. The sampler's reading always follows the real foreground window, so it is printed each second as it is.
//!
//! The Windows part is compiled only on Windows. On other systems `main` prints a short notice.

#[cfg(not(windows))]
fn main() {
    println!("The frame-rate probe runs only on Windows.");
}

#[cfg(windows)]
fn main() {
    let code = match imp::Options::parse(std::env::args().skip(1)) {
        Ok(options) => imp::run(&options),
        Err(message) => {
            eprintln!("{message}");
            eprintln!("{}", imp::USAGE);
            2
        }
    };
    std::process::exit(code);
}

#[cfg(windows)]
mod imp {
    use std::collections::BTreeMap;
    use std::ffi::c_void;
    use std::iter::once;
    use std::mem::size_of;
    use std::path::Path;
    use std::process::Command;
    use std::ptr::null;
    use std::sync::{Arc, Mutex, MutexGuard, PoisonError};
    use std::thread::{sleep, JoinHandle};
    use std::time::{Duration, Instant};

    use vitalis_sensors::windows::fps_etw::{same_image_pids, FpsSampler};
    use windows_sys::core::GUID;
    use windows_sys::Win32::Foundation::{CloseHandle, FILETIME};
    use windows_sys::Win32::System::Diagnostics::Etw::{
        CloseTrace, ControlTraceW, EnableTraceEx2, OpenTraceW, ProcessTrace, StartTraceW,
        CONTROLTRACE_HANDLE, EVENT_CONTROL_CODE_ENABLE_PROVIDER, EVENT_RECORD,
        EVENT_TRACE_CONTROL_QUERY, EVENT_TRACE_CONTROL_STOP, EVENT_TRACE_LOGFILEW,
        EVENT_TRACE_LOGFILEW_0, EVENT_TRACE_LOGFILEW_1, EVENT_TRACE_PROPERTIES,
        EVENT_TRACE_REAL_TIME_MODE, PROCESSTRACE_HANDLE, PROCESS_TRACE_MODE_EVENT_RECORD,
        PROCESS_TRACE_MODE_REAL_TIME, WNODE_FLAG_TRACED_GUID,
    };
    use windows_sys::Win32::System::SystemInformation::GetSystemTimePreciseAsFileTime;
    use windows_sys::Win32::System::Threading::{
        GetCurrentProcess, GetProcessTimes, OpenProcess, QueryFullProcessImageNameW,
        PROCESS_QUERY_LIMITED_INFORMATION,
    };
    use windows_sys::Win32::UI::WindowsAndMessaging::{
        GetForegroundWindow, GetWindowThreadProcessId,
    };

    /// Microsoft-Windows-DxgKrnl, {802EC45A-1E99-4B83-9920-87C98277BA9D}.
    const DXGKRNL: GUID = GUID {
        data1: 0x802E_C45A,
        data2: 0x1E99,
        data3: 0x4B83,
        data4: [0x99, 0x20, 0x87, 0xC9, 0x82, 0x77, 0xBA, 0x9D],
    };
    /// Microsoft-Windows-DXGI, {CA11C036-0102-4A2D-A6AD-F03CFED5D3C9}.
    const DXGI: GUID = GUID {
        data1: 0xCA11_C036,
        data2: 0x0102,
        data3: 0x4A2D,
        data4: [0xA6, 0xAD, 0xF0, 0x3C, 0xFE, 0xD5, 0xD3, 0xC9],
    };
    /// Microsoft-Windows-Dwm-Core, {9E9BBA3C-2E38-40CB-99F4-9E8281425164}.
    const DWM_CORE: GUID = GUID {
        data1: 0x9E9B_BA3C,
        data2: 0x2E38,
        data3: 0x40CB,
        data4: [0x99, 0xF4, 0x9E, 0x82, 0x81, 0x42, 0x51, 0x64],
    };

    /// DxgKrnl `Present_Info`, the event that the sampler counts.
    const DXGKRNL_PRESENT_INFO: u16 = 0x00b8;
    /// DXGI `Present::Start`, the event that a windowed application's present may show as.
    const DXGI_PRESENT_START: u16 = 42;

    /// Ticks per second of the event timestamps: FILETIME units of 100 ns.
    const TICKS_PER_SECOND: u64 = 10_000_000;
    /// Seconds of per-second bins kept for the target process.
    const MAX_BINS: usize = 64;
    /// Verbose level, which the histogram session enables for every keyword.
    const TRACE_LEVEL_VERBOSE: u8 = 5;
    /// The session name when `--session-name` is not given: the name of the application's session.
    const DEFAULT_SESSION: &str = "Vitalis-FPS";

    pub const USAGE: &str = "usage: fps_probe [--seconds N] [--pid N] [--session-name NAME] [--histogram] [--keywords HEX] [--same-image]";

    /// The probe's arguments.
    pub struct Options {
        pub seconds: u32,
        pub pid: Option<u32>,
        pub session_name: String,
        pub histogram: bool,
        pub keywords: u64,
        pub same_image: bool,
    }

    impl Options {
        /// Parses the arguments after the program name. Unknown arguments are errors.
        pub fn parse(args: impl Iterator<Item = String>) -> Result<Options, String> {
            let mut options = Options {
                seconds: 10,
                pid: None,
                session_name: DEFAULT_SESSION.to_owned(),
                histogram: false,
                keywords: u64::MAX,
                same_image: false,
            };
            let mut args = args;
            while let Some(arg) = args.next() {
                match arg.as_str() {
                    "--seconds" => {
                        options.seconds = value(&mut args, &arg)?
                            .parse()
                            .map_err(|_| "--seconds needs a whole number".to_owned())?;
                        if !(1..=600).contains(&options.seconds) {
                            return Err("--seconds must be from 1 to 600".to_owned());
                        }
                    }
                    "--pid" => {
                        options.pid = Some(
                            value(&mut args, &arg)?
                                .parse()
                                .map_err(|_| "--pid needs a process ID".to_owned())?,
                        );
                    }
                    "--session-name" => {
                        let name = value(&mut args, &arg)?;
                        if name.is_empty() || name.len() > 200 || name.contains('\0') {
                            return Err("--session-name needs 1 to 200 characters".to_owned());
                        }
                        options.session_name = name;
                    }
                    "--histogram" => options.histogram = true,
                    "--same-image" => options.same_image = true,
                    "--keywords" => {
                        let text = value(&mut args, &arg)?;
                        let digits = text.trim_start_matches("0x").trim_start_matches("0X");
                        options.keywords = u64::from_str_radix(digits, 16)
                            .map_err(|_| "--keywords needs a hexadecimal mask".to_owned())?;
                    }
                    other => return Err(format!("unknown argument {other}")),
                }
            }
            Ok(options)
        }
    }

    /// The value that follows a flag.
    fn value(args: &mut impl Iterator<Item = String>, flag: &str) -> Result<String, String> {
        args.next().ok_or_else(|| format!("{flag} needs a value"))
    }

    /// `name` as a NUL-terminated UTF-16 string.
    fn wide(name: &str) -> Vec<u16> {
        name.encode_utf16().chain(once(0)).collect()
    }

    /// Kernel plus user CPU time of this process, in seconds.
    fn cpu_seconds() -> f64 {
        let filetime = || FILETIME {
            dwLowDateTime: 0,
            dwHighDateTime: 0,
        };
        let (mut creation, mut exit) = (filetime(), filetime());
        let (mut kernel, mut user) = (filetime(), filetime());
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

    /// The current system time in FILETIME units, the clock of the session timestamps.
    fn system_time_now() -> u64 {
        let mut time = FILETIME {
            dwLowDateTime: 0,
            dwHighDateTime: 0,
        };
        // SAFETY: `time` is a valid out pointer.
        unsafe { GetSystemTimePreciseAsFileTime(&mut time) };
        (u64::from(time.dwHighDateTime) << 32) | u64::from(time.dwLowDateTime)
    }

    /// Whether `logman query -ets` lists a session whose name is `name`, or `None` when logman cannot run.
    fn session_listed(name: &str) -> Option<bool> {
        match Command::new("logman").args(["query", "-ets"]).output() {
            Ok(output) => Some(
                String::from_utf8_lossy(&output.stdout)
                    .lines()
                    .any(|line| line.split_whitespace().next() == Some(name)),
            ),
            Err(error) => {
                println!("logman could not run: {error}");
                None
            }
        }
    }

    /// The foreground window's process ID, or `None` when there is no foreground window.
    fn foreground_pid() -> Option<u32> {
        // SAFETY: GetForegroundWindow takes no arguments and returns a window handle or null.
        let window = unsafe { GetForegroundWindow() };
        if window.is_null() {
            return None;
        }
        let mut pid: u32 = 0;
        // SAFETY: `window` came from GetForegroundWindow, and `pid` is a valid out pointer.
        unsafe { GetWindowThreadProcessId(window, &mut pid) };
        (pid != 0).then_some(pid)
    }

    /// The file name of a process's image, or `?` when it cannot be read.
    fn image_name(pid: u32) -> String {
        // SAFETY: OpenProcess with query-limited rights returns a handle or null. The handle is closed below.
        let process = unsafe { OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, 0, pid) };
        if process.is_null() {
            return "?".to_owned();
        }
        let mut buffer = vec![0u16; 1024];
        let mut size = buffer.len() as u32;
        // SAFETY: `process` is open, and `buffer` holds `size` UTF-16 units for the call.
        let ok = unsafe { QueryFullProcessImageNameW(process, 0, buffer.as_mut_ptr(), &mut size) };
        // SAFETY: `process` came from OpenProcess above and is closed once.
        unsafe { CloseHandle(process) };
        if ok == 0 {
            return "?".to_owned();
        }
        let full = String::from_utf16_lossy(&buffer[..size as usize]);
        Path::new(&full)
            .file_name()
            .map(|name| name.to_string_lossy().into_owned())
            .unwrap_or(full)
    }

    /// A process ID with its image name, or `none`.
    fn describe(pid: Option<u32>) -> String {
        pid.map_or_else(
            || "none".to_owned(),
            |pid| format!("{pid} ({})", image_name(pid)),
        )
    }

    fn same(a: &GUID, b: &GUID) -> bool {
        a.data1 == b.data1 && a.data2 == b.data2 && a.data3 == b.data3 && a.data4 == b.data4
    }

    /// The provider of an event, for the report.
    #[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
    enum Provider {
        DxgKrnl,
        Dxgi,
        DwmCore,
        /// Another provider, by the first field of its GUID.
        Other(u32),
    }

    impl Provider {
        fn of(id: &GUID) -> Provider {
            if same(id, &DXGKRNL) {
                Provider::DxgKrnl
            } else if same(id, &DXGI) {
                Provider::Dxgi
            } else if same(id, &DWM_CORE) {
                Provider::DwmCore
            } else {
                Provider::Other(id.data1)
            }
        }

        fn label(self) -> String {
            match self {
                Provider::DxgKrnl => "DxgKrnl".to_owned(),
                Provider::Dxgi => "DXGI".to_owned(),
                Provider::DwmCore => "Dwm-Core".to_owned(),
                Provider::Other(first) => format!("{first:08X}"),
            }
        }
    }

    /// Events of one (provider, event ID) pair.
    #[derive(Debug, Default)]
    struct Row {
        total: u64,
        /// Events of the target process.
        target_total: u64,
        /// Events of the target process per second, counted from the start of the histogram.
        target_per_second: Vec<u64>,
    }

    /// What the histogram callback collects. The consumer thread is its only writer while it runs.
    #[derive(Debug, Default)]
    struct Tally {
        /// The process whose events are counted per second.
        target: Option<u32>,
        /// The processes that share the app's image (`--same-image`). Empty otherwise.
        set: Vec<u32>,
        /// DxgKrnl `Present_Info` per second of each process of `set`, from the start.
        set_bins: BTreeMap<u32, Vec<u64>>,
        /// System time in FILETIME units when the histogram started.
        start_ticks: u64,
        rows: BTreeMap<(Provider, u16), Row>,
        /// Events that the sampler counts (DxgKrnl `Present_Info` and DXGI `Present::Start`), per process.
        frames_by_pid: BTreeMap<u32, u64>,
        events: u64,
        /// The timestamp and the system time of the first event on arrival.
        first_event: Option<(u64, u64)>,
        lag_sum_ms: f64,
        lag_max_ms: f64,
    }

    impl Tally {
        fn record(&mut self, record: &EVENT_RECORD, now: u64) {
            let header = &record.EventHeader;
            let ts = header.TimeStamp as u64;
            let provider = Provider::of(&header.ProviderId);
            let id = header.EventDescriptor.Id;
            let pid = header.ProcessId;
            let (target, start_ticks) = (self.target, self.start_ticks);

            self.events += 1;
            self.first_event.get_or_insert((ts, now));
            let lag_ms = (now as f64 - ts as f64) / 10_000.0;
            self.lag_sum_ms += lag_ms;
            if lag_ms > self.lag_max_ms {
                self.lag_max_ms = lag_ms;
            }

            let row = self.rows.entry((provider, id)).or_default();
            row.total += 1;
            if Some(pid) == target {
                row.target_total += 1;
                let bin = (ts.saturating_sub(start_ticks) / TICKS_PER_SECOND) as usize;
                if bin < MAX_BINS {
                    if row.target_per_second.len() <= bin {
                        row.target_per_second.resize(bin + 1, 0);
                    }
                    row.target_per_second[bin] += 1;
                }
            }

            if provider == Provider::DxgKrnl
                && id == DXGKRNL_PRESENT_INFO
                && self.set.contains(&pid)
            {
                let bin = (ts.saturating_sub(start_ticks) / TICKS_PER_SECOND) as usize;
                if bin < MAX_BINS {
                    let bins = self.set_bins.entry(pid).or_default();
                    if bins.len() <= bin {
                        bins.resize(bin + 1, 0);
                    }
                    bins[bin] += 1;
                }
            }

            let frame = (provider == Provider::DxgKrnl && id == DXGKRNL_PRESENT_INFO)
                || (provider == Provider::Dxgi && id == DXGI_PRESENT_START);
            if frame {
                *self.frames_by_pid.entry(pid).or_insert(0) += 1;
            }
        }
    }

    fn lock(tally: &Mutex<Tally>) -> MutexGuard<'_, Tally> {
        tally.lock().unwrap_or_else(PoisonError::into_inner)
    }

    /// The ETW callback of the histogram session. It runs on the histogram's consumer thread.
    ///
    /// # Safety
    ///
    /// ETW calls it with a valid record, or null, for the duration of the call.
    unsafe extern "system" fn on_event(record: *mut EVENT_RECORD) {
        // SAFETY: ETW passes a valid record for the duration of the call, or null.
        let Some(record) = (unsafe { record.as_ref() }) else {
            return;
        };
        // SAFETY: the context is the `Mutex<Tally>` pointer that `start_histogram` set. It outlives the
        // consumer thread, which `Histogram::finish` joins before the Arc is released.
        let Some(tally) = (unsafe { (record.UserContext as *const Mutex<Tally>).as_ref() }) else {
            return;
        };
        let now = system_time_now();
        lock(tally).record(record, now);
    }

    /// The `EVENT_TRACE_PROPERTIES` header with the session name right after it, in one 8-byte aligned
    /// allocation. The session is real-time, with the system time clock, as in the sampler.
    fn properties(name: &[u16]) -> Vec<u64> {
        let header_size = size_of::<EVENT_TRACE_PROPERTIES>();
        let total = header_size + name.len() * 2;
        let mut words = vec![0u64; total.div_ceil(8)];
        let mut header = EVENT_TRACE_PROPERTIES::default();
        header.Wnode.BufferSize = total as u32;
        header.Wnode.Flags = WNODE_FLAG_TRACED_GUID;
        header.Wnode.ClientContext = 2;
        header.LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
        header.BufferSize = 64;
        header.MinimumBuffers = 16;
        header.MaximumBuffers = 64;
        header.FlushTimer = 1;
        header.LoggerNameOffset = header_size as u32;
        // SAFETY: `words` holds `total` bytes and is 8-byte aligned, the alignment of the header. The
        // header is written first, then the name is copied right after it, inside the same allocation.
        unsafe {
            let base = words.as_mut_ptr().cast::<u8>();
            std::ptr::write(base.cast::<EVENT_TRACE_PROPERTIES>(), header);
            std::ptr::copy_nonoverlapping(
                name.as_ptr().cast::<u8>(),
                base.add(header_size),
                name.len() * 2,
            );
        }
        words
    }

    /// The pointer that the ETW calls take, into a buffer from [`properties`].
    fn props_ptr(words: &mut [u64]) -> *mut EVENT_TRACE_PROPERTIES {
        words.as_mut_ptr().cast()
    }

    /// Stops the session that `controller` controls. A failure is ignored.
    fn stop_quietly(controller: CONTROLTRACE_HANDLE, name: &[u16]) {
        let mut words = properties(name);
        // SAFETY: `controller` came from StartTraceW, and the properties are valid for the call.
        unsafe {
            ControlTraceW(
                controller,
                null(),
                props_ptr(&mut words),
                EVENT_TRACE_CONTROL_STOP,
            )
        };
    }

    /// The diagnostic session: DxgKrnl, DXGI and Dwm-Core with the given keywords, counted by the tally.
    struct Histogram {
        controller: CONTROLTRACE_HANDLE,
        trace: PROCESSTRACE_HANDLE,
        consumer: Option<JoinHandle<()>>,
        tally: Arc<Mutex<Tally>>,
        name: Vec<u16>,
    }

    impl Histogram {
        /// Reads the events lost by the session, stops it, joins the consumer and returns the tally.
        /// A second call returns an empty tally.
        fn finish(&mut self) -> (u32, Tally) {
            let Some(consumer) = self.consumer.take() else {
                return (0, Tally::default());
            };
            let mut words = properties(&self.name);
            let props = props_ptr(&mut words);
            // SAFETY: `controller` came from StartTraceW, and the properties are valid for the calls.
            unsafe { ControlTraceW(self.controller, null(), props, EVENT_TRACE_CONTROL_QUERY) };
            // SAFETY: the query filled the header of the properties.
            let lost = unsafe { (*props).EventsLost };
            // SAFETY: as above. Stopping ends ProcessTrace, so the consumer returns.
            unsafe { ControlTraceW(self.controller, null(), props, EVENT_TRACE_CONTROL_STOP) };
            let _ = consumer.join();
            // SAFETY: `trace` came from OpenTraceW, and the consumer thread has returned.
            unsafe { CloseTrace(self.trace) };
            let tally = std::mem::take(&mut *lock(&self.tally));
            (lost, tally)
        }
    }

    impl Drop for Histogram {
        fn drop(&mut self) {
            let _ = self.finish();
        }
    }

    /// Starts the diagnostic session `name` and its consumer thread. A failure stops whatever was started.
    fn start_histogram(
        name: &[u16],
        keywords: u64,
        target: Option<u32>,
        set: Vec<u32>,
        start_ticks: u64,
    ) -> Result<Histogram, String> {
        let mut words = properties(name);
        let mut controller = CONTROLTRACE_HANDLE::default();
        // SAFETY: `controller` receives the handle, and the name and properties are valid for the call.
        let code = unsafe { StartTraceW(&mut controller, name.as_ptr(), props_ptr(&mut words)) };
        if code != 0 {
            return Err(format!("StartTraceW returned {code}"));
        }
        for (guid, label) in [
            (&DXGKRNL, "DxgKrnl"),
            (&DXGI, "DXGI"),
            (&DWM_CORE, "Dwm-Core"),
        ] {
            // SAFETY: the provider GUID is a constant, and a null parameter pointer means no extra parameters.
            let code = unsafe {
                EnableTraceEx2(
                    controller,
                    guid,
                    EVENT_CONTROL_CODE_ENABLE_PROVIDER,
                    TRACE_LEVEL_VERBOSE,
                    keywords,
                    0,
                    0,
                    null(),
                )
            };
            if code != 0 {
                stop_quietly(controller, name);
                return Err(format!("EnableTraceEx2 for {label} returned {code}"));
            }
        }

        let tally = Arc::new(Mutex::new(Tally {
            target,
            set,
            start_ticks,
            ..Tally::default()
        }));
        let mut logfile = EVENT_TRACE_LOGFILEW {
            LoggerName: name.as_ptr().cast_mut(),
            Anonymous1: EVENT_TRACE_LOGFILEW_0 {
                ProcessTraceMode: PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD,
            },
            Anonymous2: EVENT_TRACE_LOGFILEW_1 {
                EventRecordCallback: Some(on_event),
            },
            Context: Arc::as_ptr(&tally) as *mut c_void,
            ..Default::default()
        };
        // SAFETY: `logfile` is initialized above. The name is alive during the call, and the tally is
        // alive until the consumer thread is joined.
        let trace = unsafe { OpenTraceW(&mut logfile) };
        if trace.Value == u64::MAX {
            stop_quietly(controller, name);
            return Err("OpenTraceW failed".to_owned());
        }
        let consumer = std::thread::Builder::new()
            .name("fps-probe-histogram".to_owned())
            .spawn(move || {
                let handles = [trace];
                // SAFETY: `handles` holds one open trace handle for the call. ProcessTrace returns after
                // the session stops.
                unsafe { ProcessTrace(handles.as_ptr(), 1, null(), null()) };
            });
        match consumer {
            Ok(consumer) => Ok(Histogram {
                controller,
                trace,
                consumer: Some(consumer),
                tally,
                name: name.to_vec(),
            }),
            Err(error) => {
                stop_quietly(controller, name);
                // SAFETY: `trace` came from OpenTraceW, and no thread uses it.
                unsafe { CloseTrace(trace) };
                Err(format!("consumer thread: {error}"))
            }
        }
    }

    /// Prints the histogram: the event clock check, the delivery lag, the events by provider and ID, and
    /// the processes that present most.
    fn report(tally: &Tally, lost: u32, target: Option<u32>, seconds: u32, keywords: u64) {
        println!();
        println!(
            "== histogram: {} events in {seconds} s, keywords 0x{keywords:016X}, events lost {lost}",
            tally.events
        );
        match tally.first_event {
            Some((ts, now)) => println!(
                "event clock: the first event was {:.1} ms old on arrival (a small value means FILETIME timestamps)",
                (now as f64 - ts as f64) / 10_000.0
            ),
            None => println!("event clock: no events"),
        }
        if tally.events > 0 {
            println!(
                "delivery lag: average {:.0} ms, max {:.0} ms",
                tally.lag_sum_ms / tally.events as f64,
                tally.lag_max_ms
            );
        }
        println!("target pid: {}", describe(target));
        let mut per_provider: BTreeMap<Provider, (u64, u64)> = BTreeMap::new();
        for (&(provider, _), row) in &tally.rows {
            let sums = per_provider.entry(provider).or_default();
            sums.0 += row.total;
            sums.1 += row.target_total;
        }
        for (provider, (total, target_total)) in &per_provider {
            println!(
                "provider {:<9} events {total:>9}, target {target_total:>9}",
                provider.label()
            );
        }
        println!(
            "{:<9} {:>7} {:>9} {:>9}  target events per second, from the start",
            "provider", "id", "total", "target"
        );
        let mut rows: Vec<(&(Provider, u16), &Row)> = tally.rows.iter().collect();
        rows.sort_by_key(|(_, row)| std::cmp::Reverse((row.target_total, row.total)));
        for (key, row) in rows.iter().take(60) {
            let (provider, id) = (key.0, key.1);
            let bins: Vec<String> = row.target_per_second.iter().map(u64::to_string).collect();
            println!(
                "{:<9} 0x{:04x} {:>9} {:>9}  {}",
                provider.label(),
                id,
                row.total,
                row.target_total,
                bins.join(" ")
            );
        }
        let mut pids: Vec<(u32, u64)> = tally
            .frames_by_pid
            .iter()
            .map(|(&pid, &count)| (pid, count))
            .collect();
        pids.sort_by_key(|&(_, count)| std::cmp::Reverse(count));
        println!("processes by DxgKrnl 0x00b8 and DXGI 42 events, top 8:");
        for &(pid, count) in pids.iter().take(8) {
            println!("  pid {pid:>7} {:<32} {count}", image_name(pid));
        }
        if !tally.set.is_empty() {
            // The sampler's rule: the busiest process of the set, per second, not the sum.
            let run = (seconds as usize).min(MAX_BINS);
            let per_second: Vec<String> = (0..run)
                .map(|second| {
                    tally
                        .set_bins
                        .values()
                        .map(|bins| bins.get(second).copied().unwrap_or(0))
                        .max()
                        .unwrap_or(0)
                        .to_string()
                })
                .collect();
            println!(
                "same-image maximum of DxgKrnl 0x00b8 per second, over {} processes: {}",
                tally.set.len(),
                per_second.join(" ")
            );
            let mut totals: Vec<(u32, u64)> = tally
                .set_bins
                .iter()
                .map(|(&pid, bins)| (pid, bins.iter().sum()))
                .collect();
            totals.sort_by_key(|&(_, total)| std::cmp::Reverse(total));
            for &(pid, total) in totals.iter().take(8) {
                println!("  set pid {pid:>7} {:<32} {total}", image_name(pid));
            }
        }
    }

    /// The image file name of `pid` and the processes that share it, for `--same-image`. Enumerates ten
    /// times and prints the average and the worst time of a call, so the cost of a refresh is measured.
    fn same_image_set(pid: u32) -> Vec<u32> {
        let image = image_name(pid);
        if image == "?" {
            println!("same-image: the image of pid {pid} cannot be read, so no set");
            return Vec::new();
        }
        let mut set = Vec::new();
        let (mut total_ms, mut worst_ms) = (0.0f64, 0.0f64);
        for call in 0..10 {
            let started = Instant::now();
            let pids = same_image_pids(&image);
            let ms = started.elapsed().as_secs_f64() * 1000.0;
            if call == 0 {
                set = pids;
            }
            total_ms += ms;
            worst_ms = worst_ms.max(ms);
        }
        println!(
            "same-image: app {image} (pid {pid}), {} processes share it: {set:?}; enumeration {:.2} ms on average, {:.2} ms worst of 10",
            set.len(),
            total_ms / 10.0,
            worst_ms
        );
        set
    }

    /// Runs the probe and returns the process exit code: 0 when it ran, 1 when it refused or could not start.
    pub fn run(options: &Options) -> i32 {
        let hist_name = format!("{}-hist", options.session_name);
        let mut names = vec![options.session_name.as_str()];
        if options.histogram {
            names.push(hist_name.as_str());
        }
        for name in names {
            match session_listed(name) {
                Some(false) => {}
                Some(true) => {
                    println!(
                        "refused: a session named {name} is already listed by logman. Starting a session with \
                         that name stops it. Pass --session-name with a name that no session uses."
                    );
                    return 1;
                }
                None => return 1,
            }
        }

        let mut sampler = FpsSampler::with_session_name(&options.session_name);
        println!("permission: {:?}", sampler.permission());
        let target = options.pid.or_else(foreground_pid);
        let app_set = match (options.same_image, target) {
            (true, Some(pid)) => same_image_set(pid),
            (true, None) => {
                println!(
                    "same-image: there is no app to read (no foreground process and no --pid)"
                );
                Vec::new()
            }
            (false, _) => Vec::new(),
        };
        let start_ticks = system_time_now();
        let mut histogram = if options.histogram {
            match start_histogram(
                &wide(&hist_name),
                options.keywords,
                target,
                app_set,
                start_ticks,
            ) {
                Ok(histogram) => Some(histogram),
                Err(message) => {
                    println!("histogram session {hist_name} not started: {message}");
                    return 1;
                }
            }
        } else {
            None
        };

        sampler.set_enabled(true);
        println!(
            "sampler session {}: running {}",
            options.session_name,
            sampler.is_running()
        );
        let started = Instant::now();
        let mut last_cpu = cpu_seconds();
        for second in 1..=options.seconds {
            let wake = started + Duration::from_secs(u64::from(second));
            sleep(wake.saturating_duration_since(Instant::now()));
            let reading = match sampler.latest() {
                Ok(reading) => format!("{:.0} fps", reading.fps),
                Err(reason) => format!("unavailable ({reason:?})"),
            };
            let foreground = match foreground_pid() {
                Some(pid) => format!("foreground {} (pid {pid})", image_name(pid)),
                None => "no foreground window".to_owned(),
            };
            let cpu = cpu_seconds();
            println!(
                "t={second:>2} s  sampler {reading:<16} {foreground}  cpu {:.1} ms this second",
                (cpu - last_cpu) * 1000.0
            );
            last_cpu = cpu;
        }
        sampler.set_enabled(false);
        println!("sampler running after stop: {}", sampler.is_running());
        println!(
            "session {} listed after stop: {:?}",
            options.session_name,
            session_listed(&options.session_name)
        );

        if let Some(mut histogram) = histogram.take() {
            let (lost, tally) = histogram.finish();
            drop(histogram);
            report(&tally, lost, target, options.seconds, options.keywords);
            println!(
                "session {hist_name} listed after stop: {:?}",
                session_listed(&hist_name)
            );
        }
        0
    }
}
