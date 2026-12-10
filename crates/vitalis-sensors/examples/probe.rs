//! Spike probe for the platform sources: the Windows sources of architecture Decision 13 (Phase W1, task
//! T054) and the macOS sources (Phase M1, task T126).
//!
//! Run `cargo run -p vitalis-sensors --example probe` on Windows or macOS. On Windows every source is read
//! once, and the counter-based sources are read again about one second later so that rates and deltas can
//! be shown. On macOS each source set is read once, and read again one second later. A failure prints the
//! Win32, NTSTATUS, PDH or macOS reason and the probe carries on, so nothing panics. The probe needs no
//! administrator rights, installs nothing and changes no system setting.
//!
//! The Windows part is compiled only on Windows and the macOS part only on macOS. On other systems `main`
//! prints a short notice.

#[cfg(windows)]
fn main() {
    imp::run();
}

#[cfg(target_os = "macos")]
fn main() {
    mac::run();
}

#[cfg(not(any(windows, target_os = "macos")))]
fn main() {
    println!("The source probe runs only on Windows and macOS.");
}

#[cfg(windows)]
mod imp {
    use std::collections::HashMap;
    use std::mem::{offset_of, size_of};
    use std::ptr::{addr_of_mut, null, null_mut};
    use std::thread::sleep;
    use std::time::{Duration, Instant};

    use windows_sys::core::PWSTR;
    use windows_sys::Wdk::Graphics::Direct3D::{
        D3DKMTCloseAdapter, D3DKMTEnumAdapters2, D3DKMTQueryAdapterInfo, D3DKMTQueryStatistics,
        D3DKMT_ADAPTERINFO, D3DKMT_ADAPTERREGISTRYINFO, D3DKMT_CLOSEADAPTER, D3DKMT_ENUMADAPTERS2,
        D3DKMT_QUERYADAPTERINFO, D3DKMT_QUERYSTATISTICS, D3DKMT_QUERYSTATISTICS_ADAPTER,
        D3DKMT_QUERYSTATISTICS_NODE, D3DKMT_QUERYSTATISTICS_PROCESS_NODE,
        D3DKMT_QUERYSTATISTICS_PROCESS_SEGMENT, D3DKMT_QUERYSTATISTICS_SEGMENT,
        D3DKMT_SEGMENTSIZEINFO, KMTQAITYPE_ADAPTERPERFDATA, KMTQAITYPE_ADAPTERPERFDATA_CAPS,
        KMTQAITYPE_ADAPTERREGISTRYINFO, KMTQAITYPE_ADAPTERTYPE, KMTQAITYPE_GETSEGMENTSIZE,
        KMTQUERYADAPTERINFOTYPE,
    };
    use windows_sys::Wdk::System::SystemInformation::{
        NtQuerySystemInformation, SystemProcessInformation, SystemProcessorPerformanceInformation,
    };
    use windows_sys::Win32::Foundation::{
        CloseHandle, GetLastError, LocalFree, ERROR_FILE_NOT_FOUND, ERROR_INSUFFICIENT_BUFFER,
        ERROR_MORE_DATA, FILETIME, GENERIC_READ, HANDLE, INVALID_HANDLE_VALUE, LUID,
        STATUS_INFO_LENGTH_MISMATCH,
    };
    use windows_sys::Win32::NetworkManagement::IpHelper::{
        FreeMibTable, GetBestRoute2, GetIfTable2, IcmpCloseHandle, IcmpCreateFile, IcmpSendEcho2,
        ICMP_ECHO_REPLY, IF_TYPE_ETHERNET_CSMACD, IF_TYPE_IEEE80211, IF_TYPE_SOFTWARE_LOOPBACK,
        IP_REQ_TIMED_OUT, MIB_IF_ROW2, MIB_IF_TABLE2, MIB_IPFORWARD_ROW2,
    };
    use windows_sys::Win32::NetworkManagement::Ndis::IfOperStatusUp;
    use windows_sys::Win32::Networking::WinSock::{AF_INET, SOCKADDR_INET};
    use windows_sys::Win32::Security::Authorization::ConvertStringSidToSidW;
    use windows_sys::Win32::Security::{
        CheckTokenMembership, GetTokenInformation, TokenElevation, TOKEN_ELEVATION, TOKEN_QUERY,
    };
    use windows_sys::Win32::Storage::FileSystem::{
        CreateFileW, FindFirstVolumeW, FindNextVolumeW, FindVolumeClose, GetDiskFreeSpaceExW,
        GetVolumeInformationW, GetVolumePathNamesForVolumeNameW, FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ, FILE_SHARE_WRITE, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, OPEN_EXISTING,
    };
    use windows_sys::Win32::System::Ioctl::{
        DISK_EXTENT, DISK_PERFORMANCE, IOCTL_DISK_PERFORMANCE, VOLUME_DISK_EXTENTS,
    };
    use windows_sys::Win32::System::Performance::{
        PdhAddEnglishCounterW, PdhCloseQuery, PdhCollectQueryData, PdhGetFormattedCounterArrayW,
        PdhOpenQueryW, PDH_CSTATUS_NEW_DATA, PDH_CSTATUS_VALID_DATA, PDH_FMT_COUNTERVALUE_ITEM_W,
        PDH_FMT_DOUBLE, PDH_HCOUNTER, PDH_HQUERY, PDH_MORE_DATA,
    };
    use windows_sys::Win32::System::Power::{
        CallNtPowerInformation, ProcessorInformation, PROCESSOR_POWER_INFORMATION,
    };
    use windows_sys::Win32::System::ProcessStatus::{GetPerformanceInfo, PERFORMANCE_INFORMATION};
    use windows_sys::Win32::System::SystemInformation::{
        CpuSetInformation, GetSystemCpuSetInformation, GlobalMemoryStatusEx, MEMORYSTATUSEX,
        SYSTEM_CPU_SET_INFORMATION,
    };
    use windows_sys::Win32::System::Threading::{
        GetCurrentProcess, GetSystemTimes, OpenProcess, OpenProcessToken,
        PROCESS_QUERY_INFORMATION, PROCESS_QUERY_LIMITED_INFORMATION, PROCESS_VM_READ,
    };
    use windows_sys::Win32::System::WindowsProgramming::SYSTEM_PROCESS_INFORMATION;
    use windows_sys::Win32::System::IO::DeviceIoControl;

    /// The PDH counters the probe reads. The paths are English; PDH maps them to the local names.
    const PDH_PATHS: [&str; 4] = [
        r"\Thermal Zone Information(*)\Temperature",
        r"\Processor Information(_Total)\% Processor Performance",
        r"\PhysicalDisk(*)\Disk Read Bytes/sec",
        r"\PhysicalDisk(*)\Disk Write Bytes/sec",
    ];

    /// Access rights tried in order when a device is opened: no access, then attributes, then read.
    const ACCESS_LEVELS: [(u32, &str); 3] = [
        (0, "access 0"),
        (FILE_READ_ATTRIBUTES, "FILE_READ_ATTRIBUTES"),
        (GENERIC_READ, "GENERIC_READ"),
    ];

    /// Cumulative processor times of one logical processor, in 100 ns units. The layout matches
    /// SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION (five 8-byte times and a 4-byte count, 48 bytes).
    /// The kernel time includes the idle time.
    #[derive(Clone, Copy, Default)]
    #[repr(C)]
    struct ProcPerf {
        idle: i64,
        kernel: i64,
        user: i64,
        _dpc: i64,
        _interrupt: i64,
        _interrupt_count: u32,
    }

    /// D3DKMT_ADAPTER_PERFDATA from the Windows SDK header d3dkmthk.h (10.0.26100.0). windows-sys 0.61
    /// does not generate this type, so the layout is declared here; the assertions below pin its size
    /// and the offset of the temperature member.
    #[derive(Clone, Copy, Default)]
    #[repr(C)]
    struct AdapterPerfData {
        physical_adapter_index: u32,
        memory_frequency_hz: u64,
        max_memory_frequency_hz: u64,
        max_memory_frequency_oc_hz: u64,
        memory_bandwidth_bytes: u64,
        pcie_bandwidth_bytes: u64,
        fan_rpm: u32,
        /// Power draw in tenths of a percent. The header gives no watts.
        power_tenths_percent: u32,
        /// Temperature in tenths of a degree Celsius.
        temperature_deci_c: u32,
        power_state_override: u8,
    }

    /// D3DKMT_ADAPTER_PERFDATACAPS from the same header: the limits of the adapter.
    #[derive(Clone, Copy, Default)]
    #[repr(C)]
    struct AdapterPerfDataCaps {
        physical_adapter_index: u32,
        max_memory_bandwidth_bytes: u64,
        max_pcie_bandwidth_bytes: u64,
        max_fan_rpm: u32,
        temperature_max_deci_c: u32,
        temperature_warning_deci_c: u32,
    }

    const _: () = assert!(size_of::<ProcPerf>() == 48);
    const _: () = assert!(size_of::<AdapterPerfData>() == 64);
    const _: () = assert!(offset_of!(AdapterPerfData, temperature_deci_c) == 56);
    const _: () = assert!(size_of::<AdapterPerfDataCaps>() == 40);
    // Offsets into SYSTEM_PROCESS_INFORMATION that windows-sys hides inside `Reserved1` and
    // `Reserved7`. The asserts fail the build if the bindings ever move these fields.
    const _: () = assert!(offset_of!(SYSTEM_PROCESS_INFORMATION, ImageName) == 56);
    const _: () = assert!(offset_of!(SYSTEM_PROCESS_INFORMATION, Reserved7) == 208);
    /// UserTime and KernelTime follow the 8-byte WorkingSetPrivateSize and the three 4-byte and 8-byte
    /// counters that precede them inside `Reserved1`.
    const OFF_USER_TIME: usize = offset_of!(SYSTEM_PROCESS_INFORMATION, Reserved1) + 32;
    const OFF_KERNEL_TIME: usize = offset_of!(SYSTEM_PROCESS_INFORMATION, Reserved1) + 40;
    /// ReadTransferCount and WriteTransferCount are the 4th and 5th of the six 8-byte counters in
    /// `Reserved7`.
    const OFF_READ_TRANSFER: usize = offset_of!(SYSTEM_PROCESS_INFORMATION, Reserved7) + 24;
    const OFF_WRITE_TRANSFER: usize = offset_of!(SYSTEM_PROCESS_INFORMATION, Reserved7) + 32;

    // ---------------------------------------------------------------------------------------------
    // Helpers
    // ---------------------------------------------------------------------------------------------

    /// Plain-old-data values start as zero. Every type passed here is a `repr(C)` struct of integers,
    /// pointers and arrays, for which the all-zero bit pattern is a valid value.
    fn zeroed<T>() -> T {
        // SAFETY: the callers pass only plain-old-data types, as the comment above states.
        unsafe { std::mem::zeroed() }
    }

    fn zeroed_vec<T>(len: usize) -> Vec<T> {
        (0..len).map(|_| zeroed()).collect()
    }

    /// Owns a kernel handle and closes it on drop.
    struct OwnedHandle(HANDLE);

    impl Drop for OwnedHandle {
        fn drop(&mut self) {
            if !self.0.is_null() && self.0 != INVALID_HANDLE_VALUE {
                // SAFETY: the handle was returned by a successful open call and is closed only here.
                unsafe { CloseHandle(self.0) };
            }
        }
    }

    /// Formats the calling thread's last Win32 error with its decimal and hexadecimal code.
    fn last_error(what: &str) -> String {
        // SAFETY: GetLastError only reads the calling thread's error value.
        let code = unsafe { GetLastError() };
        format!("{what} failed, Win32 error {code} (0x{code:08X})")
    }

    fn last_code() -> u32 {
        // SAFETY: GetLastError only reads the calling thread's error value.
        unsafe { GetLastError() }
    }

