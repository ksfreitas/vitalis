//! Header-versus-ABI contract test for `include/vitalis_core.h`.
//!
//! Each exported `vt_*` function is pinned by an explicitly typed function-pointer binding, so a
//! signature change in `ffi.rs` fails to compile here. The header is read as text and compared with
//! that table, and `ffi.rs` is scanned so that an exported function without a table entry, or
//! without `#[no_mangle]`, also fails. The structs are checked field by field (C type, name, Rust type, `offset_of!`), and every
//! enum and `#define` constant is compared with its Rust counterpart. Only the public `vitalis_core`
//! surface is used.

use std::collections::{BTreeMap, BTreeSet};
use std::ffi::c_char;
use std::mem::{offset_of, size_of};

use vitalis_core::catalog::{Reason, State, Unit};
use vitalis_core::ffi::{self, VtActivity, VtBuffer, VtCore, VtStatus};
use vitalis_core::frame::{
    VtFrame, VtReading, VT_FRAME_CAPABILITIES_CHANGED, VT_FRAME_STATE_DIRTY,
};
use vitalis_core::history::query::FLAG_STATS;

const HEADER: &str = include_str!("../../../include/vitalis_core.h");
const FFI_SOURCE: &str = include_str!("../src/ffi.rs");

/// One exported C function: its name, its canonical C prototype (parameter names removed) and
/// the address of the Rust function, taken through an explicitly typed binding.
struct Export {
    name: &'static str,
    prototype: &'static str,
    address: usize,
}

