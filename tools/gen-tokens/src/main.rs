//! Command-line entry point for `gen-tokens`.

use std::path::PathBuf;
use std::process::ExitCode;

use gen_tokens::{build_outputs, check_outputs, write_outputs};

const USAGE: &str = "usage: gen-tokens [--root <repo-root>] [--check]";

/// Parsed command-line options.
struct Options {
    root: PathBuf,
    check: bool,
}

fn parse_args(mut args: impl Iterator<Item = String>) -> Result<Options, String> {
    let mut options = Options {
        root: PathBuf::from("."),
        check: false,
    };
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--root" => {
                let value = args
                    .next()
                    .ok_or_else(|| format!("--root needs a path\n{USAGE}"))?;
                options.root = PathBuf::from(value);
            }
            "--check" => options.check = true,
            other => return Err(format!("unknown argument '{other}'\n{USAGE}")),
        }
    }
    Ok(options)
}

fn main() -> ExitCode {
    let options = match parse_args(std::env::args().skip(1)) {
        Ok(options) => options,
        Err(message) => {
            eprintln!("gen-tokens: {message}");
            return ExitCode::from(2);
        }
    };
    let result = build_outputs(&options.root).and_then(|files| {
        if options.check {
            check_outputs(&files)
        } else {
            write_outputs(&files)
        }
    });
    match result {
        Ok(()) => ExitCode::SUCCESS,
        Err(message) => {
            eprintln!("gen-tokens: {message}");
            ExitCode::FAILURE
        }
    }
}