    fn nt_error(what: &str, status: i32) -> String {
        let code = status as u32;
        format!("{what} failed, NTSTATUS 0x{code:08X}")
    }

    fn wide(text: &str) -> Vec<u16> {
        text.encode_utf16().chain(std::iter::once(0)).collect()
    }

    /// Text up to the first zero in a fixed-size UTF-16 buffer.
    fn from_wide(buffer: &[u16]) -> String {
        let end = buffer
            .iter()
            .position(|&unit| unit == 0)
            .unwrap_or(buffer.len());
        String::from_utf16_lossy(&buffer[..end])
    }

    /// Text from a zero-terminated UTF-16 string that an API returned through a pointer.
    fn wide_ptr(pointer: *const u16) -> String {
        if pointer.is_null() {
            return String::new();
        }
        let mut length = 0usize;
        // SAFETY: the API returns a zero-terminated string, so the loop stops at its terminator.
        unsafe {
            while *pointer.add(length) != 0 {
                length += 1;
            }
            String::from_utf16_lossy(std::slice::from_raw_parts(pointer, length))
        }
    }

    /// Text of a UNICODE_STRING with a byte length, as the process list returns it.
    fn unicode_text(buffer: PWSTR, bytes: u16) -> String {
        let units = usize::from(bytes) / 2;
        if buffer.is_null() || units == 0 {
            return String::new();
        }
        // SAFETY: the process list keeps the string inside its buffer, and `units` is its length.
        let slice = unsafe { std::slice::from_raw_parts(buffer.cast_const(), units) };
        String::from_utf16_lossy(slice)
    }

    /// Reads an 8-byte integer `offset` bytes after `record`, without alignment requirements.
    fn read_i64_at(record: *const u8, offset: usize) -> i64 {
        // SAFETY: the caller passes a record that holds `offset` + 8 bytes inside its buffer.
        unsafe { record.add(offset).cast::<i64>().read_unaligned() }
    }

    /// Busy share of a processor between two readings, in percent. `kernel` includes `idle`.
    fn busy_percent(old: (u64, u64, u64), new: (u64, u64, u64)) -> f64 {
        let idle = new.0.saturating_sub(old.0);
        let kernel = new.1.saturating_sub(old.1);
        let user = new.2.saturating_sub(old.2);
        let total = kernel.saturating_add(user);
        if total == 0 {
            return 0.0;
        }
        total.saturating_sub(idle) as f64 * 100.0 / total as f64
    }

    fn mebibytes(bytes: u64) -> f64 {
        bytes as f64 / 1_048_576.0
    }

    fn gibibytes(bytes: u64) -> f64 {
        bytes as f64 / 1_073_741_824.0
    }

    /// Dotted quad from an IPv4 address held in network byte order in memory.
    fn dotted(address: u32) -> String {
        let bytes = address.to_ne_bytes();
        format!("{}.{}.{}.{}", bytes[0], bytes[1], bytes[2], bytes[3])
    }

    /// Duration of the window in FILETIME-like 100 ns units, at least one.
    fn hundred_ns(window: Duration) -> f64 {
        (window.as_nanos() / 100).max(1) as f64
    }

    // ---------------------------------------------------------------------------------------------
    // (a) CPU: GetSystemTimes, per-core times and efficiency classes
    // ---------------------------------------------------------------------------------------------

    fn read_system_times() -> Result<(u64, u64, u64), String> {
        let zero = FILETIME {
            dwLowDateTime: 0,
            dwHighDateTime: 0,
        };
        let (mut idle, mut kernel, mut user) = (zero, zero, zero);
        // SAFETY: the three out-parameters are valid FILETIME values that the call overwrites.
        let ok = unsafe { GetSystemTimes(&mut idle, &mut kernel, &mut user) };
        if ok == 0 {
            return Err(last_error("GetSystemTimes"));
        }
        let ticks =
            |ft: FILETIME| (u64::from(ft.dwHighDateTime) << 32) | u64::from(ft.dwLowDateTime);
        Ok((ticks(idle), ticks(kernel), ticks(user)))
    }

    fn read_processor_times() -> Result<Vec<ProcPerf>, String> {
        let entry = size_of::<ProcPerf>();
        let mut capacity = 64usize;
        for _ in 0..3 {
            let mut buffer: Vec<ProcPerf> = zeroed_vec(capacity);
            let mut returned = 0u32;
            let length = (capacity * entry) as u32;
            // SAFETY: the buffer holds `capacity` entries of `entry` bytes, and the call writes at most `length`.
            let status = unsafe {
                NtQuerySystemInformation(
                    SystemProcessorPerformanceInformation,
                    buffer.as_mut_ptr().cast(),
                    length,
                    &mut returned,
                )
            };
            if status == STATUS_INFO_LENGTH_MISMATCH {
                capacity *= 2;
                continue;
            }
            if status < 0 {
                return Err(nt_error(
                    "NtQuerySystemInformation(SystemProcessorPerformanceInformation)",
                    status,
                ));
            }
            buffer.truncate(returned as usize / entry);
            if buffer.is_empty() {
                return Err("NtQuerySystemInformation returned no processor entries".to_string());
            }
            return Ok(buffer);
        }
        Err(
            "NtQuerySystemInformation(SystemProcessorPerformanceInformation): buffer kept growing"
                .to_string(),
        )
    }

    /// Efficiency class of each logical processor from GetSystemCpuSetInformation, as (index, class).
    fn read_efficiency_classes() -> Result<Vec<(u8, u8)>, String> {
        let mut needed = 0u32;
        // SAFETY: a null buffer with length zero asks for the size, which the call reports in `needed`.
        let probe =
            unsafe { GetSystemCpuSetInformation(null_mut(), 0, &mut needed, null_mut(), 0) };
        if probe != 0 || last_code() != ERROR_INSUFFICIENT_BUFFER {
            return Err(last_error("GetSystemCpuSetInformation (size query)"));
        }
        let mut buffer: Vec<u64> = vec![0; (needed as usize).div_ceil(8)];
        let mut written = 0u32;
        // SAFETY: the buffer is `needed` bytes long and 8-byte aligned.
        let ok = unsafe {
            GetSystemCpuSetInformation(
                buffer.as_mut_ptr().cast(),
                needed,
                &mut written,
                null_mut(),
                0,
            )
        };
        if ok == 0 {
            return Err(last_error("GetSystemCpuSetInformation"));
        }
        let base = buffer.as_ptr().cast::<u8>();
        let total = (written as usize).min(buffer.len() * 8);
        let mut classes = Vec::new();
        let mut offset = 0usize;
        while offset + size_of::<SYSTEM_CPU_SET_INFORMATION>() <= total {
            // SAFETY: the record starts inside the buffer and its fixed header fits before `total`.
            let record = unsafe {
                base.add(offset)
                    .cast::<SYSTEM_CPU_SET_INFORMATION>()
                    .read_unaligned()
            };
            if record.Size == 0 {
                break;
            }
            if record.Type == CpuSetInformation {
                // SAFETY: the record type says the CpuSet member is the one that is set.
                let set = unsafe { record.Anonymous.CpuSet };
                classes.push((set.LogicalProcessorIndex, set.EfficiencyClass));
            }
            offset += record.Size as usize;
        }
        classes.sort_unstable();
        classes.dedup_by_key(|entry| entry.0);
        Ok(classes)
    }

    // ---------------------------------------------------------------------------------------------
    // (b) Memory: GlobalMemoryStatusEx and GetPerformanceInfo
    // ---------------------------------------------------------------------------------------------

    fn report_memory() {
        println!("(b) Memory");
        let mut status: MEMORYSTATUSEX = zeroed();
        status.dwLength = size_of::<MEMORYSTATUSEX>() as u32;
        // SAFETY: dwLength is set to the size of the structure, as the call requires.
        if unsafe { GlobalMemoryStatusEx(&mut status) } == 0 {
            println!(
                "  GlobalMemoryStatusEx: FAILED, {}",
                last_error("GlobalMemoryStatusEx")
            );
        } else {
            println!(
                "  GlobalMemoryStatusEx: OK, load {}%, physical {:.2} GiB total, {:.2} GiB available",
                status.dwMemoryLoad,
                gibibytes(status.ullTotalPhys),
                gibibytes(status.ullAvailPhys)
            );
            println!(
                "  GlobalMemoryStatusEx: commit limit {:.2} GiB, available commit {:.2} GiB (ullTotalPageFile is the commit limit)",
                gibibytes(status.ullTotalPageFile),
                gibibytes(status.ullAvailPageFile)
            );
        }

        let cb = size_of::<PERFORMANCE_INFORMATION>() as u32;
        let mut perf: PERFORMANCE_INFORMATION = zeroed();
        perf.cb = cb;
        // SAFETY: cb is the size of the structure, as the call requires.
        if unsafe { GetPerformanceInfo(&mut perf, cb) } == 0 {
            println!(
                "  GetPerformanceInfo: FAILED, {}",
                last_error("GetPerformanceInfo")
            );
            return;
        }
        let page = perf.PageSize as u64;
        println!(
            "  GetPerformanceInfo: OK, cached (SystemCache) {:.2} GiB, commit {:.2} GiB of limit {:.2} GiB, page size {} bytes",
            gibibytes(perf.SystemCache as u64 * page),
            gibibytes(perf.CommitTotal as u64 * page),
            gibibytes(perf.CommitLimit as u64 * page),
            page
        );
        println!(
            "  GetPerformanceInfo: physical total {:.2} GiB, available {:.2} GiB, processes {}, threads {}",
            gibibytes(perf.PhysicalTotal as u64 * page),
            gibibytes(perf.PhysicalAvailable as u64 * page),
            perf.ProcessCount,
            perf.ThreadCount
        );
    }

    // ---------------------------------------------------------------------------------------------
    // (c) Volumes, disk space, volume-to-disk extents and physical disk counters
    // ---------------------------------------------------------------------------------------------

    struct Volume {
        guid: String,
        mounts: Result<Vec<String>, String>,
        label: Result<String, String>,
        space: Result<(u64, u64), String>,
        disks: Result<Vec<u32>, String>,
        access: String,
    }

    /// Opens a device with the first access level that succeeds, and returns the level's name.
    /// On failure returns the Win32 error of each access level that was tried, in order.
    fn open_device(path: &str) -> Result<(OwnedHandle, &'static str), Vec<u32>> {
        let mut failures = Vec::new();
        for (access, label) in ACCESS_LEVELS {
            let wide_path = wide(path);
            // SAFETY: the path is a valid zero-terminated wide string; the other arguments are plain values.
            let handle = unsafe {
                CreateFileW(
                    wide_path.as_ptr(),
                    access,
                    FILE_SHARE_READ | FILE_SHARE_WRITE,
                    null(),
                    OPEN_EXISTING,
                    0,
                    null_mut(),
                )
            };
            if handle != INVALID_HANDLE_VALUE {
                return Ok((OwnedHandle(handle), label));
            }
            failures.push(last_code());
        }
        Err(failures)
    }

    /// Volume GUID paths, each with its trailing backslash, from FindFirstVolumeW and FindNextVolumeW.
    fn enumerate_volume_guids() -> Result<Vec<String>, String> {
        let mut name = [0u16; 128];
        // SAFETY: the buffer length is passed in characters, as the call requires.
        let handle = unsafe { FindFirstVolumeW(name.as_mut_ptr(), name.len() as u32) };
        if handle == INVALID_HANDLE_VALUE {
            return Err(last_error("FindFirstVolumeW"));
        }
        let mut guids = vec![from_wide(&name)];
        loop {
            let mut next = [0u16; 128];
            // SAFETY: the handle is from FindFirstVolumeW and the buffer length is in characters.
            if unsafe { FindNextVolumeW(handle, next.as_mut_ptr(), next.len() as u32) } == 0 {
                let code = last_code();
                // ERROR_NO_MORE_FILES (18) is the normal end of the enumeration.
                if code != 18 {
                    println!("  FindNextVolumeW: stopped with Win32 error {code}");
                }
                break;
            }
            guids.push(from_wide(&next));
        }
        // SAFETY: the handle is the one FindFirstVolumeW returned and is closed exactly once.
        unsafe { FindVolumeClose(handle) };
        Ok(guids)
    }