/// Every `vt_*` function of the header. The typed bindings fix each Rust signature at compile time,
/// so a drift in `ffi.rs` fails to compile here.
fn exports() -> Vec<Export> {
    let abi_version: extern "C" fn() -> u32 = ffi::vt_abi_version;
    let core_version: extern "C" fn() -> *const c_char = ffi::vt_core_version;
    let create: unsafe extern "C" fn(*const c_char, *mut *mut VtCore) -> VtStatus = ffi::vt_create;
    let destroy: unsafe extern "C" fn(*mut VtCore) = ffi::vt_destroy;
    let tick: unsafe extern "C" fn(*mut VtCore, u64, i64, i32, *mut *const VtFrame) -> VtStatus =
        ffi::vt_tick;
    let set_activity: unsafe extern "C" fn(*mut VtCore, VtActivity) -> VtStatus =
        ffi::vt_set_activity;
    let set_panel: unsafe extern "C" fn(*mut VtCore, *const c_char) -> VtStatus = ffi::vt_set_panel;
    let set_locale: unsafe extern "C" fn(*mut VtCore, *const c_char, *const c_char) -> VtStatus =
        ffi::vt_set_locale;
    let layout: unsafe extern "C" fn(*mut VtCore, *mut VtBuffer) -> VtStatus = ffi::vt_layout;
    let panel_details: unsafe extern "C" fn(*mut VtCore, *mut VtBuffer) -> VtStatus =
        ffi::vt_panel_details;
    let history_query: unsafe extern "C" fn(
        *mut VtCore,
        *const c_char,
        u32,
        u32,
        *mut VtBuffer,
    ) -> VtStatus = ffi::vt_history_query;
    let capabilities: unsafe extern "C" fn(*mut VtCore, *mut VtBuffer) -> VtStatus =
        ffi::vt_capabilities;
    let settings_get: unsafe extern "C" fn(*mut VtCore, *mut VtBuffer) -> VtStatus =
        ffi::vt_settings_get;
    let settings_update: unsafe extern "C" fn(
        *mut VtCore,
        *const c_char,
        *mut VtBuffer,
    ) -> VtStatus = ffi::vt_settings_update;
    let settings_reload: unsafe extern "C" fn(*mut VtCore) -> VtStatus = ffi::vt_settings_reload;
    let update_request: unsafe extern "C" fn(*mut VtCore, *mut VtBuffer) -> VtStatus =
        ffi::vt_update_request;
    let update_evaluate: unsafe extern "C" fn(
        *mut VtCore,
        u16,
        *const u8,
        usize,
        i64,
        *mut VtBuffer,
    ) -> VtStatus = ffi::vt_update_evaluate;
    let first_run_hint: unsafe extern "C" fn(*mut VtCore, *mut u8) -> VtStatus =
        ffi::vt_take_first_run_hint;
    let diagnostics_drain: unsafe extern "C" fn(*mut VtCore, *mut VtBuffer) -> VtStatus =
        ffi::vt_diagnostics_drain;
    let buffer_free: unsafe extern "C" fn(*mut VtBuffer) = ffi::vt_buffer_free;
    vec![
        Export {
            name: "vt_abi_version",
            prototype: "uint32_t vt_abi_version(void)",
            address: abi_version as usize,
        },
        Export {
            name: "vt_core_version",
            prototype: "const char * vt_core_version(void)",
            address: core_version as usize,
        },
        Export {
            name: "vt_create",
            prototype: "VtStatus vt_create(const char *, VtCore **)",
            address: create as usize,
        },
        Export {
            name: "vt_destroy",
            prototype: "void vt_destroy(VtCore *)",
            address: destroy as usize,
        },
        Export {
            name: "vt_tick",
            prototype: "VtStatus vt_tick(VtCore *, uint64_t, int64_t, int32_t, const VtFrame **)",
            address: tick as usize,
        },
        Export {
            name: "vt_set_activity",
            prototype: "VtStatus vt_set_activity(VtCore *, VtActivity)",
            address: set_activity as usize,
        },
        Export {
            name: "vt_set_panel",
            prototype: "VtStatus vt_set_panel(VtCore *, const char *)",
            address: set_panel as usize,
        },
        Export {
            name: "vt_set_locale",
            prototype: "VtStatus vt_set_locale(VtCore *, const char *, const char *)",
            address: set_locale as usize,
        },
        Export {
            name: "vt_layout",
            prototype: "VtStatus vt_layout(VtCore *, VtBuffer *)",
            address: layout as usize,
        },
        Export {
            name: "vt_panel_details",
            prototype: "VtStatus vt_panel_details(VtCore *, VtBuffer *)",
            address: panel_details as usize,
        },
        Export {
            name: "vt_history_query",
            prototype: "VtStatus vt_history_query(VtCore *, const char *, uint32_t, uint32_t, VtBuffer *)",
            address: history_query as usize,
        },
        Export {
            name: "vt_capabilities",
            prototype: "VtStatus vt_capabilities(VtCore *, VtBuffer *)",
            address: capabilities as usize,
        },
        Export {
            name: "vt_settings_get",
            prototype: "VtStatus vt_settings_get(VtCore *, VtBuffer *)",
            address: settings_get as usize,
        },
        Export {
            name: "vt_settings_update",
            prototype: "VtStatus vt_settings_update(VtCore *, const char *, VtBuffer *)",
            address: settings_update as usize,
        },
        Export {
            name: "vt_settings_reload",
            prototype: "VtStatus vt_settings_reload(VtCore *)",
            address: settings_reload as usize,
        },
        Export {
            name: "vt_update_request",
            prototype: "VtStatus vt_update_request(VtCore *, VtBuffer *)",
            address: update_request as usize,
        },
        Export {
            name: "vt_update_evaluate",
            prototype: "VtStatus vt_update_evaluate(VtCore *, uint16_t, const uint8_t *, size_t, int64_t, VtBuffer *)",
            address: update_evaluate as usize,
        },
        Export {
            name: "vt_take_first_run_hint",
            prototype: "VtStatus vt_take_first_run_hint(VtCore *, uint8_t *)",
            address: first_run_hint as usize,
        },
        Export {
            name: "vt_diagnostics_drain",
            prototype: "VtStatus vt_diagnostics_drain(VtCore *, VtBuffer *)",
            address: diagnostics_drain as usize,
        },
        Export {
            name: "vt_buffer_free",
            prototype: "void vt_buffer_free(VtBuffer *)",
            address: buffer_free as usize,
        },
    ]
}

/// What the test reads from a header: function prototypes by name, constant values, struct
/// fields (C type and field name, in declaration order) and typedef names that are incomplete.
#[derive(Default)]
struct Header {
    functions: BTreeMap<String, String>,
    constants: BTreeMap<String, i64>,
    structs: BTreeMap<String, Vec<(String, String)>>,
    opaque: BTreeSet<String>,
}

