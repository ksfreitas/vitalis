//! One-off elevated hardware spike.
//!
//! It serves specs/archived/windows-temperature-fans-power, plan tasks T004 and T006. The tool is not part of
//! the product: the release scripts do not build it and no build ships it. It runs the commands of a
//! script file, one per line, and appends each result to an output file and to stdout.
//!
//! Usage: `cargo run -p vitalis-sensors --example sensors_spike -- <script.txt> <out.txt>`
//!
//! Script commands. Blank lines and lines starting with `#` are ignored.
//!
//! - `cpuid`: the vendor string, and the family, model and stepping of the processor (x86_64 only).
//! - `elevated`: whether the process token is elevated.
//! - `open`: open `\\?\GLOBALROOT\Device\PawnIO`. Any earlier handle is closed first.
//! - `load <path>`: send the bytes of a `.bin` file to the driver with IOCTL 0xA1B22084.
//! - `exec <function> [args]`: call a driver function with IOCTL 0xA1B22104.
//! - `ioctl <hex code> <function> [args]`: the same call with another IOCTL code.
//! - `taskuser`: print whether the `\Vitalis\Vitalis` scheduled task exists. The user name and the SID are not printed.
//!
//! Arguments of `exec` and `ioctl` are decimal, `0x` hexadecimal or negative decimal (two's complement).
//! Errors are printed as lines and the script goes on, so bad input never panics.
//!
//! This is a one-off elevated spike. The tool issues no hardware writes of its own: it runs only what the
//! script says. A script for this spike may contain only read functions and the select and index writes
//! listed in `specs/archived/windows-temperature-fans-power/contracts.md`. Nothing else goes to the driver.

#[cfg(windows)]
fn main() -> std::process::ExitCode {
    imp::run()
}

#[cfg(not(windows))]
fn main() {
    println!("Windows only");
}

#[cfg(windows)]
mod imp {
    use std::ffi::{c_void, OsStr};
    use std::fs::{File, OpenOptions};
    use std::io::Write;
    use std::mem::size_of;
    use std::os::windows::ffi::OsStrExt;
    use std::path::{Path, PathBuf};
    use std::process::{Command, ExitCode};
    use std::ptr::{null, null_mut};

    use windows_sys::Win32::Foundation::{
        CloseHandle, GetLastError, GENERIC_READ, GENERIC_WRITE, HANDLE, INVALID_HANDLE_VALUE,
    };
    use windows_sys::Win32::Security::{
        GetTokenInformation, TokenElevation, TOKEN_ELEVATION, TOKEN_QUERY,
    };
    use windows_sys::Win32::Storage::FileSystem::{
        CreateFileW, FILE_SHARE_READ, FILE_SHARE_WRITE, OPEN_EXISTING,
    };
    use windows_sys::Win32::System::Threading::{GetCurrentProcess, OpenProcessToken};
    use windows_sys::Win32::System::IO::DeviceIoControl;

    /// IOCTL code that loads a driver blob.
    const IOCTL_LOAD: u32 = 0xA1B22084;
    /// IOCTL code that calls a named driver function.
    const IOCTL_EXEC: u32 = 0xA1B22104;
    /// Device path of the PawnIO driver, in the form CreateFileW needs.
    const DEVICE_PATH: &str = r"\\?\GLOBALROOT\Device\PawnIO";
    /// Size of the NUL-padded function name at the start of an exec input buffer.
    const NAME_BYTES: usize = 32;
    /// Most u64 values that one exec call returns.
    const RESULT_SLOTS: usize = 16;

