//! Rasterizes the design assets (Windows app icon, macOS app icon set, glyph masks), embeds the pixel master data at build time and
//! writes the vector geometry of the module icons and of the settings window UI icons as C++ headers and XAML
//! resource dictionaries.
//!
//! Usage: `gen-assets [--root <repo-root>] [--check]`
//!
//! The root defaults to the current directory. Outputs are deterministic (no timestamps). With
//! `--check` nothing is written: the outputs are regenerated in memory and the process exits with
//! status 1 when any of them is missing or differs from the file on disk.

mod ico;
mod icon_paths;
mod macos_icon;
mod net_glyphs;
mod pixel_master;
mod raster;
mod ui_icons;

use std::env;
use std::fs;
use std::io::ErrorKind;
use std::path::{Path, PathBuf};
use std::process::ExitCode;

/// Result type shared by the generator modules.
type Result<T> = std::result::Result<T, Box<dyn std::error::Error>>;

/// Design inputs, relative to the repository root.
const APP_MASTER_SVG: &str = "design/vitalis-design-system/assets/Logo/vitalis-app.svg";
const APP_MACOS_SVG: &str = "design/vitalis-design-system/assets/Logo/vitalis-app-macos.svg";
const APP_SMALL_SVG: &str = "design/vitalis-design-system/assets/Logo/vitalis-app-small.svg";
const ICON_DIR: &str = "design/vitalis-design-system/assets/Icons";
const DIGITS_JSON: &str = "design/vitalis-design-system/assets/Tray/digits-3x5.json";
/// Net glyph sets (letters, 4 x 7 digits, arrows) owned by this tool; see `data/net-glyphs.json`.
const NET_GLYPHS_JSON: &str = "tools/gen-assets/data/net-glyphs.json";
/// UI icons of the settings window (fills only, strokes outlined); see `data/ui-icons.json`.
const UI_ICONS_JSON: &str = "tools/gen-assets/data/ui-icons.json";

/// Generated outputs, relative to the repository root.
const ICO_OUT: &str = "native/windows/Vitalis/Resources/Vitalis.ico";
const GLYPH_DIR: &str = "native/windows/Vitalis/Resources/glyphs";
const PIXEL_MASTER_OUT: &str = "native/windows/Platform/PixelMasterData.h";
const MODULE_ICON_HEADER_OUT: &str = "native/windows/Platform/ModuleIconData.h";
const MODULE_ICON_XAML_OUT: &str = "native/windows/VitalisSettings/ModuleIcons.xaml";
const UI_ICON_HEADER_OUT: &str = "native/windows/Platform/UiIconData.h";
const UI_ICON_XAML_OUT: &str = "native/windows/VitalisSettings/UiIcons.xaml";

/// Image sizes stored in the .ico, in header order.
const ICO_SIZES: [u32; 9] = [16, 20, 24, 32, 40, 48, 64, 128, 256];
/// Sizes up to and including this one are drawn from the small master (thicker strokes, fewer details).
const SMALL_MASTER_MAX: u32 = 32;
/// Glyph mask sizes in px.
const GLYPH_SIZES: [u32; 6] = [16, 20, 24, 32, 40, 48];
/// Icon names (file stems in `ICON_DIR`) that are not rasterized. The design package keeps the SVG;
/// the product does not ship it. `weather` and `battery` were removed by owner decision 2026-12-06: the product
/// ships neither the weather nor the battery icon. The design package itself is NOT edited.
const EXCLUDED_ICONS: [&str; 2] = ["weather", "battery"];

/// One generated file: its path relative to the root and its exact contents.
struct Output {
    path: PathBuf,
    bytes: Vec<u8>,
}

fn main() -> ExitCode {
    match run(env::args().skip(1)) {
        Ok(code) => code,
        Err(error) => {
            eprintln!("gen-assets: {error}");
            ExitCode::from(2)
        }
    }
}

fn run(args: impl Iterator<Item = String>) -> Result<ExitCode> {
    let mut args = args;
    let mut root = None;
    let mut check = false;
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--check" => check = true,
            "--root" => root = Some(PathBuf::from(args.next().ok_or("--root needs a path")?)),
            other => {
                return Err(format!(
                    "unknown argument `{other}`; usage: gen-assets [--root <repo-root>] [--check]"
                )
                .into())
            }
        }
    }
    let root = match root {
        Some(root) => root,
        None => env::current_dir()?,
    };

    let outputs = generate(&root)?;
    if !check {
        write_outputs(&root, &outputs)?;
        println!(
            "gen-assets: wrote {} files under {}",
            outputs.len(),
            root.display()
        );
        return Ok(ExitCode::SUCCESS);
    }

    let stale = find_stale(&root, &outputs)?;
    if stale.is_empty() {
        println!("gen-assets: {} files are up to date", outputs.len());
        return Ok(ExitCode::SUCCESS);
    }
    for path in &stale {
        eprintln!("gen-assets: out of date: {}", path.display());
    }
    eprintln!("gen-assets: run gen-assets without --check to regenerate");
    Ok(ExitCode::from(1))
}