/// Parses header text. Block and line comments and the `extern "C"` C++ guard are removed first,
/// then `#define` integers are recorded and the remaining code is split into top-level statements.
fn parse_header(text: &str) -> Header {
    let mut header = Header::default();
    let mut code = String::new();
    let mut in_cplusplus_guard = false;
    for raw_line in strip_block_comments(text).lines() {
        let before_comment = match raw_line.find("//") {
            Some(index) => &raw_line[..index],
            None => raw_line,
        };
        let line = before_comment.trim();
        if in_cplusplus_guard {
            in_cplusplus_guard = !line.starts_with("#endif");
        } else if line.starts_with("#ifdef __cplusplus") {
            in_cplusplus_guard = true;
        } else if let Some(directive) = line.strip_prefix("#define ") {
            record_define(directive, &mut header.constants);
        } else if !line.starts_with('#') {
            code.push_str(line);
            code.push('\n');
        }
    }
    for statement in split_statements(&code) {
        if let Some(declaration) = statement.strip_prefix("typedef ") {
            parse_typedef(declaration, &mut header);
        } else if let Some(body) = statement.strip_prefix("enum ") {
            parse_enum(body, &mut header.constants);
        } else if statement.contains('(') {
            let (name, prototype) = canonical_prototype(&statement);
            header.functions.insert(name, prototype);
        }
    }
    header
}

fn strip_block_comments(text: &str) -> String {
    let mut stripped = String::with_capacity(text.len());
    let mut rest = text;
    while let Some(start) = rest.find("/*") {
        stripped.push_str(&rest[..start]);
        rest = match rest[start..].find("*/") {
            Some(end) => &rest[start + end + 2..],
            None => "",
        };
    }
    stripped.push_str(rest);
    stripped
}

/// Records `NAME value` from a `#define` body when the value is an integer, ignoring a `u` suffix.
fn record_define(directive: &str, constants: &mut BTreeMap<String, i64>) {
    let parts: Vec<&str> = directive.split_whitespace().collect();
    let [name, value] = parts.as_slice() else {
        return;
    };
    let Ok(number) = value.trim_end_matches(['u', 'U']).parse::<i64>() else {
        return;
    };
    constants.insert(name.to_string(), number);
}

/// Splits code on `;` outside braces and normalizes the whitespace of each statement.
fn split_statements(code: &str) -> Vec<String> {
    let mut statements = Vec::new();
    let mut current = String::new();
    let mut depth = 0_i32;
    for ch in code.chars() {
        match ch {
            '{' => depth += 1,
            '}' => depth -= 1,
            ';' if depth == 0 => {
                statements.push(std::mem::take(&mut current));
                continue;
            }
            _ => {}
        }
        current.push(ch);
    }
    statements.push(current);
    statements
        .iter()
        .map(|statement| statement.split_whitespace().collect::<Vec<_>>().join(" "))
        .filter(|statement| !statement.is_empty())
        .collect()
}

/// Handles `struct Tag { fields } Alias` (recorded under the alias), the incomplete form
/// `struct Tag Tag`, and `enum Tag { NAME = value, ... } Alias`. Other typedefs, such as the callback
/// typedef, are ignored.
fn parse_typedef(declaration: &str, header: &mut Header) {
    if let Some(definition) = declaration.strip_prefix("enum ") {
        if let Some((_, after_brace)) = definition.split_once('{') {
            let (body, _alias) = after_brace
                .rsplit_once('}')
                .expect("an enum typedef closes its body");
            parse_enum(body, &mut header.constants);
        }
        return;
    }
    let Some(definition) = declaration.strip_prefix("struct ") else {
        return;
    };
    match definition.split_once('{') {
        Some((_, after_brace)) => {
            let (body, alias) = after_brace
                .rsplit_once('}')
                .expect("a struct typedef closes its body");
            let fields: Vec<(String, String)> = body
                .split(';')
                .map(str::trim)
                .filter(|field| !field.is_empty())
                .map(split_field)
                .collect();
            header.structs.insert(alias.trim().to_string(), fields);
        }
        None => {
            let words: Vec<&str> = definition.split_whitespace().collect();
            if words.len() == 2 && words[0] == words[1] {
                header.opaque.insert(words[1].to_string());
            }
        }
    }
}

/// Parses `NAME = value` entries of an enum body (with or without the braces).
fn parse_enum(body: &str, constants: &mut BTreeMap<String, i64>) {
    let inner = body.trim().trim_start_matches('{').trim_end_matches('}');
    for entry in inner
        .split(',')
        .map(str::trim)
        .filter(|entry| !entry.is_empty())
    {
        let (name, value) = entry
            .split_once('=')
            .unwrap_or_else(|| panic!("enum entry without a value: {entry}"));
        let number: i64 = value
            .trim()
            .parse()
            .unwrap_or_else(|_| panic!("enum entry is not an integer: {entry}"));
        constants.insert(name.trim().to_string(), number);
    }
}