    /// Runs the script in the first argument and appends the results to the file in the second.
    pub fn run() -> ExitCode {
        let mut args = std::env::args_os().skip(1);
        let (Some(script_arg), Some(out_arg)) = (args.next(), args.next()) else {
            eprintln!("usage: sensors_spike <script.txt> <out.txt>");
            return ExitCode::from(2);
        };
        let script_path = PathBuf::from(script_arg);
        let out_path = PathBuf::from(out_arg);
        let mut out = match Output::create(&out_path) {
            Ok(out) => out,
            Err(err) => {
                eprintln!("cannot open the output file {}: {err}", out_path.display());
                return ExitCode::FAILURE;
            }
        };
        let script = match read_script(&script_path) {
            Ok(text) => text,
            Err(err) => {
                out.line(format!("error: {err}"));
                return ExitCode::FAILURE;
            }
        };

        let mut session = Session::default();
        for (index, raw) in script.lines().enumerate() {
            let line = raw.trim();
            if line.is_empty() || line.starts_with('#') {
                continue;
            }
            out.line(format!("> {line}"));
            let mut words = line.split_whitespace();
            let command = words.next().unwrap_or_default();
            let rest: Vec<&str> = words.collect();
            match command {
                "cpuid" => cpuid_report(&mut out),
                "elevated" => elevated_report(&mut out),
                "open" => session.open(&mut out),
                "load" => session.load(&mut out, line[command.len()..].trim()),
                "exec" => session.call(&mut out, IOCTL_EXEC, None, &rest),
                other if other.starts_with("exec#") => {
                    match other["exec#".len()..].parse::<usize>() {
                        Ok(cells) => session.call(&mut out, IOCTL_EXEC, Some(cells), &rest),
                        Err(_) => {
                            out.line(format!("line {}: bad cell count in {other}", index + 1))
                        }
                    }
                }
                "ioctl" => match rest.split_first() {
                    None => out.line("ioctl: missing IOCTL code and function name"),
                    Some((code, call_args)) => match parse_ioctl(code) {
                        Ok(code) => session.call(&mut out, code, None, call_args),
                        Err(err) => out.line(format!("ioctl: {err}")),
                    },
                },
                "taskuser" => task_user(&mut out),
                other => out.line(format!("line {}: unknown command {other}", index + 1)),
            }
        }
        ExitCode::SUCCESS
    }

    /// Prints lines to stdout and appends them to the output file.
    struct Output {
        file: File,
    }

    impl Output {
        fn create(path: &Path) -> std::io::Result<Self> {
            let file = OpenOptions::new().create(true).append(true).open(path)?;
            Ok(Self { file })
        }

        fn line(&mut self, text: impl AsRef<str>) {
            let text = text.as_ref();
            let mut stdout = std::io::stdout();
            let _ = writeln!(stdout, "{text}");
            if let Err(err) = writeln!(self.file, "{text}") {
                let mut stderr = std::io::stderr();
                let _ = writeln!(stderr, "output file write failed: {err}");
            }
        }
    }

    /// The driver handle of the spike. The handle is closed on drop.
    #[derive(Default)]
    struct Session {
        handle: Option<HANDLE>,
    }

    impl Session {
        /// Opens the PawnIO device. Any earlier handle is closed first.
        fn open(&mut self, out: &mut Output) {
            self.close();
            let path: Vec<u16> = OsStr::new(DEVICE_PATH)
                .encode_wide()
                .chain(std::iter::once(0))
                .collect();
            // SAFETY: `path` is NUL-terminated and lives for the whole call. The null security
            // attributes and the null template are valid for OPEN_EXISTING, and the flags are zero.
            let handle = unsafe {
                CreateFileW(
                    path.as_ptr(),
                    GENERIC_READ | GENERIC_WRITE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE,
                    null(),
                    OPEN_EXISTING,
                    0,
                    null_mut(),
                )
            };
            if handle == INVALID_HANDLE_VALUE {
                let err = last_error();
                out.line(format!("open: {}", win32_error(err)));
            } else {
                self.handle = Some(handle);
                out.line("open: OK");
            }
        }

        /// Closes the handle if there is one.
        fn close(&mut self) {
            if let Some(handle) = self.handle.take() {
                // SAFETY: the handle came from a successful CreateFileW, and taking it out of `self`
                // makes sure that it is closed only once.
                unsafe { CloseHandle(handle) };
            }
        }

        /// Sends the bytes of a driver blob with the load IOCTL code.
        fn load(&self, out: &mut Output, path: &str) {
            if path.is_empty() {
                out.line("load: missing file path");
                return;
            }
            let blob = match std::fs::read(path) {
                Ok(blob) => blob,
                Err(err) => {
                    out.line(format!("load {path}: cannot read the file: {err}"));
                    return;
                }
            };
            out.line(format!("load {path}: {} bytes", blob.len()));
            let Some(handle) = self.handle else {
                out.line("load: no open handle, run open first");
                return;
            };
            match control(handle, IOCTL_LOAD, &blob, &mut []) {
                Ok(_) => out.line(format!("load {path}: OK")),
                Err(err) => out.line(format!("load {path}: {err}")),
            }
        }

