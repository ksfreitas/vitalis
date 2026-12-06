//! Panel state and details for the open panel window (`vt_set_panel`, `vt_panel_details`).
//!
//! Until the module panels land, [`details_json`] gives only the envelope with the open module.

use serde_json::json;

use crate::engine::Core;

/// The `vt_panel_details` JSON: `{"module": "<open module or null>"}`. The panel keys (`hero`,
/// `subtitle`, `numbers`, `processes`) are added with the module panels.
pub fn details_json(core: &Core) -> String {
    json!({ "module": core.open_panel().map(|module| module.as_str()) }).to_string()
}