/// Splits a struct field into its canonical C type and its name (the last token). An array
/// dimension stays with the type: `float columns[5]` gives `float[5]`.
fn split_field(declaration: &str) -> (String, String) {
    let (head, dimension) = match declaration.find('[') {
        Some(index) => (&declaration[..index], declaration[index..].replace(' ', "")),
        None => (declaration, String::new()),
    };
    let mut tokens = tokenize(head);
    let name = tokens.pop().expect("a struct field has a name");
    (format!("{}{dimension}", render_type(&tokens)), name)
}

/// Canonical form of a function declaration: `ret name(param, ...)` with parameter names
/// removed and each `*` attached to its type. Returns the name and the canonical prototype.
fn canonical_prototype(declaration: &str) -> (String, String) {
    let open = declaration
        .find('(')
        .expect("a function declaration has a parameter list");
    let close = declaration
        .rfind(')')
        .expect("a function declaration closes its parameter list");
    let head = tokenize(&declaration[..open]);
    let (name, return_tokens) = head
        .split_last()
        .expect("a function declaration has a name");
    let return_type = render_type(return_tokens);
    let params: Vec<String> = split_top_level_commas(&declaration[open + 1..close])
        .into_iter()
        .filter(|param| !param.trim().is_empty())
        .map(canonical_parameter)
        .collect();
    let params = params.join(", ");
    let prototype = format!("{return_type} {name}({params})");
    (name.clone(), prototype)
}

/// Removes the trailing parameter name when the parameter has at least two non-`*` tokens, so
/// `const uint8_t *body` becomes `const uint8_t *` and a lone `void` stays `void`.
fn canonical_parameter(parameter: &str) -> String {
    let mut tokens = tokenize(parameter);
    let typed_parts = tokens.iter().filter(|token| token.as_str() != "*").count();
    let trailing_name = tokens.iter().rposition(|token| token.as_str() != "*");
    if let Some(index) = trailing_name.filter(|_| typed_parts >= 2) {
        tokens.remove(index);
    }
    render_type(&tokens)
}

/// Splits a parameter list on commas that are not nested inside parentheses.
fn split_top_level_commas(text: &str) -> Vec<&str> {
    let mut parts = Vec::new();
    let mut depth = 0_i32;
    let mut start = 0;
    for (index, ch) in text.char_indices() {
        match ch {
            '(' => depth += 1,
            ')' => depth -= 1,
            ',' if depth == 0 => {
                parts.push(&text[start..index]);
                start = index + 1;
            }
            _ => {}
        }
    }
    parts.push(&text[start..]);
    parts
}

/// Splits text into identifier tokens and `*` tokens; all other characters separate tokens.
fn tokenize(text: &str) -> Vec<String> {
    let mut tokens = Vec::new();
    let mut word = String::new();
    for ch in text.chars() {
        if ch.is_ascii_alphanumeric() || ch == '_' {
            word.push(ch);
            continue;
        }
        if !word.is_empty() {
            tokens.push(std::mem::take(&mut word));
        }
        if ch == '*' {
            tokens.push("*".to_string());
        }
    }
    if !word.is_empty() {
        tokens.push(word);
    }
    tokens
}

/// Joins type tokens with single spaces and attaches each `*` to the type before it:
/// `["VtCore", "*", "*"]` becomes `VtCore **`.
fn render_type(tokens: &[String]) -> String {
    let mut rendered = String::new();
    for token in tokens {
        if token.as_str() == "*" {
            if !rendered.ends_with('*') {
                rendered.push(' ');
            }
            rendered.push('*');
        } else {
            if !rendered.is_empty() {
                rendered.push(' ');
            }
            rendered.push_str(token);
        }
    }
    rendered
}

/// Names of the `extern "C" fn vt_*` functions defined in a Rust source file.
fn exported_names(source: &str) -> BTreeSet<String> {
    source
        .match_indices("extern \"C\" fn ")
        .map(|(index, keyword)| identifier_at(&source[index + keyword.len()..]))
        .filter(|name| name.starts_with("vt_"))
        .map(str::to_string)
        .collect()
}

