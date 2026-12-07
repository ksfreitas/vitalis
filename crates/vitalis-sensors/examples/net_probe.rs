//! Feasibility probe for the per-process network reading (ADR 0009, task T149).
//!
//! The probe starts a real-time ETW session with a random name, enables the provider
//! `Microsoft-Windows-Kernel-Network` ({7DD42A49-5329-4832-8DFD-43D979153A88}) with the IPv4 and IPv6
//! keywords at level Informational, and consumes its events for `--seconds` (default 8). It prints:
//!
//! - the result of `StartTraceW` and `EnableTraceEx2` (a code of 5 is access denied, which needs elevation),
//! - the events by event ID,
//! - the fixed-width fields of the first events of each send and receive ID, as `TdhGetEventInformation`
//!   describes them, with their values,
//! - the processes with the most bytes per second: received (down) and sent (up), attributed to the `PID`
//!   field when the event has one, else to the process ID in the event header. The bytes are the first field
//!   whose name contains `size` or `byte`.
//!
//! Build once, then run without elevation as a member of Performance Log Users:
//!
//! ```text
//! cargo build -p vitalis-sensors --example net_probe --locked
//! target\debug\examples\net_probe.exe --seconds 8
//! ```
//!
//! `--provider` (`kernel-network`, `dxgkrnl` or a GUID in braces), `--keywords` (hex), `--level` select the
//! provider to enable. `--send-id N` and `--recv-id N` (repeatable) name the event IDs whose bytes are counted;
//! by default they are the Kernel-Network IDs (10, 26, 42, 58 and 11, 27, 43, 59).
//!
//! `--system-logger` also asks for the NT Kernel Logger route (`EVENT_TRACE_SYSTEM_LOGGER_MODE` with
//! `EVENT_TRACE_FLAG_NETWORK_TCPIP`) and prints the result of `StartTraceW` only. When that call succeeds, the
//! probe stops the session again at once. When the session already exists, the probe leaves it alone.
//!
//! `--sampler` runs the real `NetProcessSampler` (ADR 0009, the Network panel list) for `--seconds` instead of the raw
//! session above. It prints the list every second, the event counts by ID and the decoded fields of the first
//! counted event of each ID. It uses a session name of its own, so a Vitalis session that is running is never
//! stopped. Without elevation it prints the `NeedsElevation` reason and starts nothing. The owner's self-check, in
//! an elevated PowerShell:
//!
//! ```text
//! target\debug\examples\net_probe.exe --sampler --seconds 8
//! ```
//!
//! The probe generates no traffic and changes no system setting. Its session is never `Vitalis-FPS`, because
//! its name is random, and it is stopped before the probe exits.

#[cfg(not(windows))]
fn main() {
    println!("The network probe runs only on Windows.");
}

#[cfg(windows)]
fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    std::process::exit(imp::run(&args));
}

#[cfg(windows)]
mod imp {
    use std::collections::{BTreeMap, HashMap};
    use std::ffi::c_void;
    use std::iter::once;
    use std::mem::size_of;
    use std::ptr::{addr_of, null, null_mut};
    use std::sync::{Arc, Mutex, MutexGuard, PoisonError};
    use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

    use vitalis_sensors::windows::net_processes::NetProcessSampler;
    use windows_sys::core::GUID;
    use windows_sys::Win32::Foundation::ERROR_INSUFFICIENT_BUFFER;
    use windows_sys::Win32::System::Diagnostics::Etw::{
        CloseTrace, ControlTraceW, EnableTraceEx2, OpenTraceW, ProcessTrace, StartTraceW,
        TdhGetEventInformation, CONTROLTRACE_HANDLE, EVENT_CONTROL_CODE_ENABLE_PROVIDER,
        EVENT_PROPERTY_INFO, EVENT_RECORD, EVENT_TRACE_CONTROL_STOP,
        EVENT_TRACE_FLAG_NETWORK_TCPIP, EVENT_TRACE_LOGFILEW, EVENT_TRACE_LOGFILEW_0,
        EVENT_TRACE_LOGFILEW_1, EVENT_TRACE_PROPERTIES, EVENT_TRACE_REAL_TIME_MODE,
        EVENT_TRACE_SYSTEM_LOGGER_MODE, PROCESSTRACE_HANDLE, PROCESS_TRACE_MODE_EVENT_RECORD,
        PROCESS_TRACE_MODE_REAL_TIME, TRACE_EVENT_INFO, WNODE_FLAG_TRACED_GUID,
    };