    fn volume_mounts(guid: &str) -> Result<Vec<String>, String> {
        let root = wide(guid);
        let mut buffer: Vec<u16> = vec![0; 512];
        let mut returned = 0u32;
        // SAFETY: the buffer length is passed in characters; the call writes at most that many.
        let mut ok = unsafe {
            GetVolumePathNamesForVolumeNameW(
                root.as_ptr(),
                buffer.as_mut_ptr(),
                buffer.len() as u32,
                &mut returned,
            )
        };
        // SAFETY: GetLastError only reads the calling thread's error value.
        if ok == 0 && unsafe { GetLastError() } == ERROR_MORE_DATA {
            buffer = vec![0; returned as usize];
            // SAFETY: the buffer has the length the previous call asked for.
            ok = unsafe {
                GetVolumePathNamesForVolumeNameW(
                    root.as_ptr(),
                    buffer.as_mut_ptr(),
                    buffer.len() as u32,
                    &mut returned,
                )
            };
        }
        if ok == 0 {
            return Err(last_error("GetVolumePathNamesForVolumeNameW"));
        }
        Ok(buffer
            .split(|&unit| unit == 0)
            .filter(|part| !part.is_empty())
            .map(String::from_utf16_lossy)
            .collect())
    }

    fn volume_label(guid: &str) -> Result<String, String> {
        let root = wide(guid);
        let mut label = [0u16; 261];
        // SAFETY: the label buffer length is passed in characters; the unused out-parameters are null.
        let ok = unsafe {
            GetVolumeInformationW(
                root.as_ptr(),
                label.as_mut_ptr(),
                label.len() as u32,
                null_mut(),
                null_mut(),
                null_mut(),
                null_mut(),
                0,
            )
        };
        if ok == 0 {
            return Err(last_error("GetVolumeInformationW"));
        }
        Ok(from_wide(&label))
    }

    fn volume_space(path: &str) -> Result<(u64, u64), String> {
        let wide_path = wide(path);
        let (mut to_caller, mut total, mut free) = (0u64, 0u64, 0u64);
        // SAFETY: the three out-parameters are valid u64 locations.
        let ok = unsafe {
            GetDiskFreeSpaceExW(wide_path.as_ptr(), &mut to_caller, &mut total, &mut free)
        };
        if ok == 0 {
            return Err(last_error("GetDiskFreeSpaceExW"));
        }
        Ok((total, to_caller))
    }

    /// Physical disk numbers of a volume, from IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS.
    fn volume_disks(handle: &OwnedHandle) -> Result<Vec<u32>, String> {
        let mut buffer: Vec<u64> = vec![0; 64];
        let mut returned = 0u32;
        let length = (buffer.len() * 8) as u32;
        // SAFETY: the output buffer is `length` bytes long and 8-byte aligned.
        let ok = unsafe {
            DeviceIoControl(
                handle.0,
                IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,
                null(),
                0,
                buffer.as_mut_ptr().cast(),
                length,
                &mut returned,
                null_mut(),
            )
        };
        if ok == 0 {
            return Err(last_error("IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS"));
        }
        let base = buffer.as_ptr().cast::<u8>();
        let first_extent = offset_of!(VOLUME_DISK_EXTENTS, Extents);
        let extent_size = size_of::<DISK_EXTENT>();
        let available = returned as usize;
        // SAFETY: the header holds the count in its first four bytes, and the buffer was filled.
        let count = unsafe { base.cast::<u32>().read_unaligned() } as usize;
        if first_extent + count * extent_size > available.min(buffer.len() * 8) {
            return Err(format!(
                "IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS: {count} extents do not fit the reply"
            ));
        }
        let mut disks = Vec::new();
        for index in 0..count {
            // SAFETY: the bounds check above keeps each extent inside the filled buffer.
            let extent = unsafe {
                base.add(first_extent + index * extent_size)
                    .cast::<DISK_EXTENT>()
                    .read_unaligned()
            };
            disks.push(extent.DiskNumber);
        }
        Ok(disks)
    }

    fn enumerate_volumes() -> Result<Vec<Volume>, String> {
        let guids = enumerate_volume_guids()?;
        let system_drive = std::env::var("SystemDrive").unwrap_or_else(|_| "C:".to_string());
        let mut volumes = Vec::new();
        for guid in guids {
            let mounts = volume_mounts(&guid);
            let space_path = match &mounts {
                Ok(paths) if !paths.is_empty() => paths[0].clone(),
                _ => guid.clone(),
            };
            let space = volume_space(&space_path);
            let label = volume_label(&guid);
            // The device path has no trailing backslash.
            let device = guid.trim_end_matches('\\').to_string();
            let (disks, access) = match open_device(&device) {
                Ok((handle, access)) => (volume_disks(&handle), access.to_string()),
                Err(codes) => (
                    Err(format!("CreateFileW failed, Win32 errors {codes:?} for access 0, FILE_READ_ATTRIBUTES, GENERIC_READ")),
                    String::from("none"),
                ),
            };
            volumes.push(Volume {
                guid,
                mounts,
                label,
                space,
                disks,
                access,
            });
        }
        if let Some(system) = volumes.iter().find(|volume| {
            volume.mounts.as_ref().is_ok_and(|paths| {
                paths
                    .iter()
                    .any(|path| path.eq_ignore_ascii_case(&format!("{system_drive}\\")))
            })
        }) {
            println!(
                "  system volume (SystemDrive {system_drive}): {}",
                system.guid
            );
        }
        Ok(volumes)
    }

    struct PhysicalDisk {
        number: u32,
        handle: OwnedHandle,
        access: &'static str,
    }

    /// Opens \\.\PhysicalDriveN for N in 0 to 15, without elevation, and logs the failures.
    fn open_physical_disks(log: &mut Vec<String>) -> Vec<PhysicalDisk> {
        let mut disks = Vec::new();
        let mut absent = Vec::new();
        for number in 0..16u32 {
            let path = format!(r"\\.\PhysicalDrive{number}");
            match open_device(&path) {
                Ok((handle, access)) => disks.push(PhysicalDisk {
                    number,
                    handle,
                    access,
                }),
                Err(codes) if codes.iter().all(|&code| code == ERROR_FILE_NOT_FOUND) => {
                    absent.push(number)
                }
                Err(codes) => log.push(format!(
                    "PhysicalDrive{number}: CreateFileW failed, Win32 errors {codes:?}"
                )),
            }
        }
        log.push(format!(
            "numbers absent (ERROR_FILE_NOT_FOUND, 2, at every access level): {absent:?}"
        ));
        disks
    }

    #[derive(Clone, Copy)]
    struct DiskCounters {
        read_bytes: i64,
        written_bytes: i64,
        storage_number: u32,
    }

    struct DiskPass {
        result: Result<DiskCounters, String>,
    }

    fn read_disk(disk: &PhysicalDisk) -> DiskPass {
        let mut perf: DISK_PERFORMANCE = zeroed();
        let mut returned = 0u32;
        let length = size_of::<DISK_PERFORMANCE>() as u32;
        // SAFETY: the output buffer is one DISK_PERFORMANCE, as the length says.
        let ok = unsafe {
            DeviceIoControl(
                disk.handle.0,
                IOCTL_DISK_PERFORMANCE,
                null(),
                0,
                addr_of_mut!(perf).cast(),
                length,
                &mut returned,
                null_mut(),
            )
        };
        let result = if ok == 0 {
            Err(last_error("IOCTL_DISK_PERFORMANCE"))
        } else {
            Ok(DiskCounters {
                read_bytes: perf.BytesRead,
                written_bytes: perf.BytesWritten,
                storage_number: perf.StorageDeviceNumber,
            })
        };
        DiskPass { result }
    }

    /// One reading of a PDH counter: each instance with its value, or the PDH status of the counter.
    struct PdhItem {
        name: String,
        value: Result<f64, String>,
    }

    struct PdhReading {
        path: &'static str,
        items: Result<Vec<PdhItem>, String>,
    }

    struct Pdh {
        query: Option<PDH_HQUERY>,
        counters: Vec<(&'static str, Result<PDH_HCOUNTER, u32>)>,
    }

    impl Pdh {
        fn open(paths: &[&'static str]) -> Pdh {
            let mut query: PDH_HQUERY = null_mut();
            // SAFETY: a null data source selects live data; the query handle is closed in Drop.
            let status = unsafe { PdhOpenQueryW(null(), 0, &mut query) };
            if status != 0 {
                return Pdh {
                    query: None,
                    counters: paths.iter().map(|path| (*path, Err(status))).collect(),
                };
            }
            let counters = paths
                .iter()
                .map(|&path| {
                    let wide_path = wide(path);
                    let mut counter: PDH_HCOUNTER = null_mut();
                    // SAFETY: the query is open and the path is a valid wide string for the call.
                    let status = unsafe {
                        PdhAddEnglishCounterW(query, wide_path.as_ptr(), 0, &mut counter)
                    };
                    (
                        path,
                        if status == 0 {
                            Ok(counter)
                        } else {
                            Err(status)
                        },
                    )
                })
                .collect();
            Pdh {
                query: Some(query),
                counters,
            }
        }

        fn collect(&self) -> Result<(), String> {
            let Some(query) = self.query else {
                return Err("the PDH query is not open".to_string());
            };
            // SAFETY: the query handle stays open until Drop.
            let status = unsafe { PdhCollectQueryData(query) };
            if status == 0 {
                Ok(())
            } else {
                Err(format!("PdhCollectQueryData, PDH status 0x{status:08X}"))
            }
        }

        fn read(&self) -> Vec<PdhReading> {
            self.counters
                .iter()
                .map(|(path, counter)| PdhReading {
                    path,
                    items: match counter {
                        Ok(handle) => pdh_items(*handle),
                        Err(status) => {
                            Err(format!("PdhAddEnglishCounterW, PDH status 0x{status:08X}"))
                        }
                    },
                })
                .collect()
        }
    }

    impl Drop for Pdh {
        fn drop(&mut self) {
            if let Some(query) = self.query {
                // SAFETY: the query was opened by PdhOpenQueryW and is closed only here.
                unsafe { PdhCloseQuery(query) };
            }
        }
    }

    /// All instances of one counter, read as doubles.
    fn pdh_items(counter: PDH_HCOUNTER) -> Result<Vec<PdhItem>, String> {
        let mut size = 0u32;
        let mut count = 0u32;
        // SAFETY: a null buffer asks PDH for the size it needs, which it reports in `size`.
        let status = unsafe {
            PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &mut size, &mut count, null_mut())
        };
        if status != PDH_MORE_DATA {
            return if status == 0 {
                Ok(Vec::new())
            } else {
                Err(format!(
                    "PdhGetFormattedCounterArrayW, PDH status 0x{status:08X}"
                ))
            };
        }
        let mut buffer: Vec<u64> = vec![0; (size as usize).div_ceil(8)];
        // SAFETY: the buffer is `size` bytes long and 8-byte aligned, as PDH asked.
        let status = unsafe {
            PdhGetFormattedCounterArrayW(
                counter,
                PDH_FMT_DOUBLE,
                &mut size,
                &mut count,
                buffer.as_mut_ptr().cast(),
            )
        };
        if status != 0 {
            return Err(format!(
                "PdhGetFormattedCounterArrayW, PDH status 0x{status:08X}"
            ));
        }
        let base = buffer.as_ptr().cast::<PDH_FMT_COUNTERVALUE_ITEM_W>();
        let mut items = Vec::new();
        for index in 0..count as usize {
            // SAFETY: PDH wrote `count` items into the buffer, which is sized for them.
            let item = unsafe { base.add(index).read_unaligned() };
            let state = item.FmtValue.CStatus;
            let value = if state == PDH_CSTATUS_VALID_DATA || state == PDH_CSTATUS_NEW_DATA {
                // SAFETY: the format requested PDH_FMT_DOUBLE, so the double member is the one set.
                Ok(unsafe { item.FmtValue.Anonymous.doubleValue })
            } else {
                Err(format!("counter status 0x{state:08X}"))
            };
            items.push(PdhItem {
                name: wide_ptr(item.szName),
                value,
            });
        }
        Ok(items)
    }