/// The text that starts an exported function declaration in a Rust source file.
const EXTERN_FN: &str = "extern \"C\" fn ";

/// Names of the `vt_*` functions of a Rust source file that do not have `#[no_mangle]` on the line
/// before them. Without the attribute the symbol is mangled in the static library.
fn exports_without_no_mangle(source: &str) -> Vec<String> {
    let lines: Vec<&str> = source.lines().collect();
    let mut missing = Vec::new();
    for (index, &line) in lines.iter().enumerate() {
        let Some(at) = line.find(EXTERN_FN) else {
            continue;
        };
        let name = identifier_at(&line[at + EXTERN_FN.len()..]);
        let attributed = index > 0 && lines[index - 1].trim() == "#[no_mangle]";
        if name.starts_with("vt_") && !attributed {
            missing.push(name.to_string());
        }
    }
    missing
}

/// Returns the identifier at the start of `text` (empty when `text` does not start with one).
fn identifier_at(text: &str) -> &str {
    let end = text
        .find(|ch: char| !(ch.is_ascii_alphanumeric() || ch == '_'))
        .unwrap_or(text.len());
    &text[..end]
}

/// Fields of a header struct in declaration order, as (C type, name).
fn struct_fields<'h>(header: &'h Header, name: &str) -> Vec<(&'h str, &'h str)> {
    header
        .structs
        .get(name)
        .unwrap_or_else(|| panic!("include/vitalis_core.h must define struct {name}"))
        .iter()
        .map(|(c_type, field)| (c_type.as_str(), field.as_str()))
        .collect()
}

#[test]
fn header_prototypes_match_every_rust_export() {
    let header = parse_header(HEADER);
    let table = exports();
    for export in &table {
        assert_ne!(export.address, 0, "{} has no address", export.name);
        let declared = header.functions.get(export.name).unwrap_or_else(|| {
            panic!(
                "{} is exported by ffi.rs but not declared in include/vitalis_core.h",
                export.name
            )
        });
        assert_eq!(
            declared.as_str(),
            export.prototype,
            "{} differs between include/vitalis_core.h and the Rust export",
            export.name
        );
    }
    for name in header.functions.keys() {
        assert!(
            table.iter().any(|export| export.name == name.as_str()),
            "{name} is declared in include/vitalis_core.h but missing from the export table"
        );
    }
    assert_eq!(
        header.functions.len(),
        20,
        "the header declares 20 functions"
    );
}

#[test]
fn rust_source_exports_exactly_the_tabled_functions() {
    let table = exports();
    let table_names: BTreeSet<&str> = table.iter().map(|export| export.name).collect();
    let source_names = exported_names(FFI_SOURCE);
    for name in &source_names {
        assert!(
            table_names.contains(name.as_str()),
            "{name} is exported by ffi.rs but missing from the export table in header_contract.rs"
        );
    }
    for name in &table_names {
        assert!(
            source_names.contains(*name),
            "{name} is in the export table but ffi.rs no longer exports it"
        );
    }
}

#[test]
fn an_export_without_no_mangle_is_reported() {
    // Without the attribute the symbol is mangled in the static library, and the name check above
    // would still pass. The detector must flag such a function, and ffi.rs must have none.
    let source =
        "#[no_mangle]\npub extern \"C\" fn vt_kept() {}\n\npub extern \"C\" fn vt_dropped() {}\n";
    assert_eq!(exports_without_no_mangle(source), ["vt_dropped"]);
    assert!(
        exports_without_no_mangle(FFI_SOURCE).is_empty(),
        "every extern \"C\" fn vt_ in ffi.rs has #[no_mangle] on the line before"
    );
}

#[test]
fn header_declares_the_handle_as_an_incomplete_type() {
    let header = parse_header(HEADER);
    assert!(
        header.opaque.contains("VtCore"),
        "include/vitalis_core.h must declare VtCore as an incomplete typedef"
    );
    assert!(
        !header.structs.contains_key("VtCore"),
        "include/vitalis_core.h must not give VtCore a field list"
    );
}

#[test]
fn header_buffer_layout_matches_rust_struct() {
    let header = parse_header(HEADER);
    assert_eq!(
        struct_fields(&header, "VtBuffer"),
        [("const uint8_t *", "data"), ("size_t", "len")]
    );
    let _: fn(&VtBuffer) -> *const u8 = |buffer| buffer.data;
    let _: fn(&VtBuffer) -> usize = |buffer| buffer.len;
    assert_eq!(offset_of!(VtBuffer, data), 0);
    assert_eq!(offset_of!(VtBuffer, len), size_of::<*const u8>());
    assert_eq!(size_of::<VtBuffer>(), 2 * size_of::<usize>());
}

