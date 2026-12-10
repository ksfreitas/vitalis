//! Platform-free core of Vitalis: settings, catalog, planner, history and the C ABI.

pub mod background;
pub mod capabilities;
pub mod catalog;
pub mod diagnostics;
pub mod engine;
pub mod ffi;
pub mod format;
pub mod frame;
pub mod history;
pub mod history_rows;
pub mod net;
pub mod panel;
pub mod planner;
pub mod settings;
pub mod state;
pub mod strict_json;
pub mod totals;
pub mod version;

pub use engine::{Activity, Core, CoreError, CoreOptions, Os, Role};