    fn report_volumes(volumes: &Result<Vec<Volume>, String>, log: &[String]) {
        println!("(c) Volumes and disks");
        match volumes {
            Err(reason) => println!("  volume enumeration: FAILED, {reason}"),
            Ok(list) => {
                for volume in list {
                    let mounts = match &volume.mounts {
                        Ok(paths) if paths.is_empty() => "no mount point".to_string(),
                        Ok(paths) => paths.join(" "),
                        Err(reason) => format!("FAILED, {reason}"),
                    };
                    let label = match &volume.label {
                        Ok(text) if text.is_empty() => "(no label)".to_string(),
                        Ok(text) => text.clone(),
                        Err(reason) => format!("FAILED, {reason}"),
                    };
                    let space = match &volume.space {
                        Ok((total, free)) => format!(
                            "total {:.1} GiB, free {:.1} GiB",
                            gibibytes(*total),
                            gibibytes(*free)
                        ),
                        Err(reason) => format!("FAILED, {reason}"),
                    };
                    let disks = match &volume.disks {
                        Ok(numbers) => format!("disk {numbers:?}"),
                        Err(reason) => format!("FAILED, {reason}"),
                    };
                    println!("  volume {}", volume.guid);
                    println!("    mounts {mounts}; label {label}; space {space}");
                    println!("    device opened with {}; extents {disks}", volume.access);
                }
            }
        }
        println!("  physical drive opens, unelevated (access tried in order: access 0, FILE_READ_ATTRIBUTES, GENERIC_READ):");
        for line in log {
            println!("    {line}");
        }
    }

    fn report_disk_io(first: &Pass, second: &Pass, disks: &[PhysicalDisk], wall: Duration) {
        for (disk, (before, after)) in disks
            .iter()
            .zip(first.disks.iter().zip(second.disks.iter()))
        {
            match (&before.result, &after.result) {
                (Ok(a), Ok(b)) => {
                    let seconds = wall.as_secs_f64().max(f64::EPSILON);
                    println!(
                        "  PhysicalDrive{} opened with {}: IOCTL_DISK_PERFORMANCE OK, storage device number {}",
                        disk.number, disk.access, b.storage_number
                    );
                    println!(
                        "    cumulative read {:.1} MiB, written {:.1} MiB; rate over {:.2} s: read {:.2} MiB/s, write {:.2} MiB/s",
                        mebibytes(b.read_bytes as u64),
                        mebibytes(b.written_bytes as u64),
                        seconds,
                        mebibytes(b.read_bytes.saturating_sub(a.read_bytes).max(0) as u64) / seconds,
                        mebibytes(b.written_bytes.saturating_sub(a.written_bytes).max(0) as u64) / seconds,
                    );
                }
                (_, Err(reason)) | (Err(reason), _) => {
                    println!(
                        "  PhysicalDrive{} opened with {}: {reason}",
                        disk.number, disk.access
                    );
                }
            }
        }
        if disks.is_empty() {
            println!("  no PhysicalDrive handle could be opened, so IOCTL_DISK_PERFORMANCE was not called");
        }
    }

    fn report_pdh_disk(second: &Pass) {
        for reading in &second.counters {
            if reading.path.contains("PhysicalDisk") {
                match &reading.items {
                    Ok(items) if items.is_empty() => {
                        println!("  PDH {}: zero instances", reading.path)
                    }
                    Ok(items) => {
                        println!("  PDH {}: {} instances", reading.path, items.len());
                        for item in items {
                            match &item.value {
                                Ok(value) => println!("    {:<14} {:>14.1}", item.name, value),
                                Err(reason) => println!("    {:<14} {reason}", item.name),
                            }
                        }
                    }
                    Err(reason) => println!("  PDH {}: FAILED, {reason}", reading.path),
                }
            }
        }
    }

    // ---------------------------------------------------------------------------------------------
    // (d) Network: GetIfTable2, GetBestRoute2 and the connection kind
    // ---------------------------------------------------------------------------------------------

    #[derive(Clone)]
    struct IfRow {
        index: u32,
        alias: String,
        description: String,
        if_type: u32,
        hardware: bool,
        oper_up: bool,
        in_octets: u64,
        out_octets: u64,
        receive_link_bps: u64,
        connection_type: i32,
    }

    fn read_interfaces() -> Result<Vec<IfRow>, String> {
        let mut table: *mut MIB_IF_TABLE2 = null_mut();
        // SAFETY: GetIfTable2 allocates the table, which is released with FreeMibTable below.
        let status = unsafe { GetIfTable2(&mut table) };
        if status != 0 {
            return Err(format!(
                "GetIfTable2 failed, Win32 error {status} (0x{status:08X})"
            ));
        }
        // SAFETY: on success the table holds NumEntries rows that start at the Table member.
        let rows: Vec<MIB_IF_ROW2> = unsafe {
            let count = (*table).NumEntries as usize;
            let first = table
                .cast::<u8>()
                .add(offset_of!(MIB_IF_TABLE2, Table))
                .cast::<MIB_IF_ROW2>();
            (0..count)
                .map(|index| first.add(index).read_unaligned())
                .collect()
        };
        // SAFETY: the table came from GetIfTable2 and is freed exactly once.
        unsafe { FreeMibTable(table.cast()) };
        Ok(rows
            .iter()
            .map(|row| IfRow {
                index: row.InterfaceIndex,
                alias: from_wide(&row.Alias),
                description: from_wide(&row.Description),
                if_type: row.Type,
                // Bit 0 of the flags is HardwareInterface (netioapi.h).
                hardware: row.InterfaceAndOperStatusFlags._bitfield & 0x01 != 0,
                oper_up: row.OperStatus == IfOperStatusUp,
                in_octets: row.InOctets,
                out_octets: row.OutOctets,
                receive_link_bps: row.ReceiveLinkSpeed,
                connection_type: row.ConnectionType,
            })
            .collect())
    }

    struct Route {
        interface_index: u32,
        gateway: Option<u32>,
    }

    /// The route the stack would use for 8.8.8.8. GetBestRoute2 is a table lookup and sends no packet.
    fn best_route() -> Result<Route, String> {
        let mut destination: SOCKADDR_INET = zeroed();
        destination.Ipv4.sin_family = AF_INET;
        destination.Ipv4.sin_addr.S_un.S_addr = u32::from_ne_bytes([8, 8, 8, 8]);
        let mut route: MIB_IPFORWARD_ROW2 = zeroed();
        let mut source: SOCKADDR_INET = zeroed();
        // SAFETY: the destination and the out-parameters are valid for the call; null means "any".
        let status =
            unsafe { GetBestRoute2(null(), 0, null(), &destination, 0, &mut route, &mut source) };
        if status != 0 {
            return Err(format!(
                "GetBestRoute2 failed, Win32 error {status} (0x{status:08X})"
            ));
        }
        // SAFETY: the family check selects the IPv4 member before it is read.
        let gateway = unsafe {
            if route.NextHop.si_family == AF_INET {
                let address = route.NextHop.Ipv4.sin_addr.S_un.S_addr;
                (address != 0).then_some(address)
            } else {
                None
            }
        };
        Ok(Route {
            interface_index: route.InterfaceIndex,
            gateway,
        })
    }

    fn connection_kind(rows: &[IfRow], interface_index: u32) -> String {
        match rows.iter().find(|row| row.index == interface_index) {
            None => format!("interface {interface_index} not in the table"),
            Some(row) => {
                let kind = match row.if_type {
                    t if t == IF_TYPE_ETHERNET_CSMACD => "Ethernet",
                    t if t == IF_TYPE_IEEE80211 => "Wifi",
                    243 | 244 => "Cellular",
                    _ => "Other",
                };
                format!(
                    "{kind} (IF type {}, ConnectionType {}) via \"{}\"",
                    row.if_type, row.connection_type, row.description
                )
            }
        }
    }

    fn report_network(first: &Pass, second: &Pass, wall: Duration, route: &Result<Route, String>) {
        println!("(d) Network");
        let (before, after) = match (&first.interfaces, &second.interfaces) {
            (Ok(a), Ok(b)) => (a, b),
            (Err(reason), _) | (_, Err(reason)) => {
                println!("  GetIfTable2: FAILED, {reason}");
                return;
            }
        };
        let seconds = wall.as_secs_f64().max(f64::EPSILON);
        let excluded = after
            .iter()
            .filter(|row| !row.hardware || row.if_type == IF_TYPE_SOFTWARE_LOOPBACK)
            .count();
        println!(
            "  GetIfTable2: OK, {} rows, {} shown (hardware, not loopback), {} excluded",
            after.len(),
            after.len() - excluded,
            excluded
        );
        for row in after
            .iter()
            .filter(|row| row.hardware && row.if_type != IF_TYPE_SOFTWARE_LOOPBACK)
        {
            let old = before.iter().find(|candidate| candidate.index == row.index);
            let (rx_rate, tx_rate) = match old {
                Some(old) => (
                    row.in_octets.saturating_sub(old.in_octets) as f64 / seconds,
                    row.out_octets.saturating_sub(old.out_octets) as f64 / seconds,
                ),
                None => (0.0, 0.0),
            };
            println!(
                "    index {:>3} type {:>3} up {:<5} link {:>6} Mbit/s  in {:>14} B  out {:>14} B  rx {:>9.0} B/s  tx {:>9.0} B/s  \"{}\"",
                row.index,
                row.if_type,
                row.oper_up,
                row.receive_link_bps / 1_000_000,
                row.in_octets,
                row.out_octets,
                rx_rate,
                tx_rate,
                row.alias
            );
        }
        match route {
            Err(reason) => println!("  GetBestRoute2: FAILED, {reason}"),
            Ok(route) => {
                let gateway = match route.gateway {
                    Some(address) => dotted(address),
                    None => "on-link (no gateway)".to_string(),
                };
                println!(
                    "  GetBestRoute2 to 8.8.8.8: OK, interface {}, next hop {gateway}",
                    route.interface_index
                );
                println!(
                    "  primary connection: {}",
                    connection_kind(after, route.interface_index)
                );
            }
        }
    }

    // ---------------------------------------------------------------------------------------------
    // (e) GPU: D3DKMT adapters, perf data, node running time and segment usage
    // ---------------------------------------------------------------------------------------------

    struct Gpu {
        handle: u32,
        luid: LUID,
        name: String,
        type_bits: Result<u32, String>,
        dedicated_bytes: Result<u64, String>,
        nodes: u32,
        segments: u32,
        caps: Result<AdapterPerfDataCaps, String>,
    }

    impl Drop for Gpu {
        fn drop(&mut self) {
            let close = D3DKMT_CLOSEADAPTER {
                hAdapter: self.handle,
            };
            // SAFETY: the handle came from D3DKMTEnumAdapters2 and is closed only here.
            unsafe { D3DKMTCloseAdapter(&close) };
        }
    }

    /// Calls D3DKMTQueryAdapterInfo for one query type, writing into `data`.
    fn query_info<T>(
        handle: u32,
        kind: KMTQUERYADAPTERINFOTYPE,
        label: &str,
        data: &mut T,
    ) -> Result<(), String> {
        let mut query = D3DKMT_QUERYADAPTERINFO {
            hAdapter: handle,
            Type: kind,
            pPrivateDriverData: std::ptr::from_mut(data).cast(),
            PrivateDriverDataSize: size_of::<T>() as u32,
        };
        // SAFETY: the driver writes at most PrivateDriverDataSize bytes, which is the size of `data`.
        let status = unsafe { D3DKMTQueryAdapterInfo(&mut query) };
        if status == 0 {
            Ok(())
        } else {
            Err(nt_error(label, status))
        }
    }

