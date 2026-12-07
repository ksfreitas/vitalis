//! Version consistency across the Rust crate, the Windows executables and the macOS bundle.
//!
//! The package version of this crate (`CARGO_PKG_VERSION`, inherited from `[workspace.package]`
//! in the root `Cargo.toml`) is the source of truth. The `app.manifest` files of Vitalis and
//! VitalisSettings must carry it in four-part form (`X.Y.Z.0`) on `assemblyIdentity`. The resource
//! scripts `Vitalis.rc` and `VitalisSettings.rc` must carry it as FILEVERSION and PRODUCTVERSION
//! (`X,Y,Z,0`) and as the FileVersion and ProductVersion strings (`X.Y.Z.0`). The macOS `Info.plist`
//! must carry it as `CFBundleShortVersionString`. A file that does not exist yet is skipped with a
//! note on stderr, so the check starts to apply as soon as the native shells are added.

use std::path::Path;

const CORE_VERSION: &str = env!("CARGO_PKG_VERSION");

/// Reads a file relative to the workspace root, or returns `None` when it does not exist yet.
fn read_or_skip(relative: &str) -> Option<String> {
    // This crate lives in `crates/vitalis-core`, so the workspace root is two levels up.
    let path = Path::new(env!("CARGO_MANIFEST_DIR"))
        .join("..")
        .join("..")
        .join(relative);
    if !path.is_file() {
        eprintln!("SKIPPED: {relative} does not exist yet; its version check is skipped");
        return None;
    }
    let text = std::fs::read_to_string(&path)
        .unwrap_or_else(|error| panic!("cannot read {}: {error}", path.display()));
    Some(text)
}

/// Returns the `version` attribute of the first `assemblyIdentity` element. The attribute name
/// must follow whitespace, so a longer attribute name ending in `version` never matches.
fn manifest_assembly_version(manifest: &str) -> Option<&str> {
    let start = manifest.find("<assemblyIdentity")?;
    let element = &manifest[start..];
    let element = &element[..element.find('>')?];
    let attr = "version=\"";
    for (index, _) in element.match_indices(attr) {
        if element[..index].ends_with(char::is_whitespace) {
            let value = &element[index + attr.len()..];
            return value.find('"').map(|end| &value[..end]);
        }
    }
    None
}

/// Returns the text of the `<string>` element that follows `<key>{key}</key>`. Only whitespace
/// may separate the key from the element.
fn plist_string_value<'a>(plist: &'a str, key: &str) -> Option<&'a str> {
    let key_tag = format!("<key>{key}</key>");
    let after_key = plist.find(key_tag.as_str())? + key_tag.len();
    let rest = &plist[after_key..];
    let open_tag = "<string>";
    let open = rest.find(open_tag)?;
    if !rest[..open].trim().is_empty() {
        return None;
    }
    let value = &rest[open + open_tag.len()..];
    let close = value.find("</string>")?;
    Some(value[..close].trim())
}

/// Returns the value of `#define {name} {value}` in a resource script, without the surrounding spaces.
fn rc_define<'a>(rc: &'a str, name: &str) -> Option<&'a str> {
    rc.lines().find_map(|line| {
        let rest = line.trim_start().strip_prefix("#define")?.trim_start();
        let value = rest.strip_prefix(name)?;
        if value.starts_with(char::is_whitespace) {
            Some(value.trim())
        } else {
            None
        }
    })
}

/// Returns the argument of a version statement such as `FILEVERSION VITALIS_VERSION_FILE`. A macro
/// argument is resolved through its `#define`, so the result is the literal value of the statement.
fn rc_statement_value<'a>(rc: &'a str, keyword: &str) -> Option<&'a str> {
    let argument = rc.lines().find_map(|line| {
        line.trim_start()
            .strip_prefix(keyword)?
            .strip_prefix(char::is_whitespace)
            .map(str::trim)
    })?;
    if argument.starts_with(|c: char| c.is_ascii_digit()) {
        Some(argument)
    } else {
        rc_define(rc, argument)
    }
}