    /// `Microsoft-Windows-Kernel-Network`, {7DD42A49-5329-4832-8DFD-43D979153A88}.
    const KERNEL_NETWORK: GUID = GUID {
        data1: 0x7DD4_2A49,
        data2: 0x5329,
        data3: 0x4832,
        data4: [0x8D, 0xFD, 0x43, 0xD9, 0x79, 0x15, 0x3A, 0x88],
    };

    /// `Microsoft-Windows-DxgKrnl`, {802EC45A-1E99-4B83-9920-87C98277BA9D}. The frame-rate reading enables it
    /// unelevated, so it is the control of the provider checks.
    const DXGKRNL: GUID = GUID {
        data1: 0x802E_C45A,
        data2: 0x1E99,
        data3: 0x4B83,
        data4: [0x99, 0x20, 0x87, 0xC9, 0x82, 0x77, 0xBA, 0x9D],
    };

    /// The control GUID of the system trace provider (NT Kernel Logger), {9E814AAD-3204-11D2-9A82-006008A86939}.
    const SYSTEM_TRACE_CONTROL: GUID = GUID {
        data1: 0x9E81_4AAD,
        data2: 0x3204,
        data3: 0x11D2,
        data4: [0x9A, 0x82, 0x00, 0x60, 0x08, 0xA8, 0x69, 0x39],
    };

    const KEYWORD_IPV4: u64 = 0x10;
    const KEYWORD_IPV6: u64 = 0x20;
    const LEVEL_INFORMATIONAL: u8 = 4;

    /// Event IDs of a send (TCPv4, TCPv6, UDPv4, UDPv6) and of a receive, from the provider manifest
    /// (`wevtutil gp Microsoft-Windows-Kernel-Network /ge`).
    const SEND_IDS: [u16; 4] = [10, 26, 42, 58];
    const RECV_IDS: [u16; 4] = [11, 27, 43, 59];

    /// `PROPERTY_FLAGS` bits of `EVENT_PROPERTY_INFO` (`PropertyStruct`, `PropertyParamLength`, `PropertyParamCount`).
    const PROPERTY_UNWALKABLE: u32 = 1 | 2 | 4;

    /// `TDH_OUTTYPE_PORT` and `TDH_OUTTYPE_IPV4`, used to print the values.
    const OUT_PORT: u16 = 22;
    const OUT_IPV4: u16 = 23;

    /// Width in bytes of a fixed-size `TDH_INTYPE` (the values of `TDH_INTYPE_*`), or `None` for the others.
    fn fixed_width(in_type: u16) -> Option<usize> {
        match in_type {
            3 | 4 => Some(1),
            5 | 6 => Some(2),
            7 | 8 | 11 | 13 | 20 => Some(4),
            9 | 10 | 12 | 17 | 21 => Some(8),
            16 => Some(size_of::<usize>()),
            _ => None,
        }
    }

    /// One top-level property of an event: its name, its out-type and its value when it is a fixed-size scalar.
    struct Field {
        name: String,
        out_type: u16,
        value: Option<u64>,
    }

    impl Field {
        fn text(&self) -> String {
            match self.value {
                None => format!("{}=?", self.name),
                Some(value) => match self.out_type {
                    OUT_IPV4 => {
                        let b = (value as u32).to_le_bytes();
                        format!("{}={}.{}.{}.{}", self.name, b[0], b[1], b[2], b[3])
                    }
                    OUT_PORT => format!("{}={}", self.name, u16::from_be(value as u16)),
                    _ => format!("{}={}", self.name, value),
                },
            }
        }
    }