    fn enumerate_gpus() -> Result<Vec<Gpu>, String> {
        let mut infos: Vec<D3DKMT_ADAPTERINFO> = zeroed_vec(16);
        let mut request = D3DKMT_ENUMADAPTERS2 {
            NumAdapters: infos.len() as u32,
            pAdapters: infos.as_mut_ptr(),
        };
        // SAFETY: the array holds NumAdapters entries, and the call writes at most that many.
        let status = unsafe { D3DKMTEnumAdapters2(&mut request) };
        if status != 0 {
            return Err(nt_error("D3DKMTEnumAdapters2", status));
        }
        infos.truncate(request.NumAdapters as usize);
        let mut gpus = Vec::new();
        for info in infos {
            let mut registry: D3DKMT_ADAPTERREGISTRYINFO = zeroed();
            let name = query_info(
                info.hAdapter,
                KMTQAITYPE_ADAPTERREGISTRYINFO,
                "D3DKMTQueryAdapterInfo(KMTQAITYPE_ADAPTERREGISTRYINFO)",
                &mut registry,
            )
            .map(|()| from_wide(&registry.AdapterString))
            .unwrap_or_else(|reason| format!("(no name: {reason})"));
            let mut type_bits = 0u32;
            let type_bits = query_info(
                info.hAdapter,
                KMTQAITYPE_ADAPTERTYPE,
                "D3DKMTQueryAdapterInfo(KMTQAITYPE_ADAPTERTYPE)",
                &mut type_bits,
            )
            .map(|()| type_bits);
            let mut segment_size: D3DKMT_SEGMENTSIZEINFO = zeroed();
            let dedicated_bytes = query_info(
                info.hAdapter,
                KMTQAITYPE_GETSEGMENTSIZE,
                "D3DKMTQueryAdapterInfo(KMTQAITYPE_GETSEGMENTSIZE)",
                &mut segment_size,
            )
            .map(|()| segment_size.DedicatedVideoMemorySize);
            let mut caps: AdapterPerfDataCaps = zeroed();
            let caps = query_info(
                info.hAdapter,
                KMTQAITYPE_ADAPTERPERFDATA_CAPS,
                "D3DKMTQueryAdapterInfo(KMTQAITYPE_ADAPTERPERFDATA_CAPS)",
                &mut caps,
            )
            .map(|()| caps);
            let (nodes, segments) = match adapter_counts(info.AdapterLuid) {
                Ok(counts) => counts,
                Err(reason) => {
                    println!(
                        "  D3DKMTQueryStatistics(ADAPTER) for LUID {:08X}:{:08X}: {reason}",
                        info.AdapterLuid.HighPart, info.AdapterLuid.LowPart
                    );
                    (0, 0)
                }
            };
            gpus.push(Gpu {
                handle: info.hAdapter,
                luid: info.AdapterLuid,
                name,
                type_bits,
                dedicated_bytes,
                nodes,
                segments,
                caps,
            });
        }
        Ok(gpus)
    }

    /// Runs D3DKMTQueryStatistics on `stats`. The pointer is taken from a mutable reference because the
    /// driver writes the QueryResult member through it.
    fn run_statistics(stats: &mut D3DKMT_QUERYSTATISTICS, label: &str) -> Result<(), String> {
        let pointer: *const D3DKMT_QUERYSTATISTICS = std::ptr::from_mut(stats);
        // SAFETY: the pointer refers to `stats`, which is alive for the call.
        let status = unsafe { D3DKMTQueryStatistics(pointer) };
        if status == 0 {
            Ok(())
        } else {
            Err(nt_error(label, status))
        }
    }

    fn adapter_counts(luid: LUID) -> Result<(u32, u32), String> {
        let mut stats: D3DKMT_QUERYSTATISTICS = zeroed();
        stats.Type = D3DKMT_QUERYSTATISTICS_ADAPTER;
        stats.AdapterLuid = luid;
        run_statistics(&mut stats, "D3DKMT_QUERYSTATISTICS_ADAPTER")?;
        // SAFETY: the ADAPTER query fills the AdapterInformation member.
        let info = unsafe { stats.QueryResult.AdapterInformation };
        Ok((info.NodeCount, info.NbSegments))
    }

    #[derive(Clone, Copy)]
    struct NodeSample {
        running_100ns: i64,
        frequency_hz: u64,
    }

    fn query_node(luid: LUID, node: u32) -> Result<NodeSample, String> {
        let mut stats: D3DKMT_QUERYSTATISTICS = zeroed();
        stats.Type = D3DKMT_QUERYSTATISTICS_NODE;
        stats.AdapterLuid = luid;
        stats.Anonymous.QueryNode.NodeId = node;
        run_statistics(&mut stats, "D3DKMT_QUERYSTATISTICS_NODE")?;
        // SAFETY: the NODE query fills the NodeInformation member.
        let info = unsafe { stats.QueryResult.NodeInformation };
        Ok(NodeSample {
            running_100ns: info.GlobalInformation.RunningTime,
            frequency_hz: info.NodePerfData.Frequency,
        })
    }

    #[derive(Clone, Copy)]
    struct SegmentSample {
        aperture: u32,
        committed: u64,
        resident: u64,
    }

    fn query_segment(luid: LUID, segment: u32) -> Result<SegmentSample, String> {
        let mut stats: D3DKMT_QUERYSTATISTICS = zeroed();
        stats.Type = D3DKMT_QUERYSTATISTICS_SEGMENT;
        stats.AdapterLuid = luid;
        stats.Anonymous.QuerySegment.SegmentId = segment;
        run_statistics(&mut stats, "D3DKMT_QUERYSTATISTICS_SEGMENT")?;
        // SAFETY: the SEGMENT query fills the SegmentInformation member.
        let info = unsafe { stats.QueryResult.SegmentInformation };
        Ok(SegmentSample {
            aperture: info.Aperture,
            committed: info.BytesCommitted,
            resident: info.BytesResident,
        })
    }

    fn query_process_node(luid: LUID, process: HANDLE, node: u32) -> Result<i64, String> {
        let mut stats: D3DKMT_QUERYSTATISTICS = zeroed();
        stats.Type = D3DKMT_QUERYSTATISTICS_PROCESS_NODE;
        stats.AdapterLuid = luid;
        stats.hProcess = process;
        stats.Anonymous.QueryProcessNode.NodeId = node;
        run_statistics(&mut stats, "D3DKMT_QUERYSTATISTICS_PROCESS_NODE")?;
        // SAFETY: the PROCESS_NODE query fills the ProcessNodeInformation member.
        Ok(unsafe { stats.QueryResult.ProcessNodeInformation.RunningTime })
    }

    fn query_process_segment(luid: LUID, process: HANDLE, segment: u32) -> Result<u64, String> {
        let mut stats: D3DKMT_QUERYSTATISTICS = zeroed();
        stats.Type = D3DKMT_QUERYSTATISTICS_PROCESS_SEGMENT;
        stats.AdapterLuid = luid;
        stats.hProcess = process;
        stats.Anonymous.QueryProcessSegment.SegmentId = segment;
        run_statistics(&mut stats, "D3DKMT_QUERYSTATISTICS_PROCESS_SEGMENT")?;
        // SAFETY: the PROCESS_SEGMENT query fills the ProcessSegmentInformation member.
        Ok(unsafe { stats.QueryResult.ProcessSegmentInformation.BytesCommitted })
    }

    struct GpuPass {
        perf: Result<AdapterPerfData, String>,
        nodes: Vec<Result<NodeSample, String>>,
        segments: Vec<Result<SegmentSample, String>>,
    }

    fn read_gpu(gpu: &Gpu) -> GpuPass {
        let mut perf = AdapterPerfData::default();
        let perf = query_info(
            gpu.handle,
            KMTQAITYPE_ADAPTERPERFDATA,
            "D3DKMTQueryAdapterInfo(KMTQAITYPE_ADAPTERPERFDATA)",
            &mut perf,
        )
        .map(|()| perf);
        GpuPass {
            perf,
            nodes: (0..gpu.nodes)
                .map(|node| query_node(gpu.luid, node))
                .collect(),
            segments: (0..gpu.segments)
                .map(|segment| query_segment(gpu.luid, segment))
                .collect(),
        }
    }

    /// Names the adapter-type bits that are set, from d3dkmthk.h (D3DKMT_ADAPTERTYPE).
    fn adapter_type_names(bits: u32) -> String {
        const NAMES: [(u32, &str); 14] = [
            (0, "RenderSupported"),
            (1, "DisplaySupported"),
            (2, "SoftwareDevice"),
            (3, "PostDevice"),
            (4, "HybridDiscrete"),
            (5, "HybridIntegrated"),
            (6, "IndirectDisplayDevice"),
            (7, "Paravirtualized"),
            (8, "ACGSupported"),
            (9, "SupportSetTimingsFromVidPn"),
            (10, "Detachable"),
            (11, "ComputeOnly"),
            (12, "Prototype"),
            (13, "RuntimePowerManagement"),
        ];
        let names: Vec<&str> = NAMES
            .iter()
            .filter(|(bit, _)| bits & (1u32 << bit) != 0)
            .map(|(_, name)| *name)
            .collect();
        format!("0x{bits:08X} [{}]", names.join(", "))
    }

    fn report_gpu_static(gpus: &[Gpu]) {
        println!("(e) GPU adapters (D3DKMT, unelevated)");
        for (slot, gpu) in gpus.iter().enumerate() {
            println!(
                "  slot {slot}: \"{}\" LUID {:08X}:{:08X}",
                gpu.name, gpu.luid.HighPart, gpu.luid.LowPart
            );
            match &gpu.type_bits {
                Ok(bits) => println!("    KMTQAITYPE_ADAPTERTYPE: {}", adapter_type_names(*bits)),
                Err(reason) => println!("    KMTQAITYPE_ADAPTERTYPE: FAILED, {reason}"),
            }
            match &gpu.dedicated_bytes {
                Ok(bytes) => println!(
                    "    dedicated video memory (GETSEGMENTSIZE): {:.0} MiB",
                    mebibytes(*bytes)
                ),
                Err(reason) => {
                    println!("    dedicated video memory (GETSEGMENTSIZE): FAILED, {reason}")
                }
            }
            println!("    nodes {}, memory segments {}", gpu.nodes, gpu.segments);
            match &gpu.caps {
                Ok(caps) => println!(
                    "    perf caps (ADAPTERPERFDATA_CAPS): TemperatureMax {:.1} C, TemperatureWarning {:.1} C, MaxFanRPM {}, MaxMemoryBandwidth {} B/s, MaxPCIEBandwidth {} B/s",
                    f64::from(caps.temperature_max_deci_c) / 10.0,
                    f64::from(caps.temperature_warning_deci_c) / 10.0,
                    caps.max_fan_rpm,
                    caps.max_memory_bandwidth_bytes,
                    caps.max_pcie_bandwidth_bytes
                ),
                Err(reason) => println!("    perf caps (ADAPTERPERFDATA_CAPS): FAILED, {reason}"),
            }
        }
    }