/// Builds every output in memory. Nothing is written to disk here.
fn generate(root: &Path) -> Result<Vec<Output>> {
    let small_master = fs::read(root.join(APP_SMALL_SVG))?;
    let master = fs::read(root.join(APP_MASTER_SVG))?;

    let mut images = Vec::with_capacity(ICO_SIZES.len());
    for size in ICO_SIZES {
        let source = if size <= SMALL_MASTER_MAX {
            &small_master
        } else {
            &master
        };
        images.push(ico::IconImage {
            size,
            png: raster::render_png(source, size)?,
        });
    }
    let mut outputs = vec![Output {
        path: PathBuf::from(ICO_OUT),
        bytes: ico::encode_ico(&images),
    }];

    // The macOS app icon set (asset catalog of the Vitalis app target).
    let macos_master = fs::read(root.join(APP_MACOS_SVG))?;
    outputs.extend(macos_icon::generate(&macos_master, &small_master)?);

    let icon_files = icon_svgs(root)?;
    for icon in &icon_files {
        let svg = fs::read(icon)?;
        let name = icon
            .file_stem()
            .and_then(|stem| stem.to_str())
            .ok_or("icon file name is not valid UTF-8")?;
        for size in GLYPH_SIZES {
            outputs.push(Output {
                path: Path::new(GLYPH_DIR).join(format!("{name}-{size}.png")),
                bytes: raster::render_glyph_png(&svg, size)?,
            });
        }
    }

    let digits = pixel_master::parse_digits(&fs::read_to_string(root.join(DIGITS_JSON))?)?;
    let net = net_glyphs::parse_net_glyphs(&fs::read_to_string(root.join(NET_GLYPHS_JSON))?)?;
    outputs.push(Output {
        path: PathBuf::from(PIXEL_MASTER_OUT),
        bytes: pixel_master::render_header(&digits, &net).into_bytes(),
    });

    let module_icons = icon_paths::load_icons(&icon_files)?;
    outputs.push(Output {
        path: PathBuf::from(MODULE_ICON_HEADER_OUT),
        bytes: icon_paths::render_header(&module_icons).into_bytes(),
    });
    outputs.push(Output {
        path: PathBuf::from(MODULE_ICON_XAML_OUT),
        bytes: icon_paths::render_xaml(&module_icons)?.into_bytes(),
    });

    let ui_icons = ui_icons::load_icons(&fs::read_to_string(root.join(UI_ICONS_JSON))?)?;
    outputs.push(Output {
        path: PathBuf::from(UI_ICON_HEADER_OUT),
        bytes: ui_icons::render_header(&ui_icons).into_bytes(),
    });
    outputs.push(Output {
        path: PathBuf::from(UI_ICON_XAML_OUT),
        bytes: ui_icons::render_xaml(&ui_icons).into_bytes(),
    });

    Ok(outputs)
}

/// Lists the icon SVGs sorted by path, so the output order is stable across runs.
/// Icons named in `EXCLUDED_ICONS` are left out.
fn icon_svgs(root: &Path) -> Result<Vec<PathBuf>> {
    let mut paths = Vec::new();
    for entry in fs::read_dir(root.join(ICON_DIR))? {
        let path = entry?.path();
        let excluded = path
            .file_stem()
            .and_then(|stem| stem.to_str())
            .is_some_and(|stem| EXCLUDED_ICONS.contains(&stem));
        if path.extension().is_some_and(|ext| ext == "svg") && !excluded {
            paths.push(path);
        }
    }
    paths.sort();
    Ok(paths)
}

fn write_outputs(root: &Path, outputs: &[Output]) -> Result<()> {
    for output in outputs {
        let target = root.join(&output.path);
        if let Some(parent) = target.parent() {
            fs::create_dir_all(parent)?;
        }
        fs::write(&target, &output.bytes)?;
    }
    Ok(())
}

/// Returns the paths whose file on disk is missing or differs from the generated bytes.
fn find_stale(root: &Path, outputs: &[Output]) -> Result<Vec<PathBuf>> {
    let mut stale = Vec::new();
    for output in outputs {
        match fs::read(root.join(&output.path)) {
            Ok(current) if is_current(output, &current) => {}
            Ok(_) => stale.push(output.path.clone()),
            Err(error) if error.kind() == ErrorKind::NotFound => stale.push(output.path.clone()),
            Err(error) => return Err(error.into()),
        }
    }
    Ok(stale)
}