/// Returns the text of a `VALUE "{name}", ...` entry of a version block, with a macro resolved and the
/// quotes removed.
fn rc_string_value<'a>(rc: &'a str, name: &str) -> Option<&'a str> {
    let key = format!("VALUE \"{name}\",");
    let argument = rc
        .lines()
        .find_map(|line| line.trim_start().strip_prefix(key.as_str()))?
        .trim();
    let quoted = if argument.starts_with('"') {
        argument
    } else {
        rc_define(rc, argument)?
    };
    quoted.strip_prefix('"')?.strip_suffix('"')
}

/// The FILEVERSION and PRODUCTVERSION form of the core version: `X,Y,Z,0`.
fn four_part_file_form() -> String {
    format!("{},0", CORE_VERSION.replace('.', ","))
}

/// The text form of the core version, as the manifests and the version strings write it: `X.Y.Z.0`.
fn four_part_text_form() -> String {
    format!("{CORE_VERSION}.0")
}

/// Checks the version of a Windows resource script: FILEVERSION and PRODUCTVERSION in the `X,Y,Z,0`
/// form, and the FileVersion and ProductVersion strings in the `X.Y.Z.0` form. Returns the first
/// mismatch as a message.
fn check_rc_versions(rc: &str) -> Result<(), String> {
    let file_form = four_part_file_form();
    for keyword in ["FILEVERSION", "PRODUCTVERSION"] {
        let found = rc_statement_value(rc, keyword);
        if found != Some(file_form.as_str()) {
            return Err(format!("{keyword} must be {file_form}, found {found:?}"));
        }
    }
    let text_form = four_part_text_form();
    for name in ["FileVersion", "ProductVersion"] {
        let found = rc_string_value(rc, name);
        if found != Some(text_form.as_str()) {
            return Err(format!(
                "VALUE \"{name}\" must be \"{text_form}\", found {found:?}"
            ));
        }
    }
    Ok(())
}

#[test]
fn windows_manifest_version_matches_core() {
    let Some(manifest) = read_or_skip("native/windows/Vitalis/app.manifest") else {
        return;
    };
    let expected = format!("{CORE_VERSION}.0");
    assert_eq!(
        manifest_assembly_version(&manifest),
        Some(expected.as_str()),
        "native/windows/Vitalis/app.manifest assemblyIdentity version must be \"{expected}\" \
         (four-part form of the vitalis-core version); update the version attribute in that file"
    );
}

#[test]
fn macos_info_plist_short_version_matches_core() {
    let Some(plist) = read_or_skip("native/macos/Vitalis/Info.plist") else {
        return;
    };
    assert_eq!(
        plist_string_value(&plist, "CFBundleShortVersionString"),
        Some(CORE_VERSION),
        "native/macos/Vitalis/Info.plist <key>CFBundleShortVersionString</key> must be followed by \
         <string>{CORE_VERSION}</string>; update that value in the plist"
    );
}

#[test]
fn windows_settings_manifest_version_matches_core() {
    let Some(manifest) = read_or_skip("native/windows/VitalisSettings/app.manifest") else {
        return;
    };
    let expected = four_part_text_form();
    assert_eq!(
        manifest_assembly_version(&manifest),
        Some(expected.as_str()),
        "native/windows/VitalisSettings/app.manifest assemblyIdentity version must be \"{expected}\" \
         (four-part form of the vitalis-core version); update the version attribute in that file"
    );
}

#[test]
fn windows_resource_versions_match_core() {
    for relative in [
        "native/windows/Vitalis/Resources/Vitalis.rc",
        "native/windows/VitalisSettings/VitalisSettings.rc",
    ] {
        let Some(resource) = read_or_skip(relative) else {
            continue;
        };
        if let Err(message) = check_rc_versions(&resource) {
            panic!("{relative}: {message}; update the version macros in that file");
        }
    }
}