#[test]
fn header_reading_layout_matches_rust_struct() {
    let header = parse_header(HEADER);
    assert_eq!(
        struct_fields(&header, "VtReading"),
        [
            ("uint16_t", "slot"),
            ("uint8_t", "state"),
            ("uint8_t", "unit"),
            ("uint8_t", "changed"),
            ("uint8_t", "unit_letter"),
            ("uint8_t", "reason"),
            ("uint8_t", "reserved"),
            ("float", "value"),
            ("float", "level"),
            ("float[5]", "columns"),
            ("char[8]", "tray_text"),
            ("char[20]", "long_text"),
        ]
    );
    // The Rust field types, pinned by typed accessors: a change fails to compile here.
    let _: fn(&VtReading) -> u16 = |reading| reading.slot;
    let _: fn(&VtReading) -> u8 = |reading| reading.state;
    let _: fn(&VtReading) -> u8 = |reading| reading.unit;
    let _: fn(&VtReading) -> u8 = |reading| reading.changed;
    let _: fn(&VtReading) -> u8 = |reading| reading.unit_letter;
    let _: fn(&VtReading) -> u8 = |reading| reading.reason;
    let _: fn(&VtReading) -> u8 = |reading| reading.reserved;
    let _: fn(&VtReading) -> f32 = |reading| reading.value;
    let _: fn(&VtReading) -> f32 = |reading| reading.level;
    let _: fn(&VtReading) -> [f32; 5] = |reading| reading.columns;
    let _: fn(&VtReading) -> [u8; 8] = |reading| reading.tray_text;
    let _: fn(&VtReading) -> [u8; 20] = |reading| reading.long_text;
    assert_eq!(size_of::<VtReading>(), 64, "VtReading is 64 bytes");
    let offsets = [
        ("slot", offset_of!(VtReading, slot), 0),
        ("state", offset_of!(VtReading, state), 2),
        ("unit", offset_of!(VtReading, unit), 3),
        ("changed", offset_of!(VtReading, changed), 4),
        ("unit_letter", offset_of!(VtReading, unit_letter), 5),
        ("reason", offset_of!(VtReading, reason), 6),
        ("reserved", offset_of!(VtReading, reserved), 7),
        ("value", offset_of!(VtReading, value), 8),
        ("level", offset_of!(VtReading, level), 12),
        ("columns", offset_of!(VtReading, columns), 16),
        ("tray_text", offset_of!(VtReading, tray_text), 36),
        ("long_text", offset_of!(VtReading, long_text), 44),
    ];
    for (name, actual, expected) in offsets {
        assert_eq!(
            actual, expected,
            "VtReading.{name} is not at its header offset"
        );
    }
}

#[test]
fn header_frame_layout_matches_rust_struct() {
    let header = parse_header(HEADER);
    assert_eq!(
        struct_fields(&header, "VtFrame"),
        [
            ("uint32_t", "revision"),
            ("uint32_t", "layout_revision"),
            ("uint32_t", "flags"),
            ("uint32_t", "count"),
            ("const VtReading *", "readings"),
        ]
    );
    let _: fn(&VtFrame) -> u32 = |frame| frame.revision;
    let _: fn(&VtFrame) -> u32 = |frame| frame.layout_revision;
    let _: fn(&VtFrame) -> u32 = |frame| frame.flags;
    let _: fn(&VtFrame) -> u32 = |frame| frame.count;
    let _: fn(&VtFrame) -> *const VtReading = |frame| frame.readings;
    assert_eq!(offset_of!(VtFrame, revision), 0);
    assert_eq!(offset_of!(VtFrame, layout_revision), 4);
    assert_eq!(offset_of!(VtFrame, flags), 8);
    assert_eq!(offset_of!(VtFrame, count), 12);
    // The pointer is 16 bytes into the struct on 32-bit and 64-bit targets alike.
    assert_eq!(offset_of!(VtFrame, readings), 16);
    assert_eq!(size_of::<VtFrame>(), 16 + size_of::<*const VtReading>());
}

