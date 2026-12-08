//! The macOS app icon set: an asset catalog with one `AppIcon.appiconset` of the ten PNGs of a macOS icon.
//!
//! Sizes up to `SMALL_MASTER_MAX` px come from the small master (thicker stroke, fewer peaks), as the design
//! package asks for 16 to 32 px. Larger sizes come from the macOS master, the dark rounded plate on the 1024 px
//! grid, which carries its own transparent margin: no second plate or margin is added here.

use std::path::PathBuf;

use crate::{raster, Output, Result};

/// Folder of the asset catalog, relative to the repository root.
pub const CATALOG_DIR: &str = "native/macos/Vitalis/Assets.xcassets";
/// Folder of the icon set inside the catalog.
pub const ICON_SET_DIR: &str = "native/macos/Vitalis/Assets.xcassets/AppIcon.appiconset";

/// Sizes up to and including this one (in pixels) are drawn from the small master.
pub const SMALL_MASTER_MAX: u32 = 32;

/// One image of the icon set: its size in points, its scale and the resulting size in pixels.
struct Slot {
    points: u32,
    scale: u32,
}

impl Slot {
    fn pixels(&self) -> u32 {
        self.points * self.scale
    }

    fn file_name(&self) -> String {
        format!("icon_{0}x{0}@{1}x.png", self.points, self.scale)
    }
}

/// The ten images of a macOS icon, in catalog order.
const SLOTS: [Slot; 10] = [
    Slot {
        points: 16,
        scale: 1,
    },
    Slot {
        points: 16,
        scale: 2,
    },
    Slot {
        points: 32,
        scale: 1,
    },
    Slot {
        points: 32,
        scale: 2,
    },
    Slot {
        points: 128,
        scale: 1,
    },
    Slot {
        points: 128,
        scale: 2,
    },
    Slot {
        points: 256,
        scale: 1,
    },
    Slot {
        points: 256,
        scale: 2,
    },
    Slot {
        points: 512,
        scale: 1,
    },
    Slot {
        points: 512,
        scale: 2,
    },
];

/// Contents of `Assets.xcassets/Contents.json`.
fn catalog_contents() -> String {
    "{\n  \"info\" : {\n    \"author\" : \"xcode\",\n    \"version\" : 1\n  }\n}\n".to_string()
}

/// Contents of `AppIcon.appiconset/Contents.json`.
fn icon_set_contents() -> String {
    let mut text = String::from("{\n  \"images\" : [\n");
    for (index, slot) in SLOTS.iter().enumerate() {
        text.push_str(&format!(
            "    {{\n      \"filename\" : \"{}\",\n      \"idiom\" : \"mac\",\n      \"scale\" : \"{}x\",\n      \"size\" : \"{}x{}\"\n    }}",
            slot.file_name(),
            slot.scale,
            slot.points,
            slot.points
        ));
        text.push_str(if index + 1 < SLOTS.len() { ",\n" } else { "\n" });
    }
    text.push_str(
        "  ],\n  \"info\" : {\n    \"author\" : \"xcode\",\n    \"version\" : 1\n  }\n}\n",
    );
    text
}

/// Renders the catalog files from the two master SVGs.
pub fn generate(macos_master: &[u8], small_master: &[u8]) -> Result<Vec<Output>> {
    let mut outputs = vec![
        Output {
            path: PathBuf::from(CATALOG_DIR).join("Contents.json"),
            bytes: catalog_contents().into_bytes(),
        },
        Output {
            path: PathBuf::from(ICON_SET_DIR).join("Contents.json"),
            bytes: icon_set_contents().into_bytes(),
        },
    ];
    for slot in &SLOTS {
        let size = slot.pixels();
        let source = if size <= SMALL_MASTER_MAX {
            small_master
        } else {
            macos_master
        };
        outputs.push(Output {
            path: PathBuf::from(ICON_SET_DIR).join(slot.file_name()),
            bytes: raster::render_png(source, size)?,
        });
    }
    Ok(outputs)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_ten_slots_have_the_pixel_sizes_of_a_macos_icon() {
        let sizes: Vec<u32> = SLOTS.iter().map(Slot::pixels).collect();
        assert_eq!(sizes, [16, 32, 32, 64, 128, 256, 256, 512, 512, 1024]);
    }

    #[test]
    fn the_icon_set_lists_every_file_it_names() {
        let contents = icon_set_contents();
        for slot in &SLOTS {
            assert!(contents.contains(&slot.file_name()), "{}", slot.file_name());
        }
        assert_eq!(contents.matches("\"idiom\" : \"mac\"").count(), 10);
    }
}