    fn report_gpu(gpus: &[Gpu], first: &[GpuPass], second: &[GpuPass], wall: Duration) {
        let window = hundred_ns(wall);
        for (index, gpu) in gpus.iter().enumerate() {
            let (Some(before), Some(after)) = (first.get(index), second.get(index)) else {
                continue;
            };
            println!(
                "  GPU slot {index} \"{}\": usage over {:.2} s",
                gpu.name,
                wall.as_secs_f64()
            );
            let mut peak = 0.0f64;
            for (node, (old, new)) in before.nodes.iter().zip(after.nodes.iter()).enumerate() {
                match (old, new) {
                    (Ok(a), Ok(b)) => {
                        let usage = b.running_100ns.saturating_sub(a.running_100ns).max(0) as f64
                            / window
                            * 100.0;
                        peak = peak.max(usage);
                        println!(
                            "    node {node:>2}: usage {usage:6.2} %, clock {:8.1} MHz (NodePerfData.Frequency)",
                            b.frequency_hz as f64 / 1e6
                        );
                    }
                    (_, Err(reason)) | (Err(reason), _) => {
                        println!("    node {node:>2}: FAILED, {reason}")
                    }
                }
            }
            println!("    GPU usage (highest node): {peak:.2} %");
            let local = |segments: &[Result<SegmentSample, String>]| -> (u64, u64, usize) {
                let mut committed = 0u64;
                let mut resident = 0u64;
                let mut failed = 0usize;
                for segment in segments {
                    match segment {
                        Ok(sample) if sample.aperture == 0 => {
                            committed += sample.committed;
                            resident += sample.resident;
                        }
                        Ok(_) => {}
                        Err(_) => failed += 1,
                    }
                }
                (committed, resident, failed)
            };
            let (committed, resident, failed) = local(&after.segments);
            let total = gpu.dedicated_bytes.as_ref().copied().ok();
            println!(
                "    VRAM (local segments, aperture 0): committed {:.0} MiB, resident {:.0} MiB of {} MiB dedicated; failed segments {failed}",
                mebibytes(committed),
                mebibytes(resident),
                total.map_or("?".to_string(), |bytes| format!("{:.0}", mebibytes(bytes)))
            );
            for (segment, sample) in after.segments.iter().enumerate() {
                if let Ok(seg) = sample {
                    println!(
                        "    segment {segment}: aperture {}, committed {:.0} MiB, resident {:.0} MiB",
                        seg.aperture,
                        mebibytes(seg.committed),
                        mebibytes(seg.resident)
                    );
                }
            }
            match &after.perf {
                Ok(perf) => {
                    let populated = |value: u64| {
                        if value == 0 {
                            "0 (not reported)"
                        } else {
                            "reported"
                        }
                    };
                    println!(
                        "    perf data: temperature {:.1} C [{}], fan {} RPM [{}], power {:.1} % of max [{}], memory clock {:.0} MHz [{}]",
                        f64::from(perf.temperature_deci_c) / 10.0,
                        populated(u64::from(perf.temperature_deci_c)),
                        perf.fan_rpm,
                        populated(u64::from(perf.fan_rpm)),
                        f64::from(perf.power_tenths_percent) / 10.0,
                        populated(u64::from(perf.power_tenths_percent)),
                        perf.memory_frequency_hz as f64 / 1e6,
                        populated(perf.memory_frequency_hz),
                    );
                    println!(
                        "    perf data: memory bandwidth counter {} B, PCIe bandwidth counter {} B, power state override {}",
                        perf.memory_bandwidth_bytes, perf.pcie_bandwidth_bytes, perf.power_state_override
                    );
                }
                Err(reason) => println!("    perf data (ADAPTERPERFDATA): FAILED, {reason}"),
            }
        }
    }

    // ---------------------------------------------------------------------------------------------
    // (h) Processes: NtQuerySystemInformation(SystemProcessInformation)
    // ---------------------------------------------------------------------------------------------

    #[derive(Clone)]
    struct ProcRow {
        pid: u32,
        name: String,
        threads: u32,
        working_set: u64,
        cpu_100ns: u64,
        io_bytes: u64,
    }

    fn parse_processes(buffer: &[u64], returned: usize) -> Vec<ProcRow> {
        let base = buffer.as_ptr().cast::<u8>();
        let total = returned.min(buffer.len() * 8);
        let mut rows = Vec::new();
        let mut offset = 0usize;
        while offset + size_of::<SYSTEM_PROCESS_INFORMATION>() <= total {
            // SAFETY: the record starts inside the buffer, and its fixed header fits before `total`.
            let record = unsafe {
                base.add(offset)
                    .cast::<SYSTEM_PROCESS_INFORMATION>()
                    .read_unaligned()
            };
            let record_base = base.wrapping_add(offset);
            let user = read_i64_at(record_base, OFF_USER_TIME).max(0) as u64;
            let kernel = read_i64_at(record_base, OFF_KERNEL_TIME).max(0) as u64;
            let io_read = read_i64_at(record_base, OFF_READ_TRANSFER).max(0) as u64;
            let io_write = read_i64_at(record_base, OFF_WRITE_TRANSFER).max(0) as u64;
            let name = if record.ImageName.Buffer.is_null() {
                String::from("(no image name)")
            } else {
                unicode_text(record.ImageName.Buffer, record.ImageName.Length)
            };
            rows.push(ProcRow {
                pid: record.UniqueProcessId as usize as u32,
                name,
                threads: record.NumberOfThreads,
                working_set: record.WorkingSetSize as u64,
                cpu_100ns: user + kernel,
                io_bytes: io_read + io_write,
            });
            if record.NextEntryOffset == 0 {
                break;
            }
            offset += record.NextEntryOffset as usize;
        }
        rows
    }

    fn read_processes() -> Result<Vec<ProcRow>, String> {
        let mut bytes = 1usize << 20;
        for _ in 0..4 {
            let mut buffer: Vec<u64> = vec![0; bytes / 8];
            let mut returned = 0u32;
            let length = (buffer.len() * 8) as u32;
            // SAFETY: the buffer is `length` bytes long and 8-byte aligned; the call writes at most that many.
            let status = unsafe {
                NtQuerySystemInformation(
                    SystemProcessInformation,
                    buffer.as_mut_ptr().cast(),
                    length,
                    &mut returned,
                )
            };
            if status == STATUS_INFO_LENGTH_MISMATCH {
                bytes *= 2;
                continue;
            }
            if status < 0 {
                return Err(nt_error(
                    "NtQuerySystemInformation(SystemProcessInformation)",
                    status,
                ));
            }
            return Ok(parse_processes(&buffer, returned as usize));
        }
        Err("NtQuerySystemInformation(SystemProcessInformation): buffer kept growing".to_string())
    }

    /// Ranks processes by CPU share over the interval, leaving out process 0 (System Idle Process).
    fn top_by_cpu(
        first: &[ProcRow],
        second: &[ProcRow],
        window: Duration,
        cpus: usize,
    ) -> Vec<(ProcRow, f64)> {
        let before: HashMap<u32, &ProcRow> = first.iter().map(|row| (row.pid, row)).collect();
        let window = hundred_ns(window);
        let mut ranked: Vec<(ProcRow, f64)> = second
            .iter()
            .filter(|row| row.pid != 0)
            .filter_map(|row| {
                let old = before.get(&row.pid)?;
                let used = row.cpu_100ns.saturating_sub(old.cpu_100ns) as f64;
                Some((row.clone(), used / (window * cpus as f64) * 100.0))
            })
            .collect();
        ranked.sort_by(|a, b| b.1.total_cmp(&a.1));
        ranked.truncate(4);
        ranked
    }

    /// Per process and per GPU: the engine running time summed over the nodes, and the committed
    /// video memory summed over the segments. Each value is an error when the query failed.
    struct ProcGpu {
        running_100ns: Result<i64, String>,
        committed: Result<u64, String>,
    }

    fn sample_process_gpu(
        gpus: &[Gpu],
        handles: &[Result<OwnedHandle, String>],
    ) -> Vec<Vec<ProcGpu>> {
        handles
            .iter()
            .map(|handle| {
                gpus.iter()
                    .map(|gpu| match handle {
                        Err(reason) => ProcGpu {
                            running_100ns: Err(reason.clone()),
                            committed: Err(reason.clone()),
                        },
                        Ok(process) => {
                            let running_100ns = (0..gpu.nodes).try_fold(0i64, |sum, node| {
                                query_process_node(gpu.luid, process.0, node)
                                    .map(|value| sum + value)
                            });
                            let committed = (0..gpu.segments).try_fold(0u64, |sum, segment| {
                                query_process_segment(gpu.luid, process.0, segment)
                                    .map(|value| sum + value)
                            });
                            ProcGpu {
                                running_100ns,
                                committed,
                            }
                        }
                    })
                    .collect()
            })
            .collect()
    }

    /// Access rights tried for each candidate process, in order.
    const PROCESS_RIGHTS: [(u32, &str); 2] = [
        (
            PROCESS_QUERY_LIMITED_INFORMATION,
            "PROCESS_QUERY_LIMITED_INFORMATION",
        ),
        (
            PROCESS_QUERY_INFORMATION | PROCESS_VM_READ,
            "PROCESS_QUERY_INFORMATION|PROCESS_VM_READ",
        ),
    ];

    fn open_process(pid: u32, access: u32) -> Result<OwnedHandle, String> {
        // SAFETY: OpenProcess only returns a handle; the handle is closed by OwnedHandle.
        let handle = unsafe { OpenProcess(access, 0, pid) };
        if handle.is_null() {
            Err(last_error("OpenProcess"))
        } else {
            Ok(OwnedHandle(handle))
        }
    }

    fn per_process_gpu(gpus: &[Gpu], processes: &[ProcRow]) {
        println!("  per-process GPU (D3DKMT_QUERYSTATISTICS_PROCESS_NODE and _PROCESS_SEGMENT), two samples about 1 s apart:");
        if let Some(gpu) = gpus.first() {
            // SAFETY: GetCurrentProcess returns a pseudo-handle that needs no close.
            let own = query_process_node(gpu.luid, unsafe { GetCurrentProcess() }, 0);
            match own {
                Ok(value) => println!("    control, this process (pseudo-handle), node 0 of GPU slot 0: OK, running time {value} (100 ns)"),
                Err(reason) => println!("    control, this process (pseudo-handle), node 0 of GPU slot 0: FAILED, {reason}"),
            }
        }
        let mut labels = Vec::new();
        let mut handles = Vec::new();
        for row in processes {
            for (access, right) in PROCESS_RIGHTS {
                labels.push(format!("pid {} {} [{right}]", row.pid, row.name));
                handles.push(open_process(row.pid, access));
            }
        }
        let started = Instant::now();
        let before = sample_process_gpu(gpus, &handles);
        sleep(Duration::from_secs(1));
        let window = started.elapsed();
        let after = sample_process_gpu(gpus, &handles);
        for (index, label) in labels.iter().enumerate() {
            println!("    {label}");
            for slot in 0..gpus.len() {
                let (Some(old), Some(new)) = (
                    before.get(index).and_then(|list| list.get(slot)),
                    after.get(index).and_then(|list| list.get(slot)),
                ) else {
                    continue;
                };
                let engine = match (&old.running_100ns, &new.running_100ns) {
                    (Ok(a), Ok(b)) => format!(
                        "engine usage {:.2} % (sum of engines)",
                        b.saturating_sub(*a) as f64 / hundred_ns(window) * 100.0
                    ),
                    (_, Err(reason)) | (Err(reason), _) => format!("engine FAILED, {reason}"),
                };
                let vram = match &new.committed {
                    Ok(bytes) => format!("committed {:.1} MiB (all segments)", mebibytes(*bytes)),
                    Err(reason) => format!("video memory FAILED, {reason}"),
                };
                println!("      GPU slot {slot}: {engine}; {vram}");
            }
        }
    }

