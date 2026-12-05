//! Minimal ICO container writer for PNG-compressed entries (Windows Vista and later).

/// One ICO entry: a square image of `size` px and its PNG bytes.
pub struct IconImage {
    pub size: u32,
    pub png: Vec<u8>,
}

/// Size of the ICONDIR header in bytes.
const ICONDIR_LEN: usize = 6;
/// Size of one ICONDIRENTRY in bytes.
const ICONDIRENTRY_LEN: usize = 16;

/// Encodes an icon file. Every entry is a PNG. The ICO format stores a 256 px edge as 0,
/// so the width and height bytes use 0 for it.
pub fn encode_ico(images: &[IconImage]) -> Vec<u8> {
    let count = u16::try_from(images.len()).expect("an ICO file holds at most 65535 images");
    let payload_start = ICONDIR_LEN + ICONDIRENTRY_LEN * images.len();
    let total = payload_start + images.iter().map(|image| image.png.len()).sum::<usize>();

    let mut out = Vec::with_capacity(total);
    // ICONDIR: reserved (0), type (1 = icon), number of images.
    out.extend_from_slice(&0u16.to_le_bytes());
    out.extend_from_slice(&1u16.to_le_bytes());
    out.extend_from_slice(&count.to_le_bytes());

    // One ICONDIRENTRY per image, in order; the payloads follow in the same order.
    let mut offset = payload_start;
    for image in images {
        debug_assert!((1..=256).contains(&image.size), "ICO sizes are 1 to 256 px");
        let dimension = u8::try_from(image.size).unwrap_or(0);
        let length = u32::try_from(image.png.len()).expect("PNG payload exceeds 4 GiB");
        let position = u32::try_from(offset).expect("ICO file exceeds 4 GiB");
        out.push(dimension); // width
        out.push(dimension); // height
        out.push(0); // colour count: 0 means 256 or more colours
        out.push(0); // reserved
        out.extend_from_slice(&1u16.to_le_bytes()); // colour planes
        out.extend_from_slice(&32u16.to_le_bytes()); // bits per pixel
        out.extend_from_slice(&length.to_le_bytes()); // payload length
        out.extend_from_slice(&position.to_le_bytes()); // payload offset
        offset += image.png.len();
    }
    for image in images {
        out.extend_from_slice(&image.png);
    }
    out
}

/// One entry read back from an icon file, with 0 widths and heights mapped to 256.
#[cfg(test)]
pub struct ParsedEntry {
    pub width: u32,
    pub height: u32,
    pub bit_count: u16,
    pub data: Vec<u8>,
}

/// Parses an icon file written by `encode_ico`, checking the ICONDIR header.
#[cfg(test)]
pub fn parse_ico(bytes: &[u8]) -> Vec<ParsedEntry> {
    let read_u16 = |at: usize| u16::from_le_bytes([bytes[at], bytes[at + 1]]);
    let read_u32 =
        |at: usize| u32::from_le_bytes([bytes[at], bytes[at + 1], bytes[at + 2], bytes[at + 3]]);
    let dimension = |raw: u8| if raw == 0 { 256 } else { u32::from(raw) };

    assert_eq!(read_u16(0), 0, "reserved field must be 0");
    assert_eq!(read_u16(2), 1, "type must be 1 (icon)");
    let count = usize::from(read_u16(4));

    (0..count)
        .map(|index| {
            let entry = ICONDIR_LEN + index * ICONDIRENTRY_LEN;
            let length = usize::try_from(read_u32(entry + 8)).unwrap();
            let offset = usize::try_from(read_u32(entry + 12)).unwrap();
            ParsedEntry {
                width: dimension(bytes[entry]),
                height: dimension(bytes[entry + 1]),
                bit_count: read_u16(entry + 6),
                data: bytes[offset..offset + length].to_vec(),
            }
        })
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    const PNG_SIGNATURE: [u8; 8] = [0x89, b'P', b'N', b'G', 0x0d, 0x0a, 0x1a, 0x0a];

    #[test]
    fn header_lists_nine_entries_with_256_stored_as_zero() {
        let sizes = [16u32, 20, 24, 32, 40, 48, 64, 128, 256];
        let images: Vec<IconImage> = sizes
            .iter()
            .map(|&size| {
                let mut png = PNG_SIGNATURE.to_vec();
                png.extend_from_slice(&size.to_be_bytes());
                IconImage { size, png }
            })
            .collect();

        let bytes = encode_ico(&images);
        let entries = parse_ico(&bytes);

        assert_eq!(entries.len(), 9);
        let widths: Vec<u32> = entries.iter().map(|entry| entry.width).collect();
        assert_eq!(widths, sizes.to_vec());
        for (entry, image) in entries.iter().zip(&images) {
            assert_eq!(entry.height, entry.width);
            assert_eq!(entry.bit_count, 32);
            assert_eq!(entry.data, image.png);
        }
        // Raw byte check for the 256 px entry (the last one): width and height are stored as 0.
        let last_entry = ICONDIR_LEN + 8 * ICONDIRENTRY_LEN;
        assert_eq!(bytes[last_entry], 0);
        assert_eq!(bytes[last_entry + 1], 0);
    }
}