#[test]
fn reserved_frame_flag_bit_is_documented_and_unused() {
    // VtFrame.flags bit 1 was the weather flag, removed by owner decision (2026-12-06). It stays reserved:
    // the header says so, and no flag constant uses it, so the values of the other flags do not change.
    assert!(
        HEADER.contains("bit 1 is reserved"),
        "the header documents the reserved flag bit"
    );
    for flag in [VT_FRAME_CAPABILITIES_CHANGED, VT_FRAME_STATE_DIRTY] {
        assert_eq!(flag & 1, 0, "no flag uses the reserved bit 1");
    }
}

#[test]
fn header_documents_the_history_reply_layout_with_the_period_statistics() {
    // The reply of `vt_history_query` is a byte buffer, so no struct check covers it. The header
    // comment must name every part, the flags bit and the exact size, and the bit must be the
    // one the core sets.
    assert_eq!(
        FLAG_STATS, 1,
        "flags bit 0 means the statistics are present"
    );
    let comment_start = HEADER
        .find("Response layout")
        .expect("the header documents the history reply layout");
    let comment_end = HEADER[comment_start..]
        .find("*/")
        .map(|end| comment_start + end)
        .expect("the layout comment is closed");
    let comment = &HEADER[comment_start..comment_end];
    for part in [
        "u32 flags",
        "f32 period_peak per series",
        "f32 period_min per series",
        "f32 period_avg per series",
        "flags bit 0",
        "24 + series * (bars * 8 + 12)",
    ] {
        assert!(comment.contains(part), "the header layout names `{part}`");
    }
    assert!(
        !comment.contains("reserved"),
        "the header layout no longer calls the flags field reserved"
    );
}

#[test]
fn header_constants_match_rust_values() {
    let header = parse_header(HEADER);
    // (header name, value written in the header, Rust value)
    let table: Vec<(&str, i64, i64)> = vec![
        (
            "VT_CORE_ABI_VERSION",
            1,
            i64::from(ffi::VT_CORE_ABI_VERSION),
        ),
        ("VT_OK", 0, i64::from(ffi::VT_OK)),
        (
            "VT_ERR_INVALID_ARGUMENT",
            1,
            i64::from(ffi::VT_ERR_INVALID_ARGUMENT),
        ),
        (
            "VT_ERR_INVALID_HANDLE",
            2,
            i64::from(ffi::VT_ERR_INVALID_HANDLE),
        ),
        ("VT_ERR_VALIDATION", 3, i64::from(ffi::VT_ERR_VALIDATION)),
        ("VT_ERR_IO", 4, i64::from(ffi::VT_ERR_IO)),
        ("VT_ERR_PANIC", 5, i64::from(ffi::VT_ERR_PANIC)),
        ("VT_ERR_UNSUPPORTED", 6, i64::from(ffi::VT_ERR_UNSUPPORTED)),
        ("VT_ACTIVE", 0, i64::from(ffi::VT_ACTIVE)),
        ("VT_PAUSED", 1, i64::from(ffi::VT_PAUSED)),
        ("VT_STATE_NORMAL", 0, i64::from(State::Normal.code())),
        ("VT_STATE_WARNING", 1, i64::from(State::Warning.code())),
        ("VT_STATE_CRITICAL", 2, i64::from(State::Critical.code())),
        (
            "VT_STATE_UNAVAILABLE",
            3,
            i64::from(State::Unavailable.code()),
        ),
        (
            "VT_STATE_NO_THRESHOLDS",
            4,
            i64::from(State::NoThresholds.code()),
        ),
        ("VT_UNIT_NONE", 0, i64::from(Unit::None.code())),
        ("VT_UNIT_PERCENT", 1, i64::from(Unit::Percent.code())),
        ("VT_UNIT_BYTES", 2, i64::from(Unit::Bytes.code())),
        ("VT_UNIT_BYTES_PER_S", 3, i64::from(Unit::BytesPerS.code())),
        ("VT_UNIT_CELSIUS", 4, i64::from(Unit::Celsius.code())),
        ("VT_UNIT_HERTZ", 5, i64::from(Unit::Hertz.code())),
        ("VT_UNIT_WATTS", 6, i64::from(Unit::Watts.code())),
        ("VT_UNIT_RPM", 7, i64::from(Unit::Rpm.code())),
        ("VT_UNIT_FPS", 8, i64::from(Unit::Fps.code())),
        (
            "VT_UNIT_MILLISECONDS",
            9,
            i64::from(Unit::Milliseconds.code()),
        ),
        ("VT_UNIT_SECONDS", 10, i64::from(Unit::Seconds.code())),
        // Reason code 0 means "available" and is not a Reason variant.
        ("VT_REASON_NONE", 0, 0),
        (
            "VT_REASON_NO_HARDWARE",
            1,
            i64::from(Reason::NoHardware.code()),
        ),
        ("VT_REASON_NO_SENSOR", 2, i64::from(Reason::NoSensor.code())),
        (
            "VT_REASON_NEEDS_PERF_LOG_USERS",
            3,
            i64::from(Reason::NeedsPerfLogUsers.code()),
        ),
        (
            "VT_REASON_UNSUPPORTED_OS",
            4,
            i64::from(Reason::UnsupportedOs.code()),
        ),
        (
            "VT_REASON_DISK_DISCONNECTED",
            5,
            i64::from(Reason::DiskDisconnected.code()),
        ),
        ("VT_REASON_OFFLINE", 6, i64::from(Reason::Offline.code())),
        (
            "VT_REASON_NOT_CONFIGURED",
            7,
            i64::from(Reason::NotConfigured.code()),
        ),
        (
            "VT_REASON_DRIVER_MISSING_FIELD",
            8,
            i64::from(Reason::DriverMissingField.code()),
        ),
        // ADR 0009 and ADR 0010: the per-process network reading needs an elevated process.
        (
            "VT_REASON_NEEDS_ELEVATION",
            9,
            i64::from(Reason::NeedsElevation.code()),
        ),
        (
            "VT_FRAME_CAPABILITIES_CHANGED",
            2,
            i64::from(VT_FRAME_CAPABILITIES_CHANGED),
        ),
        ("VT_FRAME_STATE_DIRTY", 4, i64::from(VT_FRAME_STATE_DIRTY)),
    ];
    for (name, expected, rust) in &table {
        let declared = header
            .constants
            .get(*name)
            .unwrap_or_else(|| panic!("{name} is missing from include/vitalis_core.h"));
        assert_eq!(
            declared, expected,
            "{name} in include/vitalis_core.h differs from its expected value"
        );
        assert_eq!(
            rust, expected,
            "the Rust value of {name} differs from the header"
        );
    }
    let names: BTreeSet<&str> = table.iter().map(|(name, _, _)| *name).collect();
    for name in header.constants.keys() {
        assert!(
            names.contains(name.as_str()),
            "{name} is defined in include/vitalis_core.h but missing from the constant table"
        );
    }
}