#[test]
fn version_module_exposes_the_package_version() {
    assert_eq!(vitalis_core::version::VERSION, CORE_VERSION);
}

#[test]
fn manifest_parser_reads_the_version_attribute_only() {
    let manifest = "<assembly>\n  <assemblyIdentity\n    name=\"x\"\n    version=\"1.2.3.0\"\n  />\n</assembly>";
    assert_eq!(manifest_assembly_version(manifest), Some("1.2.3.0"));
    let longer_name = r#"<assemblyIdentity buildversion="9.9.9.9" version="1.0.0.0"/>"#;
    assert_eq!(manifest_assembly_version(longer_name), Some("1.0.0.0"));
    assert_eq!(manifest_assembly_version("<assembly/>"), None);
}

#[test]
fn plist_parser_requires_the_string_right_after_the_key() {
    let plist = "<dict>\n<key>CFBundleShortVersionString</key>\n<string>1.2.3</string>\n</dict>";
    assert_eq!(
        plist_string_value(plist, "CFBundleShortVersionString"),
        Some("1.2.3")
    );
    let interleaved =
        "<key>CFBundleShortVersionString</key><integer>1</integer><string>1.2.3</string>";
    assert_eq!(
        plist_string_value(interleaved, "CFBundleShortVersionString"),
        None
    );
}

/// A resource script in the shape of Vitalis.rc, with the version macros set to `file` and `text`.
fn sample_rc(file: &str, text: &str) -> String {
    let lines = [
        format!("#define VITALIS_VERSION_FILE {file}"),
        format!("#define VITALIS_VERSION_TEXT \"{text}\""),
        "VS_VERSION_INFO VERSIONINFO".to_owned(),
        " FILEVERSION VITALIS_VERSION_FILE".to_owned(),
        " PRODUCTVERSION VITALIS_VERSION_FILE".to_owned(),
        "BEGIN".to_owned(),
        "    VALUE \"FileVersion\", VITALIS_VERSION_TEXT".to_owned(),
        "    VALUE \"ProductVersion\", VITALIS_VERSION_TEXT".to_owned(),
        "END".to_owned(),
    ];
    lines.join("\n")
}

#[test]
fn rc_parser_reads_macros_statements_and_values() {
    let rc = sample_rc("0,1,0,0", "0.1.0.0");
    assert_eq!(rc_statement_value(&rc, "FILEVERSION"), Some("0,1,0,0"));
    assert_eq!(rc_statement_value(&rc, "PRODUCTVERSION"), Some("0,1,0,0"));
    assert_eq!(rc_string_value(&rc, "FileVersion"), Some("0.1.0.0"));
    assert_eq!(rc_string_value(&rc, "ProductVersion"), Some("0.1.0.0"));
    assert_eq!(rc_string_value(&rc, "CompanyName"), None);
    assert_eq!(rc_statement_value("", "FILEVERSION"), None);
}

#[test]
fn rc_check_accepts_the_core_version_and_refuses_a_mismatch() {
    let file_form = four_part_file_form();
    let text_form = four_part_text_form();
    assert_eq!(
        check_rc_versions(&sample_rc(&file_form, &text_form)),
        Ok(())
    );
    // A file version that differs from the core, a text version that differs, and a product version
    // written as a literal that lags behind each fail the check.
    assert!(check_rc_versions(&sample_rc("9,9,9,0", &text_form)).is_err());
    assert!(check_rc_versions(&sample_rc(&file_form, "9.9.9.0")).is_err());
    let lagging = sample_rc(&file_form, &text_form).replace(
        "PRODUCTVERSION VITALIS_VERSION_FILE",
        "PRODUCTVERSION 0,0,1,0",
    );
    assert!(check_rc_versions(&lagging).is_err());
}