        /// Calls a driver function with the given IOCTL code and prints the values it returns.
        fn call(&self, out: &mut Output, code: u32, cell_limit: Option<usize>, tokens: &[&str]) {
            let label = tokens.join(" ");
            let Some((name, args)) = tokens.split_first() else {
                out.line("exec: missing function name");
                return;
            };
            let Some(handle) = self.handle else {
                out.line(format!("{label} -> no open handle, run open first"));
                return;
            };
            if !name.bytes().all(|byte| byte.is_ascii_graphic()) || name.len() >= NAME_BYTES {
                out.line(format!(
                    "{label} -> name must be ASCII, under {NAME_BYTES} bytes"
                ));
                return;
            }
            // The input is the name, NUL-padded to NAME_BYTES, then each argument as a u64.
            let mut input = vec![0u8; NAME_BYTES];
            input[..name.len()].copy_from_slice(name.as_bytes());
            for &arg in args {
                match parse_u64(arg) {
                    Ok(value) => input.extend_from_slice(&value.to_le_bytes()),
                    Err(err) => {
                        out.line(format!("{label} -> {err}"));
                        return;
                    }
                }
            }
            let mut results = [0u64; RESULT_SLOTS];
            // `exec#N name ...` offers the driver only N output cells: some functions (the SMBus transfer)
            // refuse an output buffer larger than their own limit.
            let cells = cell_limit.unwrap_or(RESULT_SLOTS).min(RESULT_SLOTS);
            match control(handle, code, &input, &mut results[..cells]) {
                Err(err) => out.line(format!("{label} -> {err}")),
                Ok(returned) => {
                    let count = (returned / 8).min(cells);
                    let hex: Vec<String> = results[..count]
                        .iter()
                        .map(|value| format!("{value:#x}"))
                        .collect();
                    out.line(format!("{label} -> [{}]", hex.join(", ")));
                }
            }
        }
    }

    impl Drop for Session {
        fn drop(&mut self) {
            self.close();
        }
    }

    /// Sends one control code and returns the number of bytes the driver wrote, or the Win32 error text.
    fn control(
        handle: HANDLE,
        code: u32,
        input: &[u8],
        output: &mut [u64],
    ) -> Result<usize, String> {
        let Ok(input_len) = u32::try_from(input.len()) else {
            return Err("the input is larger than 4 GiB".to_owned());
        };
        let Ok(output_len) = u32::try_from(std::mem::size_of_val(output)) else {
            return Err("the output buffer is too large".to_owned());
        };
        let mut returned: u32 = 0;
        // SAFETY: `input` is readable for `input_len` bytes and `output` is writable for `output_len`
        // bytes for the whole call. `returned` is a valid u32 pointer, and the null overlapped
        // pointer makes the call synchronous.
        let ok = unsafe {
            DeviceIoControl(
                handle,
                code,
                input.as_ptr().cast(),
                input_len,
                output.as_mut_ptr().cast(),
                output_len,
                &mut returned,
                null_mut(),
            )
        };
        if ok == 0 {
            let err = last_error();
            return Err(win32_error(err));
        }
        Ok(returned as usize)
    }

    /// Reads the calling thread's last Win32 error code.
    fn last_error() -> u32 {
        // SAFETY: GetLastError only reads the last-error value of the calling thread.
        unsafe { GetLastError() }
    }

    /// Text of a Win32 error code, as the spike prints it.
    fn win32_error(code: u32) -> String {
        format!("error {code} (0x{code:X})")
    }

    /// Reads the script and returns its text without a byte order mark.
    fn read_script(path: &Path) -> Result<String, String> {
        let bytes = std::fs::read(path)
            .map_err(|err| format!("cannot read the script {}: {err}", path.display()))?;
        let text = decode_text(&bytes);
        Ok(text.trim_start_matches('\u{feff}').to_owned())
    }

    /// Decodes a text file or a command output. UTF-16 is recognised by a byte order mark, or by the
    /// NUL byte that follows the first ASCII character. Anything else is read as UTF-8.
    fn decode_text(bytes: &[u8]) -> String {
        if let Some(body) = bytes.strip_prefix(b"\xFF\xFE") {
            return utf16_text(body);
        }
        if bytes.len() >= 2 && bytes[1] == 0 {
            return utf16_text(bytes);
        }
        String::from_utf8_lossy(bytes).into_owned()
    }

    fn utf16_text(bytes: &[u8]) -> String {
        let units: Vec<u16> = bytes
            .chunks_exact(2)
            .map(|pair| u16::from_le_bytes([pair[0], pair[1]]))
            .collect();
        String::from_utf16_lossy(&units)
    }

    /// Strips a `0x` or `0X` prefix, when there is one.
    fn hex_digits(token: &str) -> Option<&str> {
        token.strip_prefix("0x").or(token.strip_prefix("0X"))
    }