#[test]
fn canonicalizer_drops_parameter_names_and_keeps_void_and_pointers() {
    let (name, prototype) = canonical_prototype(
        "VtStatus vt_tick(VtCore* core, uint64_t mono_ms, int64_t wall_ms, int32_t utc_offset_min, const VtFrame** out)",
    );
    assert_eq!(name, "vt_tick");
    assert_eq!(
        prototype,
        "VtStatus vt_tick(VtCore *, uint64_t, int64_t, int32_t, const VtFrame **)"
    );
    let (_, prototype) = canonical_prototype("uint32_t vt_abi_version(void)");
    assert_eq!(prototype, "uint32_t vt_abi_version(void)");
    let (_, prototype) = canonical_prototype("const char* vt_core_version(void)");
    assert_eq!(prototype, "const char * vt_core_version(void)");
}

#[test]
fn parser_ignores_comments_and_splits_only_top_level_statements() {
    let header = parse_header(
        "/* a; b */\n#define VT_X 2u\ntypedef struct VtY { uint32_t a; float b[3]; } VtY;\nVtStatus vt_z(void); // tail;\ntypedef enum VtK { VT_A = 0, VT_B = 1, } VtK;\n",
    );
    assert_eq!(header.constants.get("VT_X"), Some(&2));
    assert_eq!(header.constants.get("VT_B"), Some(&1));
    let fields: Vec<(&str, &str)> = header.structs["VtY"]
        .iter()
        .map(|(c_type, name)| (c_type.as_str(), name.as_str()))
        .collect();
    assert_eq!(fields, [("uint32_t", "a"), ("float[3]", "b")]);
    assert_eq!(
        header.functions.get("vt_z").map(String::as_str),
        Some("VtStatus vt_z(void)")
    );
}