    fn field_value(fields: &[Field], name: &str) -> Option<u64> {
        fields
            .iter()
            .find(|field| field.name.eq_ignore_ascii_case(name))
            .and_then(|field| field.value)
    }

    /// Reads the NUL-terminated UTF-16 string at `ptr`.
    ///
    /// # Safety
    ///
    /// `ptr` must point to a NUL-terminated UTF-16 string that stays valid for the call.
    unsafe fn read_wide(ptr: *const u8) -> String {
        let mut units = Vec::new();
        let mut at = ptr;
        loop {
            // SAFETY: the caller guarantees a NUL-terminated UTF-16 string, so each unit read is inside it.
            let unit = unsafe { at.cast::<u16>().read_unaligned() };
            if unit == 0 {
                break;
            }
            units.push(unit);
            at = at.wrapping_add(2);
        }
        String::from_utf16_lossy(&units)
    }

    /// Decodes the top-level properties of an event with `TdhGetEventInformation`. Fixed-size scalars are read
    /// from the user data in order. The walk stops at the first structure, array or variable-length property.
    fn decode(record: &EVENT_RECORD) -> Result<Vec<Field>, u32> {
        let mut size: u32 = 0;
        // SAFETY: a null buffer with a zero size asks TDH for the size of the event information.
        let code = unsafe { TdhGetEventInformation(record, 0, null(), null_mut(), &mut size) };
        if code != ERROR_INSUFFICIENT_BUFFER {
            return Err(code);
        }
        let mut buffer = vec![0u64; (size as usize).div_ceil(8)];
        // SAFETY: `buffer` holds `size` bytes and is 8-byte aligned, as TRACE_EVENT_INFO requires.
        let code = unsafe {
            TdhGetEventInformation(
                record,
                0,
                null(),
                buffer.as_mut_ptr().cast::<TRACE_EVENT_INFO>(),
                &mut size,
            )
        };
        if code != 0 {
            return Err(code);
        }
        let base = buffer.as_ptr().cast::<u8>();
        // SAFETY: TDH wrote the event information into `buffer`, and the header is at its start.
        let info = unsafe { &*base.cast::<TRACE_EVENT_INFO>() };
        let count = info.TopLevelPropertyCount as usize;
        let props = addr_of!(info.EventPropertyInfoArray).cast::<EVENT_PROPERTY_INFO>();
        let data: &[u8] = if record.UserData.is_null() {
            &[]
        } else {
            // SAFETY: ETW keeps UserData valid for UserDataLength bytes for the duration of the callback.
            unsafe {
                std::slice::from_raw_parts(
                    record.UserData.cast::<u8>(),
                    usize::from(record.UserDataLength),
                )
            }
        };
        let mut fields = Vec::new();
        let mut offset = 0usize;
        for index in 0..count {
            // SAFETY: `index` is below the property count that TDH wrote, and the array holds that many entries.
            let prop = unsafe { &*props.add(index) };
            // SAFETY: NameOffset points at a NUL-terminated UTF-16 name inside `buffer`.
            let name = unsafe { read_wide(base.add(prop.NameOffset as usize)) };
            let flags = prop.Flags as u32;
            // SAFETY: Anonymous2 is the element count for every property.
            let elements = unsafe { prop.Anonymous2.count };
            if flags & PROPERTY_UNWALKABLE != 0 || elements != 1 {
                fields.push(Field {
                    name,
                    out_type: 0,
                    value: None,
                });
                break;
            }
            // SAFETY: a property that is not a structure keeps its in-type in the nonStructType member.
            let scalar = unsafe { prop.Anonymous1.nonStructType };
            let Some(width) = fixed_width(scalar.InType) else {
                fields.push(Field {
                    name,
                    out_type: scalar.OutType,
                    value: None,
                });
                break;
            };
            let end = offset + width;
            if end > data.len() {
                fields.push(Field {
                    name,
                    out_type: scalar.OutType,
                    value: None,
                });
                break;
            }
            let mut bytes = [0u8; 8];
            bytes[..width].copy_from_slice(&data[offset..end]);
            fields.push(Field {
                name,
                out_type: scalar.OutType,
                value: Some(u64::from_le_bytes(bytes)),
            });
            offset = end;
        }
        Ok(fields)
    }