    /// Parses one exec argument: decimal, `0x` hexadecimal, or negative decimal as two's complement.
    fn parse_u64(token: &str) -> Result<u64, String> {
        let parsed = match hex_digits(token) {
            Some(hex) => u64::from_str_radix(hex, 16),
            None if token.starts_with('-') => token.parse::<i64>().map(|value| value as u64),
            None => token.parse::<u64>(),
        };
        parsed.map_err(|err| format!("bad number {token}: {err}"))
    }

    /// Parses the IOCTL code of the `ioctl` command: hexadecimal, with or without the `0x` prefix.
    fn parse_ioctl(token: &str) -> Result<u32, String> {
        let digits = hex_digits(token).unwrap_or(token);
        u32::from_str_radix(digits, 16).map_err(|err| format!("bad IOCTL code {token}: {err}"))
    }

    /// Returns whether the process token is elevated, or the Win32 error code.
    fn is_elevated() -> Result<bool, u32> {
        let mut token: HANDLE = null_mut();
        // SAFETY: GetCurrentProcess returns a pseudo-handle that needs no closing.
        let process = unsafe { GetCurrentProcess() };
        // SAFETY: `token` is a valid out pointer, and the access mask asks for query rights only.
        if unsafe { OpenProcessToken(process, TOKEN_QUERY, &mut token) } == 0 {
            return Err(last_error());
        }
        let mut elevation = TOKEN_ELEVATION { TokenIsElevated: 0 };
        let mut returned: u32 = 0;
        // SAFETY: the buffer is one TOKEN_ELEVATION and its size is passed. `returned` is a valid u32
        // pointer, and `token` is the open token from above.
        let ok = unsafe {
            GetTokenInformation(
                token,
                TokenElevation,
                (&mut elevation as *mut TOKEN_ELEVATION).cast::<c_void>(),
                size_of::<TOKEN_ELEVATION>() as u32,
                &mut returned,
            )
        };
        let result = if ok == 0 {
            Err(last_error())
        } else {
            Ok(elevation.TokenIsElevated != 0)
        };
        // SAFETY: `token` came from a successful OpenProcessToken and is closed exactly once, here.
        unsafe { CloseHandle(token) };
        result
    }

    fn elevated_report(out: &mut Output) {
        match is_elevated() {
            Ok(true) => out.line("elevated: yes"),
            Ok(false) => out.line("elevated: no"),
            Err(code) => out.line(format!("elevated: {}", win32_error(code))),
        }
    }

    /// Prints the vendor string, then the family, model and stepping of the processor.
    #[cfg(target_arch = "x86_64")]
    fn cpuid_report(out: &mut Output) {
        use core::arch::x86_64::__cpuid;

        let leaf0 = __cpuid(0);
        let vendor_bytes: Vec<u8> = [leaf0.ebx, leaf0.edx, leaf0.ecx]
            .iter()
            .flat_map(|word| word.to_le_bytes())
            .collect();
        let vendor = String::from_utf8_lossy(&vendor_bytes).into_owned();
        out.line(format!("cpuid vendor: {vendor}"));

        let eax = __cpuid(1).eax;
        let stepping = eax & 0xF;
        let base_model = (eax >> 4) & 0xF;
        let base_family = (eax >> 8) & 0xF;
        let ext_model = (eax >> 16) & 0xF;
        let ext_family = (eax >> 20) & 0xFF;
        // The extended family applies to base family 0xF. The extended model applies to 0x6 and 0xF.
        let family = if base_family == 0xF {
            base_family + ext_family
        } else {
            base_family
        };
        let model = if base_family == 0x6 || base_family == 0xF {
            (ext_model << 4) | base_model
        } else {
            base_model
        };
        out.line(format!(
            "cpuid family {family:#x} model {model:#x} stepping {stepping:#x}"
        ));
        out.line(format!("cpuid leaf 1 eax {eax:#010x}"));
    }

    /// The CPUID report needs an x86_64 processor.
    #[cfg(not(target_arch = "x86_64"))]
    fn cpuid_report(out: &mut Output) {
        out.line("cpuid: x86_64 only");
    }

    /// Prints whether the Vitalis scheduled task exists. The user name and the SID are not printed.
    fn task_user(out: &mut Output) {
        let result = Command::new("schtasks")
            .args(["/Query", "/TN", r"\Vitalis\Vitalis"])
            .output();
        match result {
            Ok(result) if result.status.success() => out.line("taskuser: the task exists"),
            Ok(result) => {
                let code = result.status.code();
                out.line(format!(
                    "taskuser: the task does not exist (schtasks exit code {code:?})"
                ));
            }
            Err(err) => out.line(format!("taskuser: cannot run schtasks: {err}")),
        }
    }
}