/// True when the file on disk holds the generated bytes. The text outputs (`.h`, `.xaml` and `.json`) are compared after
/// CRLF is folded to LF, so a checkout with `core.autocrlf=true` is not stale. The binary outputs (`.ico`, `.png`)
/// are compared byte for byte.
fn is_current(output: &Output, on_disk: &[u8]) -> bool {
    if is_text_output(&output.path) {
        fold_crlf(on_disk) == fold_crlf(&output.bytes)
    } else {
        on_disk == output.bytes.as_slice()
    }
}

fn is_text_output(path: &Path) -> bool {
    matches!(
        path.extension().and_then(|ext| ext.to_str()),
        Some("h" | "xaml" | "json")
    )
}

/// The bytes with every CR that directly precedes an LF removed.
fn fold_crlf(bytes: &[u8]) -> Vec<u8> {
    let mut folded = Vec::with_capacity(bytes.len());
    for (index, &byte) in bytes.iter().enumerate() {
        let is_crlf_cr = byte == b'\r' && bytes.get(index + 1) == Some(&b'\n');
        if !is_crlf_cr {
            folded.push(byte);
        }
    }
    folded
}

#[cfg(test)]
mod tests {
    use super::*;

    fn repo_root() -> PathBuf {
        Path::new(env!("CARGO_MANIFEST_DIR")).join("..").join("..")
    }

    /// Reads width and height from the IHDR chunk that follows the PNG signature.
    fn png_size(png: &[u8]) -> (u32, u32) {
        let width = u32::from_be_bytes(png[16..20].try_into().unwrap());
        let height = u32::from_be_bytes(png[20..24].try_into().unwrap());
        (width, height)
    }

    #[test]
    fn generated_ico_has_nine_images_of_the_expected_sizes() {
        let outputs = generate(&repo_root()).unwrap();
        let ico = outputs
            .iter()
            .find(|output| output.path == Path::new(ICO_OUT))
            .expect("the ICO output is generated");
        let entries = ico::parse_ico(&ico.bytes);

        assert_eq!(entries.len(), 9);
        let sizes: Vec<u32> = entries.iter().map(|entry| entry.width).collect();
        assert_eq!(sizes, ICO_SIZES.to_vec());
        for (entry, size) in entries.iter().zip(ICO_SIZES) {
            assert_eq!(entry.height, size);
            assert_eq!(png_size(&entry.data), (size, size));
        }
    }

    #[test]
    fn generated_macos_icon_set_has_ten_pngs_of_the_expected_sizes() {
        let outputs = generate(&repo_root()).unwrap();
        let pngs: Vec<&Output> = outputs
            .iter()
            .filter(|output| output.path.starts_with(macos_icon::ICON_SET_DIR))
            .filter(|output| output.path.extension().is_some_and(|ext| ext == "png"))
            .collect();

        assert_eq!(pngs.len(), 10);
        let mut sizes: Vec<u32> = pngs
            .iter()
            .map(|output| png_size(&output.bytes).0)
            .collect();
        sizes.sort_unstable();
        assert_eq!(sizes, [16, 32, 32, 64, 128, 256, 256, 512, 512, 1024]);
        for output in pngs {
            let (width, height) = png_size(&output.bytes);
            assert_eq!(width, height);
        }
    }

    #[test]
    fn committed_macos_icon_set_is_current() {
        let outputs = generate(&repo_root()).unwrap();
        for output in outputs
            .iter()
            .filter(|output| output.path.starts_with(macos_icon::CATALOG_DIR))
        {
            let on_disk = fs::read(repo_root().join(&output.path)).unwrap_or_default();
            assert!(
                is_current(output, &on_disk),
                "{} is out of date: run gen-assets from the repo root",
                output.path.display()
            );
        }
    }

    #[test]
    fn generated_glyphs_cover_every_icon_and_size() {
        let outputs = generate(&repo_root()).unwrap();
        let glyphs: Vec<&Output> = outputs
            .iter()
            .filter(|output| output.path.starts_with(GLYPH_DIR))
            .collect();

        // Nine glyph icons (the design icons minus the excluded weather and battery) in every glyph size.
        assert_eq!(glyphs.len(), 9 * GLYPH_SIZES.len());
        assert!(glyphs
            .iter()
            .any(|output| output.path == Path::new(GLYPH_DIR).join("cpu-16.png")));
    }

    #[test]
    fn excluded_icons_produce_no_glyphs() {
        let outputs = generate(&repo_root()).unwrap();

        for name in EXCLUDED_ICONS {
            assert!(
                outputs
                    .iter()
                    .all(|output| !output.path.starts_with(GLYPH_DIR)
                        || !output.path.to_string_lossy().contains(&format!("{name}-"))),
                "{name} must not be rasterized"
            );
        }
    }