    #[derive(Default)]
    struct State {
        /// Events of the provider by event ID, all IDs.
        by_id: BTreeMap<u16, u64>,
        /// Bytes received and sent by each process, for the send and receive IDs only.
        received: HashMap<u32, u64>,
        sent: HashMap<u32, u64>,
        /// Events that carry a `PID` field, and how many of them name another process than the header.
        pid_field_events: u64,
        pid_field_differs: u64,
        /// Send and receive events whose TDH walk failed, by TDH error code.
        decode_errors: BTreeMap<u32, u64>,
        /// The first two decoded events of each ID, as text.
        samples: BTreeMap<u16, Vec<String>>,
    }

    struct Shared {
        state: Mutex<State>,
        send_ids: Vec<u16>,
        recv_ids: Vec<u16>,
    }

    impl Shared {
        fn lock(&self) -> MutexGuard<'_, State> {
            self.state.lock().unwrap_or_else(PoisonError::into_inner)
        }
    }

    /// The ETW event callback. It runs on the consumer thread.
    ///
    /// # Safety
    ///
    /// ETW calls it with a valid record or null. UserContext is the `Shared` that `run_session` passed.
    unsafe extern "system" fn on_record(record: *mut EVENT_RECORD) {
        // SAFETY: ETW passes a valid record for the duration of the call, or null.
        let Some(record) = (unsafe { record.as_ref() }) else {
            return;
        };
        // SAFETY: UserContext is the Shared pointer that run_session set. It lives until the consumer is joined.
        let Some(shared) = (unsafe { (record.UserContext as *const Shared).as_ref() }) else {
            return;
        };
        let id = record.EventHeader.EventDescriptor.Id;
        let header_pid = record.EventHeader.ProcessId;
        let is_send = shared.send_ids.contains(&id);
        let is_recv = shared.recv_ids.contains(&id);
        let decoded = (is_send || is_recv).then(|| decode(record));
        let mut state = shared.lock();
        *state.by_id.entry(id).or_insert(0) += 1;
        match decoded {
            None => {}
            Some(Err(code)) => *state.decode_errors.entry(code).or_insert(0) += 1,
            Some(Ok(fields)) => {
                let size = bytes_of(&fields).unwrap_or(0);
                let owner = match field_value(&fields, "PID") {
                    Some(pid) => {
                        state.pid_field_events += 1;
                        if pid as u32 != header_pid {
                            state.pid_field_differs += 1;
                        }
                        pid as u32
                    }
                    None => header_pid,
                };
                let table = if is_send {
                    &mut state.sent
                } else {
                    &mut state.received
                };
                *table.entry(owner).or_insert(0) += size;
                let samples = state.samples.entry(id).or_default();
                if samples.len() < 2 {
                    let text: Vec<String> = fields.iter().map(Field::text).collect();
                    samples.push(format!("header pid {header_pid}: {}", text.join(" ")));
                }
            }
        }
    }

    /// `EVENT_TRACE_PROPERTIES` followed by the session name, in one 8-byte aligned allocation.
    struct Props {
        words: Vec<u64>,
    }

    impl Props {
        /// Properties for the session named `name` (NUL-terminated UTF-16). With `system_logger` they describe
        /// the NT Kernel Logger, which needs the system trace control GUID and the TCP/IP flag.
        fn new(name: &[u16], system_logger: bool) -> Props {
            let header_size = size_of::<EVENT_TRACE_PROPERTIES>();
            let total = header_size + name.len() * 2;
            let mut words = vec![0u64; total.div_ceil(8)];
            let mut header = EVENT_TRACE_PROPERTIES::default();
            header.Wnode.BufferSize = total as u32;
            header.Wnode.Flags = WNODE_FLAG_TRACED_GUID;
            // ClientContext 2 selects the system time clock, as the frame-rate session does.
            header.Wnode.ClientContext = 2;
            header.LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
            if system_logger {
                header.Wnode.Guid = SYSTEM_TRACE_CONTROL;
                header.LogFileMode |= EVENT_TRACE_SYSTEM_LOGGER_MODE;
                header.EnableFlags = EVENT_TRACE_FLAG_NETWORK_TCPIP;
            }
            header.BufferSize = 64;
            header.MinimumBuffers = 4;
            header.MaximumBuffers = 4;
            header.FlushTimer = 1;
            header.LoggerNameOffset = header_size as u32;
            // SAFETY: `words` holds `total` bytes and is 8-byte aligned. The header is written first, then the name
            // is copied right after it, inside the same allocation.
            unsafe {
                let base = words.as_mut_ptr().cast::<u8>();
                std::ptr::write(base.cast::<EVENT_TRACE_PROPERTIES>(), header);
                std::ptr::copy_nonoverlapping(
                    name.as_ptr().cast::<u8>(),
                    base.add(header_size),
                    name.len() * 2,
                );
            }
            Props { words }
        }

        fn as_mut_ptr(&mut self) -> *mut EVENT_TRACE_PROPERTIES {
            self.words.as_mut_ptr().cast()
        }
    }

    /// `text` as a NUL-terminated UTF-16 string.
    fn wide(text: &str) -> Vec<u16> {
        text.encode_utf16().chain(once(0)).collect()
    }

    /// A GUID written in braces, `{8-4-4-4-12}` hex digits.
    fn parse_guid(text: &str) -> Option<GUID> {
        let inner = text.strip_prefix('{')?.strip_suffix('}')?;
        let parts: Vec<&str> = inner.split('-').collect();
        let lengths = [8, 4, 4, 4, 12];
        if parts.len() != 5
            || parts
                .iter()
                .zip(lengths)
                .any(|(part, len)| part.len() != len)
        {
            return None;
        }
        let tail = format!("{}{}", parts[3], parts[4]);
        let mut data4 = [0u8; 8];
        for (index, slot) in data4.iter_mut().enumerate() {
            *slot = u8::from_str_radix(tail.get(index * 2..index * 2 + 2)?, 16).ok()?;
        }
        Some(GUID {
            data1: u32::from_str_radix(parts[0], 16).ok()?,
            data2: u16::from_str_radix(parts[1], 16).ok()?,
            data3: u16::from_str_radix(parts[2], 16).ok()?,
            data4,
        })
    }

    /// A provider by short name (`kernel-network`, `dxgkrnl`) or by GUID, with its display name.
    fn provider_named(text: &str) -> Option<(GUID, String)> {
        match text {
            "kernel-network" => Some((
                KERNEL_NETWORK,
                "Microsoft-Windows-Kernel-Network".to_owned(),
            )),
            "dxgkrnl" => Some((DXGKRNL, "Microsoft-Windows-DxgKrnl".to_owned())),
            _ => parse_guid(text).map(|guid| (guid, text.to_owned())),
        }
    }

    /// The probe settings from the command line. `send_ids` and `recv_ids` are the event IDs whose bytes are
    /// counted; when none is given, the Kernel-Network IDs are used.
    struct Options {
        seconds: u64,
        system_logger: bool,
        provider: GUID,
        provider_text: String,
        keywords: u64,
        level: u8,
        send_ids: Vec<u16>,
        recv_ids: Vec<u16>,
        /// Runs the real `NetProcessSampler` instead of the raw session (`--sampler`).
        sampler: bool,
    }

    /// The bytes of an event: the first field whose name contains `size` or `byte`, without case.
    fn bytes_of(fields: &[Field]) -> Option<u64> {
        fields
            .iter()
            .find(|field| {
                let name = field.name.to_ascii_lowercase();
                name.contains("size") || name.contains("byte")
            })
            .and_then(|field| field.value)
    }

    /// A text for a Win32 error code, with the system message.
    fn describe(code: u32) -> String {
        if code == 0 {
            return "0 (ok)".to_owned();
        }
        format!(
            "{code} ({})",
            std::io::Error::from_raw_os_error(code as i32)
        )
    }

    /// Stops the session that `controller` controls and returns the result of `ControlTraceW`.
    fn stop(controller: CONTROLTRACE_HANDLE, properties: &mut Props) -> u32 {
        // SAFETY: the properties are valid for the call, and the controller came from StartTraceW.
        unsafe {
            ControlTraceW(
                controller,
                null(),
                properties.as_mut_ptr(),
                EVENT_TRACE_CONTROL_STOP,
            )
        }
    }

    /// A session name that does not collide with any other session, from the clock and the process ID.
    fn session_name() -> String {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map(|elapsed| elapsed.as_nanos())
            .unwrap_or_default();
        format!(
            "Vitalis-NET-probe-{:08x}",
            (nanos as u32) ^ std::process::id()
        )
    }

    fn usage(message: &str) -> i32 {
        eprintln!("{message}");
        eprintln!(
            "usage: net_probe [--seconds N] [--provider kernel-network|dxgkrnl|{{GUID}}] \
             [--keywords HEX] [--level N] [--send-id N].. [--recv-id N].. [--system-logger] [--sampler]"
        );
        2
    }

    /// Runs the probe with the command-line `args` and returns the process exit code.
    pub fn run(args: &[String]) -> i32 {
        let mut options = Options {
            seconds: 8,
            system_logger: false,
            provider: KERNEL_NETWORK,
            provider_text: "Microsoft-Windows-Kernel-Network".to_owned(),
            keywords: KEYWORD_IPV4 | KEYWORD_IPV6,
            level: LEVEL_INFORMATIONAL,
            send_ids: Vec::new(),
            recv_ids: Vec::new(),
            sampler: false,
        };
        let mut words = args.iter();
        while let Some(word) = words.next() {
            match word.as_str() {
                "--seconds" => match words.next().and_then(|value| value.parse::<u64>().ok()) {
                    Some(value) if (1..=600).contains(&value) => options.seconds = value,
                    _ => return usage("--seconds needs a whole number from 1 to 600"),
                },
                "--provider" => match words.next().and_then(|value| provider_named(value)) {
                    Some((guid, text)) => {
                        options.provider = guid;
                        options.provider_text = text;
                    }
                    None => {
                        return usage(
                            "--provider needs kernel-network, dxgkrnl or a GUID in braces",
                        )
                    }
                },
                "--keywords" => match words
                    .next()
                    .and_then(|value| u64::from_str_radix(value.trim_start_matches("0x"), 16).ok())
                {
                    Some(value) => options.keywords = value,
                    None => return usage("--keywords needs a hexadecimal value"),
                },
                "--level" => match words.next().and_then(|value| value.parse::<u8>().ok()) {
                    Some(value) => options.level = value,
                    None => return usage("--level needs a number from 0 to 255"),
                },
                "--send-id" => match words.next().and_then(|value| value.parse::<u16>().ok()) {
                    Some(id) => options.send_ids.push(id),
                    None => return usage("--send-id needs an event ID"),
                },
                "--recv-id" => match words.next().and_then(|value| value.parse::<u16>().ok()) {
                    Some(id) => options.recv_ids.push(id),
                    None => return usage("--recv-id needs an event ID"),
                },
                "--system-logger" => options.system_logger = true,
                "--sampler" => options.sampler = true,
                other => return usage(&format!("unknown argument {other}")),
            }
        }
        if options.send_ids.is_empty() {
            options.send_ids = SEND_IDS.to_vec();
        }
        if options.recv_ids.is_empty() {
            options.recv_ids = RECV_IDS.to_vec();
        }
        if options.sampler {
            return sampler_check(options.seconds);
        }

        let name = session_name();
        println!("session name: {name}");
        println!(
            "provider: {}, keywords 0x{:X}, level {}",
            options.provider_text, options.keywords, options.level
        );
        let code = run_session(&wide(&name), &options);
        if options.system_logger {
            system_logger_check();
        }
        code
    }

    /// The user-mode session: start, enable the provider, consume for `seconds`, stop.
    fn run_session(name: &[u16], options: &Options) -> i32 {
        let mut properties = Props::new(name, false);
        let mut controller = CONTROLTRACE_HANDLE::default();
        // SAFETY: `controller` receives the handle, and the name and the properties are valid for the call.
        let code = unsafe { StartTraceW(&mut controller, name.as_ptr(), properties.as_mut_ptr()) };
        println!("StartTraceW: {}", describe(code));
        if code != 0 {
            return 1;
        }

        // SAFETY: the provider GUID lives in `options`, and a null parameter pointer means no extra parameters.
        let code = unsafe {
            EnableTraceEx2(
                controller,
                &options.provider,
                EVENT_CONTROL_CODE_ENABLE_PROVIDER,
                options.level,
                options.keywords,
                0,
                0,
                null(),
            )
        };
        println!("EnableTraceEx2: {}", describe(code));
        if code != 0 {
            stop(controller, &mut properties);
            return 1;
        }

        let shared = Arc::new(Shared {
            state: Mutex::new(State::default()),
            send_ids: options.send_ids.clone(),
            recv_ids: options.recv_ids.clone(),
        });
        let mut logfile = EVENT_TRACE_LOGFILEW {
            LoggerName: name.as_ptr().cast_mut(),
            Anonymous1: EVENT_TRACE_LOGFILEW_0 {
                ProcessTraceMode: PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD,
            },
            Anonymous2: EVENT_TRACE_LOGFILEW_1 {
                EventRecordCallback: Some(on_record),
            },
            Context: Arc::as_ptr(&shared) as *mut c_void,
            ..Default::default()
        };
        // SAFETY: `logfile` is initialized above. The name is alive during the call, and the context is alive
        // until the consumer thread is joined below.
        let trace = unsafe { OpenTraceW(&mut logfile) };
        if trace.Value == u64::MAX {
            let error = std::io::Error::last_os_error().raw_os_error().unwrap_or(0) as u32;
            println!("OpenTraceW: failed, {}", describe(error));
            stop(controller, &mut properties);
            return 1;
        }
        println!("OpenTraceW: ok");

        let consumer = std::thread::spawn(move || {
            let handles: [PROCESSTRACE_HANDLE; 1] = [trace];
            // SAFETY: `handles` holds one open trace handle. ProcessTrace returns after the session stops.
            unsafe { ProcessTrace(handles.as_ptr(), 1, null(), null()) }
        });
        let started = Instant::now();
        std::thread::sleep(Duration::from_secs(options.seconds));
        let elapsed = started.elapsed();

        let stop_code = stop(controller, &mut properties);
        println!("ControlTraceW(stop): {}", describe(stop_code));
        let process_code = consumer.join().unwrap_or(u32::MAX);
        // SAFETY: `trace` came from OpenTraceW, and the consumer thread has returned.
        unsafe { CloseTrace(trace) };
        println!("ProcessTrace returned: {}", describe(process_code));

        report(&shared.lock(), elapsed);
        0
    }

    /// Prints the results of a run: events by ID, the layouts, and the processes with the most bytes per second.
    fn report(state: &State, elapsed: Duration) {
        let seconds = elapsed.as_secs_f64().max(0.001);
        println!("consumed for {seconds:.2} s");
        println!("events by id:");
        for (id, count) in &state.by_id {
            println!("  id {id:>3}: {count}");
        }
        println!(
            "send and receive events with a TDH decode error, by code: {:?}",
            state.decode_errors
        );
        println!(
            "events with a PID field: {} (the PID field differs from the header process ID in {})",
            state.pid_field_events, state.pid_field_differs
        );
        println!("first decoded events per id:");
        for (id, lines) in &state.samples {
            for line in lines {
                println!("  id {id}: {line}");
            }
        }

        let mut owners: BTreeMap<u32, (u64, u64)> = BTreeMap::new();
        for (&pid, &bytes) in &state.received {
            owners.entry(pid).or_insert((0, 0)).0 += bytes;
        }
        for (&pid, &bytes) in &state.sent {
            owners.entry(pid).or_insert((0, 0)).1 += bytes;
        }
        let mut rows: Vec<(u32, u64, u64)> = owners
            .into_iter()
            .map(|(pid, (down, up))| (pid, down, up))
            .collect();
        rows.sort_by(|a, b| (b.1 + b.2).cmp(&(a.1 + a.2)).then(a.0.cmp(&b.0)));
        println!("top processes by bytes per second (down = received, up = sent):");
        if rows.is_empty() {
            println!("  none");
        }
        for (pid, down, up) in rows.iter().take(8) {
            println!(
                "  pid {pid:>6}: down {:>14.0} B/s  up {:>14.0} B/s  (total bytes {})",
                *down as f64 / seconds,
                *up as f64 / seconds,
                down + up
            );
        }
    }

    /// The self-check of the per-process network list (ADR 0009). It runs the real `NetProcessSampler` for `seconds`
    /// and prints the list every second, then the event counts by ID, the loopback and unreadable counts, and the
    /// decoded fields of the first counted event of each ID. The sampler uses this probe's session name, so a Vitalis
    /// session that is running is never stopped. Without elevation it prints the `NeedsElevation` reason.
    fn sampler_check(seconds: u64) -> i32 {
        let name = session_name();
        println!("NetProcessSampler self-check: session {name}, {seconds} s");
        let mut sampler = NetProcessSampler::with_session_name(&name);
        let started = Instant::now();
        for tick in 0..=seconds {
            if tick > 0 {
                std::thread::sleep(Duration::from_secs(1));
            }
            let now_ms = started.elapsed().as_millis() as u64;
            match sampler.sample(now_ms) {
                Ok(rows) if rows.is_empty() => {
                    println!("t={now_ms:>6} ms: empty list (a gap, or no process with traffic)");
                }
                Ok(rows) => {
                    println!("t={now_ms:>6} ms:");
                    for row in rows.iter().take(8) {
                        println!(
                            "  pid {:>6}  {:<24} down {:>12.0} B/s  up {:>12.0} B/s",
                            row.pid, row.name, row.down_bytes_per_s, row.up_bytes_per_s
                        );
                    }
                }
                Err(reason) => println!(
                    "t={now_ms:>6} ms: unavailable, reason {} ({reason:?})",
                    reason.code()
                ),
            }
        }
        let diagnostics = sampler.diagnostics();
        sampler.release();
        println!("elevated: {}", diagnostics.elevated);
        match diagnostics.last_failure {
            Some((step, code)) => println!("last failed start: {step}, {}", describe(code)),
            None => println!("last failed start: none"),
        }
        println!("events by id (every ID of the provider):");
        for (id, count) in &diagnostics.events_by_id {
            println!("  id {id:>3}: {count}");
        }
        println!(
            "events with an ID of 128 or more: {}",
            diagnostics.other_events
        );
        println!(
            "send and receive events: loopback {}, unreadable {}",
            diagnostics.loopback_events, diagnostics.unreadable_events
        );
        println!("decoded fields, first counted event of each ID:");
        for line in &diagnostics.decoded {
            println!("  {line}");
        }
        println!("session stopped after release: {}", !sampler.is_running());
        0
    }

    /// The NT Kernel Logger route. It is checked with its own name and only its start result is reported.
    fn system_logger_check() {
        let name = wide("NT Kernel Logger");
        let mut properties = Props::new(&name, true);
        let mut controller = CONTROLTRACE_HANDLE::default();
        // SAFETY: as in run_session, with the system logger properties.
        let code = unsafe { StartTraceW(&mut controller, name.as_ptr(), properties.as_mut_ptr()) };
        println!(
            "NT Kernel Logger (SYSTEM_LOGGER_MODE, FLAG_NETWORK_TCPIP) StartTraceW: {}",
            describe(code)
        );
        if code == 0 {
            // The probe started this session, so it stops it at once. A session that existed before is never touched.
            let stop_code = stop(controller, &mut properties);
            println!("NT Kernel Logger stop: {}", describe(stop_code));
        }
    }
}
