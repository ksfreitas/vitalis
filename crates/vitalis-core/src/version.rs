//! Crate version exposed to the shells and the C ABI.

/// Version string of this crate, taken from `CARGO_PKG_VERSION` at build time.
pub const VERSION: &str = env!("CARGO_PKG_VERSION");