    #[test]
    fn committed_pixel_master_header_is_current() {
        let outputs = generate(&repo_root()).unwrap();
        let generated = outputs
            .iter()
            .find(|output| output.path == Path::new(PIXEL_MASTER_OUT))
            .expect("the pixel master header is generated");
        let on_disk = fs::read(repo_root().join(PIXEL_MASTER_OUT)).unwrap();

        assert!(
            is_current(generated, &on_disk),
            "{PIXEL_MASTER_OUT} is out of date: run gen-assets from the repo root"
        );
    }

    #[test]
    fn committed_module_icon_header_is_current() {
        let outputs = generate(&repo_root()).unwrap();
        let generated = outputs
            .iter()
            .find(|output| output.path == Path::new(MODULE_ICON_HEADER_OUT))
            .expect("the module icon header is generated");
        let on_disk = fs::read(repo_root().join(MODULE_ICON_HEADER_OUT)).unwrap_or_default();

        assert!(
            is_current(generated, &on_disk),
            "{MODULE_ICON_HEADER_OUT} is out of date: run gen-assets from the repo root"
        );
    }

    #[test]
    fn committed_module_icon_xaml_is_current() {
        let outputs = generate(&repo_root()).unwrap();
        let generated = outputs
            .iter()
            .find(|output| output.path == Path::new(MODULE_ICON_XAML_OUT))
            .expect("the module icon XAML is generated");
        let on_disk = fs::read(repo_root().join(MODULE_ICON_XAML_OUT)).unwrap_or_default();

        assert!(
            is_current(generated, &on_disk),
            "{MODULE_ICON_XAML_OUT} is out of date: run gen-assets from the repo root"
        );
    }

    #[test]
    fn committed_ui_icon_header_is_current() {
        let outputs = generate(&repo_root()).unwrap();
        let generated = outputs
            .iter()
            .find(|output| output.path == Path::new(UI_ICON_HEADER_OUT))
            .expect("the UI icon header is generated");
        let on_disk = fs::read(repo_root().join(UI_ICON_HEADER_OUT)).unwrap_or_default();

        assert!(
            is_current(generated, &on_disk),
            "{UI_ICON_HEADER_OUT} is out of date: run gen-assets from the repo root"
        );
    }

    #[test]
    fn committed_ui_icon_xaml_is_current() {
        let outputs = generate(&repo_root()).unwrap();
        let generated = outputs
            .iter()
            .find(|output| output.path == Path::new(UI_ICON_XAML_OUT))
            .expect("the UI icon XAML is generated");
        let on_disk = fs::read(repo_root().join(UI_ICON_XAML_OUT)).unwrap_or_default();

        assert!(
            is_current(generated, &on_disk),
            "{UI_ICON_XAML_OUT} is out of date: run gen-assets from the repo root"
        );
    }

    #[test]
    fn generation_is_deterministic() {
        let first = generate(&repo_root()).unwrap();
        let second = generate(&repo_root()).unwrap();

        assert_eq!(first.len(), second.len());
        for (a, b) in first.iter().zip(&second) {
            assert_eq!(a.path, b.path);
            assert!(
                a.bytes == b.bytes,
                "{} differs between runs",
                a.path.display()
            );
        }
    }

    #[test]
    fn text_outputs_ignore_crlf_line_endings() {
        let output = Output {
            path: PathBuf::from(UI_ICON_HEADER_OUT),
            bytes: b"line one\nline two\n".to_vec(),
        };

        assert!(is_current(&output, b"line one\r\nline two\r\n"));
        assert!(!is_current(&output, b"line one\nline three\n"));
    }

    #[test]
    fn binary_outputs_must_match_byte_for_byte() {
        let output = Output {
            path: PathBuf::from(ICO_OUT),
            bytes: b"\x00\x01\n".to_vec(),
        };

        assert!(is_current(&output, b"\x00\x01\n"));
        assert!(!is_current(&output, b"\x00\x01\r\n"));
    }

    #[test]
    fn find_stale_accepts_a_crlf_checkout_of_a_text_output() {
        let root = env::temp_dir().join(format!("gen-assets-crlf-{}", std::process::id()));
        let path = PathBuf::from(UI_ICON_XAML_OUT);
        let outputs = vec![Output {
            path: path.clone(),
            bytes: b"<ResourceDictionary>\n</ResourceDictionary>\n".to_vec(),
        }];
        let crlf = b"<ResourceDictionary>\r\n</ResourceDictionary>\r\n";
        fs::create_dir_all(root.join(&path).parent().unwrap()).unwrap();
        fs::write(root.join(&path), crlf).unwrap();

        let stale = find_stale(&root, &outputs);
        let _ = fs::remove_dir_all(&root);

        assert!(stale.unwrap().is_empty());
    }
}