    fn report_processes(
        first: &Result<Vec<ProcRow>, String>,
        second: &Result<Vec<ProcRow>, String>,
        window: Duration,
        cpus: usize,
    ) -> Vec<(ProcRow, f64)> {
        println!("(h) Processes (NtQuerySystemInformation SystemProcessInformation)");
        match (first, second) {
            (Ok(a), Ok(b)) => {
                println!("  {} processes in the second reading; CPU share over {:.2} s, {} logical processors", b.len(), window.as_secs_f64(), cpus);
                let top = top_by_cpu(a, b, window, cpus);
                for (row, cpu) in &top {
                    println!(
                        "    pid {:>6} {:<28} CPU {:6.2} %  working set {:8.1} MiB  I/O {:9.0} B/s  threads {}",
                        row.pid,
                        row.name,
                        cpu,
                        mebibytes(row.working_set),
                        row.io_bytes.saturating_sub(
                            a.iter().find(|old| old.pid == row.pid).map_or(row.io_bytes, |old| old.io_bytes)
                        ) as f64
                            / window.as_secs_f64().max(f64::EPSILON),
                        row.threads
                    );
                }
                top
            }
            (Err(reason), _) | (_, Err(reason)) => {
                println!("  FAILED, {reason}");
                Vec::new()
            }
        }
    }

    // ---------------------------------------------------------------------------------------------
    // (f) Thermal zones, processor frequency, PDH processor performance and CallNtPowerInformation
    // ---------------------------------------------------------------------------------------------

    /// Current and maximum processor frequency from CallNtPowerInformation(ProcessorInformation).
    fn read_processor_power() -> Result<Vec<PROCESSOR_POWER_INFORMATION>, String> {
        let mut entries: Vec<PROCESSOR_POWER_INFORMATION> = zeroed_vec(256);
        let length = (entries.len() * size_of::<PROCESSOR_POWER_INFORMATION>()) as u32;
        // SAFETY: the output buffer is `length` bytes long; no input buffer is passed.
        let status = unsafe {
            CallNtPowerInformation(
                ProcessorInformation,
                null(),
                0,
                entries.as_mut_ptr().cast(),
                length,
            )
        };
        if status != 0 {
            return Err(nt_error(
                "CallNtPowerInformation(ProcessorInformation)",
                status,
            ));
        }
        entries.retain(|entry| entry.MaxMhz > 0);
        Ok(entries)
    }

    fn report_thermal_and_frequency(
        second: &Pass,
        power: &Result<Vec<PROCESSOR_POWER_INFORMATION>, String>,
    ) {
        println!("(f) Thermal zones and processor frequency (PDH)");
        for reading in &second.counters {
            if reading.path.contains("Thermal Zone") {
                match &reading.items {
                    Ok(items) if items.is_empty() => println!(
                        "  PDH {}: zero instances, so the source is no_sensor here",
                        reading.path
                    ),
                    Ok(items) => {
                        println!("  PDH {}: {} instances", reading.path, items.len());
                        let mut hottest: Option<f64> = None;
                        for item in items {
                            match &item.value {
                                Ok(kelvin) => {
                                    let celsius = kelvin - 273.15;
                                    hottest =
                                        Some(hottest.map_or(celsius, |best| best.max(celsius)));
                                    println!(
                                        "    {:<28} {:.2} K = {:.1} C",
                                        item.name, kelvin, celsius
                                    );
                                }
                                Err(reason) => println!("    {:<28} {reason}", item.name),
                            }
                        }
                        if let Some(value) = hottest {
                            println!("    hottest zone: {value:.1} C");
                        }
                    }
                    Err(reason) => println!("  PDH {}: FAILED, {reason}", reading.path),
                }
            }
            if reading.path.contains("% Processor Performance") {
                match &reading.items {
                    Ok(items) => {
                        for item in items {
                            match (&item.value, power) {
                                (Ok(percent), Ok(entries)) => {
                                    let max =
                                        entries.iter().map(|entry| entry.MaxMhz).max().unwrap_or(0);
                                    println!(
                                        "  PDH {} [{}]: {:.1} % of max = {:.0} MHz (max {} MHz from CallNtPowerInformation)",
                                        reading.path,
                                        item.name,
                                        percent,
                                        percent / 100.0 * f64::from(max),
                                        max
                                    );
                                }
                                (Ok(percent), Err(reason)) => println!(
                                    "  PDH {} [{}]: {:.1} %; power info FAILED, {reason}",
                                    reading.path, item.name, percent
                                ),
                                (Err(reason), _) => {
                                    println!("  PDH {} [{}]: {reason}", reading.path, item.name)
                                }
                            }
                        }
                    }
                    Err(reason) => println!("  PDH {}: FAILED, {reason}", reading.path),
                }
            }
        }
        match power {
            Err(reason) => {
                println!("  CallNtPowerInformation(ProcessorInformation): FAILED, {reason}")
            }
            Ok(entries) => {
                let current: Vec<u32> = entries.iter().map(|entry| entry.CurrentMhz).collect();
                let max = entries.iter().map(|entry| entry.MaxMhz).max().unwrap_or(0);
                println!(
                    "  CallNtPowerInformation(ProcessorInformation): OK, {} processors, max {} MHz, current MHz per processor {:?}",
                    entries.len(),
                    max,
                    current
                );
            }
        }
    }

    // ---------------------------------------------------------------------------------------------
    // (i) Latency: IcmpCreateFile and IcmpSendEcho2 (loopback and the default gateway)
    // ---------------------------------------------------------------------------------------------

    /// One echo with a 32-byte payload and a 1 s timeout, the probe settings of ADR 0006.
    fn ping(handle: HANDLE, address: u32) -> Result<(u32, u32), String> {
        let payload = [0x61u8; 32];
        let mut reply: Vec<u64> = vec![0; 128];
        let length = (reply.len() * 8) as u32;
        // SAFETY: the call is synchronous (no event, no APC routine); the reply buffer is far larger than
        // the reply header, the payload and the 8 bytes the API asks for.
        let replies = unsafe {
            IcmpSendEcho2(
                handle,
                null_mut(),
                None,
                null(),
                address,
                payload.as_ptr().cast(),
                payload.len() as u16,
                null(),
                reply.as_mut_ptr().cast(),
                length,
                1000,
            )
        };
        if replies == 0 {
            let code = last_code();
            let name = if code == IP_REQ_TIMED_OUT {
                " (IP_REQ_TIMED_OUT)"
            } else {
                ""
            };
            return Err(format!(
                "IcmpSendEcho2 failed, Win32 error {code}{name} (0x{code:08X})"
            ));
        }
        // SAFETY: at least one reply was written at the start of the buffer.
        let echo = unsafe { reply.as_ptr().cast::<ICMP_ECHO_REPLY>().read_unaligned() };
        Ok((echo.Status, echo.RoundTripTime))
    }

    fn report_latency(route: &Result<Route, String>) {
        println!("(i) Latency (IcmpSendEcho2, one echo each, 32-byte payload, 1000 ms timeout)");
        // SAFETY: IcmpCreateFile has no arguments and returns a handle that is closed below.
        let handle = unsafe { IcmpCreateFile() };
        if handle == INVALID_HANDLE_VALUE {
            println!("  IcmpCreateFile: FAILED, {}", last_error("IcmpCreateFile"));
            return;
        }
        let loopback = u32::from_ne_bytes([127, 0, 0, 1]);
        match ping(handle, loopback) {
            Ok((status, rtt)) => {
                println!("  127.0.0.1: OK, ICMP status {status}, round trip {rtt} ms")
            }
            Err(reason) => println!("  127.0.0.1: FAILED, {reason}"),
        }
        match route {
            Ok(Route {
                gateway: Some(address),
                ..
            }) => match ping(handle, *address) {
                Ok((status, rtt)) => println!(
                    "  default gateway {}: OK, ICMP status {status}, round trip {rtt} ms",
                    dotted(*address)
                ),
                Err(reason) => println!("  default gateway {}: FAILED, {reason}", dotted(*address)),
            },
            Ok(Route { gateway: None, .. }) => {
                println!("  default gateway: none (on-link route), not pinged")
            }
            Err(reason) => println!("  default gateway: unknown, {reason}"),
        }
        // SAFETY: the handle came from IcmpCreateFile and is closed once.
        unsafe { IcmpCloseHandle(handle) };
    }

    // ---------------------------------------------------------------------------------------------
    // (j) Group membership and elevation
    // ---------------------------------------------------------------------------------------------

    fn elevated() -> Result<bool, String> {
        let mut token: HANDLE = null_mut();
        // SAFETY: the pseudo-handle from GetCurrentProcess needs no close; the token is closed by OwnedHandle.
        if unsafe { OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mut token) } == 0 {
            return Err(last_error("OpenProcessToken"));
        }
        let token = OwnedHandle(token);
        let mut elevation: TOKEN_ELEVATION = zeroed();
        let mut returned = 0u32;
        let length = size_of::<TOKEN_ELEVATION>() as u32;
        // SAFETY: the buffer is one TOKEN_ELEVATION, as the length says.
        let ok = unsafe {
            GetTokenInformation(
                token.0,
                TokenElevation,
                addr_of_mut!(elevation).cast(),
                length,
                &mut returned,
            )
        };
        if ok == 0 {
            return Err(last_error("GetTokenInformation(TokenElevation)"));
        }
        Ok(elevation.TokenIsElevated != 0)
    }

    /// Checks membership of Performance Log Users (S-1-5-32-559) for the calling token. The group gates
    /// an ETW real-time session for the frame-rate source. No session is started here.
    fn performance_log_users() -> Result<bool, String> {
        let sid_text = wide("S-1-5-32-559");
        let mut sid: *mut core::ffi::c_void = null_mut();
        // SAFETY: the text is a valid wide string and the SID is released with LocalFree below.
        if unsafe { ConvertStringSidToSidW(sid_text.as_ptr(), &mut sid) } == 0 {
            return Err(last_error("ConvertStringSidToSidW"));
        }
        let mut member = 0i32;
        // SAFETY: a null token asks for the calling thread's effective token; `sid` is valid.
        let ok = unsafe { CheckTokenMembership(null_mut(), sid, &mut member) };
        let result = if ok == 0 {
            Err(last_error("CheckTokenMembership"))
        } else {
            Ok(member != 0)
        };
        // SAFETY: the SID came from ConvertStringSidToSidW, which allocates it with LocalAlloc.
        unsafe { LocalFree(sid) };
        result
    }

    // ---------------------------------------------------------------------------------------------
    // Two-pass collection
    // ---------------------------------------------------------------------------------------------

    struct CpuPass {
        totals: Result<(u64, u64, u64), String>,
        cores: Result<Vec<ProcPerf>, String>,
    }

    /// Everything read in one pass over the sources that change between two readings.
    struct Pass {
        at: Instant,
        cpu: CpuPass,
        disks: Vec<DiskPass>,
        interfaces: Result<Vec<IfRow>, String>,
        gpus: Vec<GpuPass>,
        processes: Result<Vec<ProcRow>, String>,
        collect: Result<(), String>,
        counters: Vec<PdhReading>,
    }

    fn read_pass(pdh: &Pdh, disks: &[PhysicalDisk], gpus: &[Gpu]) -> Pass {
        let at = Instant::now();
        let cpu = CpuPass {
            totals: read_system_times(),
            cores: read_processor_times(),
        };
        let disk_pass: Vec<DiskPass> = disks.iter().map(read_disk).collect();
        let interfaces = read_interfaces();
        let gpu_pass: Vec<GpuPass> = gpus.iter().map(read_gpu).collect();
        let processes = read_processes();
        let collect = pdh.collect();
        let counters = pdh.read();
        Pass {
            at,
            cpu,
            disks: disk_pass,
            interfaces,
            gpus: gpu_pass,
            processes,
            collect,
            counters,
        }
    }

