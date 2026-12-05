//! Version consistency across the Rust crate, the Windows manifest and the macOS bundle.
//!
//! The package version of this crate (`CARGO_PKG_VERSION`, inherited from `[workspace.package]`
//! in the root `Cargo.toml`) is the source of truth. The Windows `app.manifest` must carry it in
//! four-part form (`X.Y.Z.0`) on `assemblyIdentity`, and the macOS `Info.plist` must carry it as
//! `CFBundleShortVersionString`. A file that does not exist yet is skipped with a note on stderr,
//! so the check starts to apply as soon as the native shells are added.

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
