use std::slice;

mod vorbis;
mod archive;
mod resource_index;
mod resource_cache;
mod sprite_resource;
mod world_capture;
mod asset_packs;
mod png_image;
mod reference_export;
mod zlib;
mod indexed;
mod nck;
mod nck_draw;
mod surface;
mod sprite_blend;
mod sprite_glow;
use indexed::{blit_indexed, image_len, palette_table, PALETTE_SIZE};

const HEADER_SIZE: usize = 128;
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
    if output.len() < image_len(width, height, pitch, 2)? {
        return None;
    }
    let colors = palette_table(image.palette, channels)?;
    blit_indexed(
        &image.pixels, image.stride, output, pitch,
        width.min(image.width), height.min(image.height), &colors,
    )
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

// Fill a logical screen with a PCX of any supported native dimensions, using
// a centered aspect-preserving crop and nearest-neighbor palette lookup.
// The original blit/crop ABI above remains unchanged for non-background callers.
fn fit_background(
    image: Image<'_>, output: &mut [u8], width: usize, height: usize, pitch: usize,
    masks: [u16; 3],
) -> Option<()> {
    if width > 4096 || height > 4096 || output.len() < image_len(width, height, pitch, 2)? {
        return None;
    }
    let [red, green, blue] = masks;
    if red & green != 0 || red & blue != 0 || green & blue != 0 {
        return None;
    }
    let colors = palette_table(image.palette, [channel(red)?, channel(green)?, channel(blue)?])?;
    // Decoded PCX dimensions are <= 65536; destination sides <= 4096.
    // Products are bounded below u32::MAX, including on the Win32 target.
    let mut cw = image.width;
    let mut ch = image.height;
    if image.width * height > image.height * width {
        cw = (image.height * width / height).max(1);
    } else {
        ch = (image.width * height / width).max(1);
    }
    let left = (image.width - cw) / 2;
    let top = (image.height - ch) / 2;
    // Center-of-pixel sampling without reading PCX row padding.
    for y in 0..height {
        let sy = top + (2 * y + 1) * ch / (2 * height);
        let source = &image.pixels[sy * image.stride..sy * image.stride + image.width];
        let dest = &mut output[y * pitch..y * pitch + width * 2];
        for (x, pixel) in dest.chunks_exact_mut(2).enumerate() {
            let sx = left + (2 * x + 1) * cw / (2 * width);
            pixel.copy_from_slice(&colors[usize::from(source[sx])]);
        }
    }
    Some(())
}

/// Decodes a PCX into a full 16-bit background, covering the destination
/// with an aspect-preserving center crop.
/// # Safety
/// Both buffers must be initialized, valid and disjoint for their lengths.
#[no_mangle]
pub unsafe extern "C" fn t5c_pcx_fit_rgb16(
    input: *const u8, input_len: usize, output: *mut u8, output_len: usize,
    width: usize, height: usize, pitch: usize, red: u16, green: u16, blue: u16,
) -> i32 {
    if input.is_null() || output.is_null() || input_len > isize::MAX as usize
        || output_len > isize::MAX as usize
        || !sprite_blend::disjoint(input as usize, input_len, output as usize, output_len)
    {
        return 0;
    }
    let input = unsafe { slice::from_raw_parts(input, input_len) };
    let Some(image) = decode(input) else { return 0; };
    let output = unsafe { slice::from_raw_parts_mut(output, output_len) };
    i32::from(fit_background(image, output, width, height, pitch, [red, green, blue]).is_some())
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
    fn fits_a_background_by_center_cropping_and_preserves_padding() {
        let mut pcx = fixture(&[]);
        pcx[2] = 0; // raw, 4x4 pixels with stride 4
        pcx[8] = 3;
        pcx[10] = 3;
        pcx.splice(HEADER_SIZE..HEADER_SIZE, [
            1, 1, 1, 1,
            2, 1, 2, 1,
            3, 2, 3, 2,
            1, 1, 1, 1,
        ]);
        let mut output = [0xa5; 20];
        assert_eq!(fit_background(decode(&pcx).unwrap(), &mut output, 4, 2, 10,
            [0xf800, 0x07e0, 0x001f]), Some(()));
        assert_eq!(output, [224, 7, 0, 248, 224, 7, 0, 248, 165, 165,
                            31, 0, 224, 7, 31, 0, 224, 7, 165, 165]);
        let mut scaled = [0; 8];
        assert_eq!(fit_background(decode(&pcx).unwrap(), &mut scaled, 2, 2, 4,
            [0xf800, 0x07e0, 0x001f]), Some(()));
        assert_eq!(scaled, [0, 248, 0, 248, 0, 248, 0, 248]);
    }

    #[test]
    fn fitted_pcx_matches_native_pixels_and_rejects_bad_geometry() {
        let pcx = fixture(&[1, 0xc2, 2, 3, 0xc4, 3]);
        let mut original = [0xa5; 16];
        let mut fitted = original;
        let masks = [0xf800, 0x07e0, 0x001f];
        assert_eq!(blit(decode(&pcx).unwrap(), &mut original, 3, 2, 8, masks), Some(()));
        assert_eq!(fit_background(decode(&pcx).unwrap(), &mut fitted, 3, 2, 8, masks), Some(()));
        assert_eq!(original, fitted);
        assert!(fit_background(decode(&pcx).unwrap(), &mut fitted, 3, 2, 5, masks).is_none());
        assert!(fit_background(decode(&pcx).unwrap(), &mut fitted, 0, 2, 8, masks).is_none());
        assert!(fit_background(decode(&pcx).unwrap(), &mut fitted, 3, 2, 8, [31, 31, 31]).is_none());
        assert_eq!(original, fitted);
        let mut via_abi = [0xa5; 16];
        assert_eq!(unsafe {t5c_pcx_fit_rgb16(pcx.as_ptr(), pcx.len(), via_abi.as_mut_ptr(),
            via_abi.len(), 3, 2, 8, masks[0], masks[1], masks[2])}, 1);
        assert_eq!(via_abi, original);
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
