use std::slice;

const HEADER_SIZE: usize = 128;
const PALETTE_SIZE: usize = 768;
const MAX_DECODED_BYTES: usize = 16 * 1024 * 1024;

struct Image<'a> {
    width: usize,
    height: usize,
    stride: usize,
    pixels: Vec<u8>,
    palette: &'a [u8],
}

fn decode(data: &[u8]) -> Option<Image<'_>> {
    let (header, data) = data.split_at_checked(HEADER_SIZE)?;
    if header[0] != 10 || header[1] != 5 || header[3] != 8 || header[65] != 1 {
        return None;
    }

    let word = |offset| u16::from_le_bytes([header[offset], header[offset + 1]]) as usize;
    let width = word(8).checked_sub(word(4))? + 1;
    let height = word(10).checked_sub(word(6))? + 1;
    let stride = word(66);
    let pixel_count = stride.checked_mul(height)?;
    if stride < width || pixel_count > MAX_DECODED_BYTES {
        return None;
    }

    let (encoded, palette) = data.split_at_checked(data.len().checked_sub(PALETTE_SIZE + 1)?)?;
    let (&12, palette) = palette.split_first()? else {
        return None;
    };

    let pixels = match header[2] {
        0 => encoded.get(..pixel_count)?.to_vec(),
        1 => {
            let mut pixels = Vec::new();
            pixels.try_reserve_exact(pixel_count).ok()?;
            let mut encoded = encoded.iter().copied();
            while pixels.len() < pixel_count {
                let value = encoded.next()?;
                let (count, index) = if value & 0xc0 == 0xc0 {
                    (usize::from(value & 0x3f), encoded.next()?)
                } else {
                    (1, value)
                };
                if count == 0 || count > pixel_count - pixels.len() {
                    return None;
                }
                pixels.resize(pixels.len() + count, index);
            }
            pixels
        }
        _ => return None,
    };

    Some(Image {
        width,
        height,
        stride,
        pixels,
        palette,
    })
}

fn channel(mask: u16) -> Option<(u32, u32)> {
    let bits = mask.count_ones();
    let shift = mask.trailing_zeros();
    if !(1..=8).contains(&bits) || mask >> shift != (1 << bits) - 1 {
        return None;
    }
    Some((8 - bits, shift))
}

fn blit(
    image: Image<'_>,
    output: &mut [u8],
    width: usize,
    height: usize,
    pitch: usize,
    masks: [u16; 3],
) -> Option<()> {
    let [red, green, blue] = masks;
    if red & green != 0 || red & blue != 0 || green & blue != 0 {
        return None;
    }
    let channels = [channel(red)?, channel(green)?, channel(blue)?];
    let row_bytes = width.checked_mul(2)?;
    let needed = height
        .checked_sub(1)?
        .checked_mul(pitch)?
        .checked_add(row_bytes)?;
    if width == 0 || pitch < row_bytes || output.len() < needed {
        return None;
    }

    let mut colors = [[0; 2]; 256];
    for (color, rgb) in colors.iter_mut().zip(image.palette.chunks_exact(3)) {
        let mut packed = 0u16;
        for (&component, (down, up)) in rgb.iter().zip(channels) {
            packed |= (u16::from(component) >> down) << up;
        }
        *color = packed.to_le_bytes();
    }

    for (y, row) in image
        .pixels
        .chunks_exact(image.stride)
        .take(height.min(image.height))
        .enumerate()
    {
        let visible = width.min(image.width);
        let output = &mut output[y * pitch..y * pitch + visible * 2];
        for (pixel, &index) in output.chunks_exact_mut(2).zip(&row[..visible]) {
            pixel.copy_from_slice(&colors[usize::from(index)]);
        }
    }
    Some(())
}

/// Decodes a PCX into the visible portion of a locked 16-bit DirectDraw surface.
///
/// # Safety
/// Both pointers must reference valid, disjoint memory ranges of the specified lengths.
/// The caller owns the buffers and must keep the surface locked for the whole call.
#[no_mangle]
pub unsafe extern "C" fn t5c_pcx_blit_rgb16(
    input: *const u8,
    input_len: usize,
    output: *mut u8,
    output_len: usize,
    width: usize,
    height: usize,
    pitch: usize,
    red: u16,
    green: u16,
    blue: u16,
) -> i32 {
    if input.is_null()
        || output.is_null()
        || input_len > isize::MAX as usize
        || output_len > isize::MAX as usize
    {
        return 0;
    }
    let input = unsafe { slice::from_raw_parts(input, input_len) };
    let Some(image) = decode(input) else {
        return 0;
    };
    let output = unsafe { slice::from_raw_parts_mut(output, output_len) };
    i32::from(blit(image, output, width, height, pitch, [red, green, blue]).is_some())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn fixture(encoded: &[u8]) -> Vec<u8> {
        let mut pcx = vec![0; HEADER_SIZE];
        pcx[..4].copy_from_slice(&[10, 5, 1, 8]);
        pcx[8] = 2;  // 3 pixels with an extra byte of scanline padding.
        pcx[10] = 1; // 2 scanlines.
        pcx[65] = 1;
        pcx[66] = 4;
        pcx.extend_from_slice(encoded);
        pcx.push(12);
        let mut palette = [0; PALETTE_SIZE];
        palette[3..12].copy_from_slice(&[255, 0, 0, 0, 255, 0, 0, 0, 255]);
        pcx.extend_from_slice(&palette);
        pcx
    }

    #[test]
    fn converts_colors_and_preserves_surface_pitch_and_crop() {
        let pcx = fixture(&[1, 0xc2, 2, 3, 0xc4, 3]);
        let mut output = [0xa5; 16];
        assert_eq!(
            blit(decode(&pcx).unwrap(), &mut output, 2, 2, 8, [0xf800, 0x07e0, 0x001f]),
            Some(())
        );
        assert_eq!(output, [0, 248, 224, 7, 165, 165, 165, 165, 31, 0, 31, 0, 165, 165, 165, 165]);

        let mut rgb555 = [0; 6];
        assert_eq!(
            blit(decode(&pcx).unwrap(), &mut rgb555, 3, 1, 6, [0x7c00, 0x03e0, 0x001f]),
            Some(())
        );
        assert_eq!(rgb555, [0, 124, 224, 3, 224, 3]);
    }

    #[test]
    fn rejects_invalid_or_incomplete_images_and_surfaces() {
        for encoded in [&[0xc0, 1][..], &[0xc9, 1], &[0xc8], &[0xc7, 1]] {
            assert!(decode(&fixture(encoded)).is_none());
        }
        let mut pcx = fixture(&[0xc8, 1]);
        let mut output = [0xa5; 12];
        assert_eq!(blit(decode(&pcx).unwrap(), &mut output, 3, 2, 5, [0xf800, 0x07e0, 0x001f]), None);
        assert_eq!(output, [0xa5; 12]);
        pcx.truncate(pcx.len() - 1);
        assert!(decode(&pcx).is_none());
    }
}