    fn report_cpu(first: &Pass, second: &Pass, classes: &Result<Vec<(u8, u8)>, String>) {
        println!("(a) CPU");
        match (&first.cpu.totals, &second.cpu.totals) {
            (Ok(a), Ok(b)) => println!(
                "  GetSystemTimes: OK, total busy {:.1} % over {:.2} s (idle {} and kernel {} and user {} in 100 ns units)",
                busy_percent(*a, *b),
                second.at.duration_since(first.at).as_secs_f64(),
                b.0.saturating_sub(a.0),
                b.1.saturating_sub(a.1),
                b.2.saturating_sub(a.2)
            ),
            (Err(reason), _) | (_, Err(reason)) => println!("  GetSystemTimes: FAILED, {reason}"),
        }
        match (&first.cpu.cores, &second.cpu.cores) {
            (Ok(a), Ok(b)) => {
                let class_of = |index: usize| -> String {
                    match classes {
                        Ok(list) => list
                            .iter()
                            .find(|(logical, _)| usize::from(*logical) == index)
                            .map_or("?".to_string(), |(_, class)| class.to_string()),
                        Err(_) => "n/a".to_string(),
                    }
                };
                println!("  NtQuerySystemInformation(SystemProcessorPerformanceInformation): OK, {} logical processors", b.len());
                for (index, (old, new)) in a.iter().zip(b.iter()).enumerate() {
                    let busy = busy_percent(
                        (old.idle as u64, old.kernel as u64, old.user as u64),
                        (new.idle as u64, new.kernel as u64, new.user as u64),
                    );
                    println!(
                        "    core {index:>2}: busy {busy:6.2} %  efficiency class {}",
                        class_of(index)
                    );
                }
            }
            (Err(reason), _) | (_, Err(reason)) => {
                println!("  NtQuerySystemInformation(SystemProcessorPerformanceInformation): FAILED, {reason}")
            }
        }
        match classes {
            Ok(list) => {
                let mut distinct: Vec<u8> = list.iter().map(|(_, class)| *class).collect();
                distinct.sort_unstable();
                distinct.dedup();
                println!(
                    "  GetSystemCpuSetInformation: OK, {} logical processors, EfficiencyClass values {:?}",
                    list.len(),
                    distinct
                );
            }
            Err(reason) => println!("  GetSystemCpuSetInformation: FAILED, {reason}"),
        }
    }

    // ---------------------------------------------------------------------------------------------
    // Entry point
    // ---------------------------------------------------------------------------------------------

    pub fn run() {
        println!("Windows source probe (task T054). Read-only; no elevation, driver or setting is changed.");
        let cpus = std::thread::available_parallelism().map_or(1, |count| count.get());
        println!("logical processors reported by the runtime: {cpus}");

        let pdh = Pdh::open(&PDH_PATHS);
        let mut disk_log = Vec::new();
        let disks = open_physical_disks(&mut disk_log);
        let volumes = enumerate_volumes();
        let gpus = enumerate_gpus();
        let gpu_list: &[Gpu] = match &gpus {
            Ok(list) => list,
            Err(_) => &[],
        };

        // First pass, then about one second, then the second pass.
        let first = read_pass(&pdh, &disks, gpu_list);
        let elapsed = first.at.elapsed();
        sleep(Duration::from_secs(1).saturating_sub(elapsed));
        let second = read_pass(&pdh, &disks, gpu_list);
        let window = second.at.duration_since(first.at);

        let classes = read_efficiency_classes();
        report_cpu(&first, &second, &classes);
        report_memory();

        report_volumes(&volumes, &disk_log);
        report_disk_io(&first, &second, &disks, window);
        report_pdh_disk(&second);

        let route = best_route();
        report_network(&first, &second, window, &route);

        match &gpus {
            Ok(list) => {
                report_gpu_static(list);
                report_gpu(list, &first.gpus, &second.gpus, window);
            }
            Err(reason) => {
                println!("(e) GPU adapters: FAILED, {reason}");
            }
        }

        let power = read_processor_power();
        report_thermal_and_frequency(&second, &power);
        match &second.collect {
            Ok(()) => {}
            Err(reason) => println!("  PDH collect: FAILED, {reason}"),
        }

        let top = report_processes(&first.processes, &second.processes, window, cpus);
        if let Ok(list) = &gpus {
            let mut candidates: Vec<ProcRow> = top.iter().map(|(row, _)| row.clone()).collect();
            if let Ok(all) = &second.processes {
                for wanted in ["dwm.exe", "explorer.exe"] {
                    if let Some(row) = all.iter().find(|row| row.name.eq_ignore_ascii_case(wanted))
                    {
                        if !candidates.iter().any(|known| known.pid == row.pid) {
                            candidates.push(row.clone());
                        }
                    }
                }
            }
            per_process_gpu(list, &candidates);
        }

        report_latency(&route);
        println!("(j) Group membership and elevation");
        match elevated() {
            Ok(value) => println!("  token elevated: {value}"),
            Err(reason) => println!("  token elevation: FAILED, {reason}"),
        }
        match performance_log_users() {
            Ok(value) => println!("  Performance Log Users (S-1-5-32-559) member: {value}; no ETW session was started"),
            Err(reason) => println!("  Performance Log Users (S-1-5-32-559): FAILED, {reason}"),
        }
    }
}

#[cfg(target_os = "macos")]
mod mac {
    use std::fmt::Debug;
    use std::thread::sleep;
    use std::time::{Duration, Instant};

    use vitalis_sensors::macos::MacSampler;
    use vitalis_sensors::{Sample, Sampled, Sampler, SourceSet};

    /// The source sets that the probe reads, each with the header that names it. Each set is sampled twice,
    /// one second apart, and the call reads only the sources of its own set.
    const SETS: [(&str, SourceSet); 12] = [
        ("CPU", SourceSet::CPU),
        (
            "CPU, CPU_DETAIL, CPU_CORES, CPU_MODEL, UPTIME",
            SourceSet::CPU
                .union(SourceSet::CPU_DETAIL)
                .union(SourceSet::CPU_CORES)
                .union(SourceSet::CPU_MODEL)
                .union(SourceSet::UPTIME),
        ),
        (
            "MEMORY, MEMORY_INFO",
            SourceSet::MEMORY.union(SourceSet::MEMORY_INFO),
        ),
        (
            "DISK_SPACE, DISK_IO",
            SourceSet::DISK_SPACE.union(SourceSet::DISK_IO),
        ),
        ("NETWORK", SourceSet::NETWORK),
        (
            "NETWORK, NET_LINK",
            SourceSet::NETWORK.union(SourceSet::NET_LINK),
        ),
        (
            "GPU, GPU_VRAM, GPU_TEMP, GPU_DETAIL",
            SourceSet::GPU
                .union(SourceSet::GPU_VRAM)
                .union(SourceSet::GPU_TEMP)
                .union(SourceSet::GPU_DETAIL),
        ),
        ("THERMAL", SourceSet::THERMAL),
        ("PROCESSES", SourceSet::PROCESSES),
        // The latency target is set before the loop, so this set starts the latency probe.
        ("LATENCY", SourceSet::LATENCY),
        ("FPS", SourceSet::FPS),
        // The per-process network list opens the private NetworkStatistics manager (ADR 0007).
        ("NET_PROCESSES", SourceSet::NET_PROCESSES),
    ];

    /// The probe status of one source: `Ok`, or the reason with its ABI code.
    fn status(result: &Sampled<()>) -> String {
        match result {
            Ok(()) => "Ok".to_owned(),
            Err(reason) => format!("{reason:?} (reason {})", reason.code()),
        }
    }

    /// Prints the capability probe: one status line per source, then the GPUs and the volumes.
    fn print_probe(sampler: &mut MacSampler) {
        let probe = sampler.probe();
        println!("== probe ==");
        println!("cpu: {}", status(&probe.cpu));
        println!("memory: {}", status(&probe.memory));
        println!("disk: {}", status(&probe.disk));
        println!("network: {}", status(&probe.network));
        println!("gpu: {}", status(&probe.gpu));
        println!("thermal: {}", status(&probe.thermal));
        println!("processes: {}", status(&probe.processes));
        println!("latency: {}", status(&probe.latency));
        println!("fps: {}", status(&probe.fps));
        println!(
            "frame rate permission: {}",
            status(&probe.frame_rate_permission)
        );
        println!("gpus ({}): {:#?}", probe.gpus.len(), probe.gpus);
        println!("volumes ({}): {:#?}", probe.volumes.len(), probe.volumes);
    }

    /// One field of a `Sample`, pretty-printed (an `Err` shows its reason), or `not read` when it is `None`.
    fn show<T: Debug>(field: &Option<Sampled<T>>) -> String {
        match field {
            Some(value) => format!("{value:#?}"),
            None => "not read".to_owned(),
        }
    }

    /// Prints each field of `sample` that a flag in `wanted` asked for. A field that two flags fill (CPU and
    /// CPU_DETAIL fill `cpu`) is printed once.
    fn print_readings(sample: &Sample, wanted: SourceSet) {
        let fields: [(&str, &[SourceSet], String); 15] = [
            (
                "cpu",
                &[SourceSet::CPU, SourceSet::CPU_DETAIL],
                show(&sample.cpu),
            ),
            (
                "cpu_cores",
                &[SourceSet::CPU_CORES],
                show(&sample.cpu_cores),
            ),
            (
                "cpu_model",
                &[SourceSet::CPU_MODEL],
                show(&sample.cpu_model),
            ),
            (
                "uptime_seconds",
                &[SourceSet::UPTIME],
                show(&sample.uptime_seconds),
            ),
            ("memory", &[SourceSet::MEMORY], show(&sample.memory)),
            (
                "memory_info",
                &[SourceSet::MEMORY_INFO],
                show(&sample.memory_info),
            ),
            (
                "disk",
                &[SourceSet::DISK_SPACE, SourceSet::DISK_IO],
                show(&sample.disk),
            ),
            ("network", &[SourceSet::NETWORK], show(&sample.network)),
            ("net_link", &[SourceSet::NET_LINK], show(&sample.net_link)),
            (
                "gpu",
                &[
                    SourceSet::GPU,
                    SourceSet::GPU_VRAM,
                    SourceSet::GPU_TEMP,
                    SourceSet::GPU_DETAIL,
                ],
                show(&sample.gpu),
            ),
            ("thermal", &[SourceSet::THERMAL], show(&sample.thermal)),
            (
                "processes",
                &[SourceSet::PROCESSES],
                show(&sample.processes),
            ),
            ("latency", &[SourceSet::LATENCY], show(&sample.latency)),
            ("fps", &[SourceSet::FPS], show(&sample.fps)),
            (
                "net_processes",
                &[SourceSet::NET_PROCESSES],
                show(&sample.net_processes),
            ),
        ];
        for (name, flags, text) in fields {
            if flags.iter().any(|&flag| wanted.contains(flag)) {
                println!("{name}: {text}");
            }
        }
    }

    /// Calls `sample` for `wanted` and returns the sample with the time that the call took.
    fn timed_sample(
        sampler: &mut MacSampler,
        wanted: SourceSet,
        start: Instant,
    ) -> (Sample, Duration) {
        let now_ms = u64::try_from(start.elapsed().as_millis()).unwrap_or(u64::MAX);
        let began = Instant::now();
        let sample = sampler.sample(wanted, SourceSet::empty(), now_ms);
        (sample, began.elapsed())
    }

    pub fn run() {
        println!("macOS source probe (task T126). Read-only; no elevation, driver or setting is changed.");
        let start = Instant::now();
        let mut sampler = MacSampler::new();
        // The latency host is set before the probe is read, so that the status shows the target that LATENCY uses.
        sampler.set_latency_target("gateway");

        print_probe(&mut sampler);

        for (header, wanted) in SETS {
            println!();
            println!("== {header} ==");

            let (first, took) = timed_sample(&mut sampler, wanted, start);
            println!("first sample: {:.2} ms", took.as_secs_f64() * 1000.0);
            print_readings(&first, wanted);

            // The counter sources need an interval, so the second sample is taken one second later.
            sleep(Duration::from_secs(1));
            let (second, took) = timed_sample(&mut sampler, wanted, start);
            println!("second sample: {:.2} ms", took.as_secs_f64() * 1000.0);
            print_readings(&second, wanted);
        }
    }
}
