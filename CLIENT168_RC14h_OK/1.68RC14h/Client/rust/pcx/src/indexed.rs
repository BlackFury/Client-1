//! Shared conversion of 8-bit indexed images to little-endian 16-bit surfaces.
use std::{mem::MaybeUninit, slice};

pub(super) const PALETTE_SIZE: usize = 256 * 3;

pub(super) fn palette_table(
    palette: &[u8],
    shifts: [(u32, u32); 3],
) -> Option<[[u8; 2]; 256]> {
    if palette.len() != PALETTE_SIZE || shifts.iter().any(|&(down, up)| down >= 32 || up >= 32) {
        return None;
    }
    let mut table = [[0; 2]; 256];
    for (color, rgb) in table.iter_mut().zip(palette.chunks_exact(3)) {
        // Match the client's historical unsigned WORD conversion, including
        // truncation to 16 bits. The normal RGB555/565 channels do not overlap.
        let packed = rgb.iter().zip(shifts).fold(0u32, |value, (&component, (down, up))| {
            value.wrapping_add((u32::from(component) >> down) << up)
        });
        *color = (packed as u16).to_le_bytes();
    }
    Some(table)
}

// A buffer need only cover the visible bytes of the last row, not its padding.
pub(super) fn image_len(width: usize, height: usize, pitch: usize, bpp: usize) -> Option<usize> {
    let row_bytes = width.checked_mul(bpp)?;
    if width == 0 || height == 0 || pitch < row_bytes {
        return None;
    }
    (height - 1).checked_mul(pitch)?.checked_add(row_bytes)
}

fn blit_indexed_uninit(
    pixels: &[u8],
    stride: usize,
    output: &mut [MaybeUninit<u8>],
    pitch: usize,
    width: usize,
    height: usize,
    colors: &[[u8; 2]; 256],
) -> Option<()> {
    // Validate the entire rectangle before writing anything.
    if pixels.len() < image_len(width, height, stride, 1)?
        || output.len() < image_len(width, height, pitch, 2)?
    {
        return None;
    }
    for y in 0..height {
        let row = &pixels[y * stride..y * stride + width];
        let dest = &mut output[y * pitch..y * pitch + width * 2];
        for (pixel, &index) in dest.chunks_exact_mut(2).zip(row) {
            let [low, high] = colors[usize::from(index)];
            pixel[0].write(low);
            pixel[1].write(high);
        }
    }
    Some(())
}

// PCX uses an already-initialized owned output buffer. Reborrowing it as
// MaybeUninit is safe because we only write initialized bytes and no length changes.
pub(super) fn blit_indexed(
    pixels: &[u8],
    stride: usize,
    output: &mut [u8],
    pitch: usize,
    width: usize,
    height: usize,
    colors: &[[u8; 2]; 256],
) -> Option<()> {
    let output = unsafe {
        slice::from_raw_parts_mut(output.as_mut_ptr().cast::<MaybeUninit<u8>>(), output.len())
    };
    blit_indexed_uninit(pixels, stride, output, pitch, width, height, colors)
}

/// Converts a decoded sprite to a locked RGB16 surface using the client's
/// existing DirectDraw channel shifts. Source and destination padding is kept.
///
/// # Safety
/// All non-null pointers must reference valid buffers of the specified lengths.
/// The input buffers must be initialized; output bytes may be uninitialized.
/// The output buffer must not overlap either input. All buffers must remain
/// valid for the duration of this call, including the DirectDraw surface lock.
#[no_mangle]
pub unsafe extern "C" fn t5c_indexed_blit_rgb16(
    pixels: *const u8,
    pixels_len: usize,
    palette: *const u8,
    palette_len: usize,
    output: *mut u8,
    output_len: usize,
    width: usize,
    height: usize,
    stride: usize,
    pitch: usize,
    red_down: u32,
    red_up: u32,
    green_down: u32,
    green_up: u32,
    blue_down: u32,
    blue_up: u32,
) -> i32 {
    if pixels.is_null() || palette.is_null() || output.is_null()
        || pixels_len > isize::MAX as usize || output_len > isize::MAX as usize
        || palette_len != PALETTE_SIZE
    {
        return 0;
    }
    let pixels = unsafe { slice::from_raw_parts(pixels, pixels_len) };
    let palette = unsafe { slice::from_raw_parts(palette, palette_len) };
    let Some(colors) = palette_table(palette, [
        (red_down, red_up), (green_down, green_up), (blue_down, blue_up)
    ]) else {
        return 0;
    };
    // A newly allocated DirectDraw surface need not contain initialized bytes.
    let output = unsafe { slice::from_raw_parts_mut(output.cast::<MaybeUninit<u8>>(), output_len) };
    i32::from(blit_indexed_uninit(pixels, stride, output, pitch, width, height, &colors).is_some())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn all_indices_match_legacy_rgb555_and_rgb565() {
        let mut palette = [0; PALETTE_SIZE];
        for (i, rgb) in palette.chunks_exact_mut(3).enumerate() {
            rgb.copy_from_slice(&[i as u8, (255 - i) as u8, (i * 73) as u8]);
        }
        let source: Vec<u8> = (0..=255).collect();
        for (shifts, is_565) in [([(3, 10), (3, 5), (3, 0)], false), ([(3, 11), (2, 5), (3, 0)], true)] {
            let colors = palette_table(&palette, shifts).unwrap();
            let mut output = [0; 512];
            assert_eq!(blit_indexed(&source, 256, &mut output, 512, 256, 1, &colors), Some(()));
            for (i, rgb) in palette.chunks_exact(3).enumerate() {
                let r = u16::from(rgb[0]);
                let g = u16::from(rgb[1]);
                let b = u16::from(rgb[2]);
                let expected = if is_565 {
                    ((r >> 3) << 11) + ((g >> 2) << 5) + (b >> 3)
                } else {
                    ((r >> 3) << 10) + ((g >> 3) << 5) + (b >> 3)
                };
                assert_eq!(&output[i * 2..i * 2 + 2], &expected.to_le_bytes());
            }
        }
    }

    #[test]
    fn ffi_respects_sprite_stride_surface_pitch_and_last_row() {
        let mut palette = [0; PALETTE_SIZE];
        palette[3..12].copy_from_slice(&[255, 0, 0, 0, 255, 0, 0, 0, 255]);
        // Odd visible width, independently padded rows, no trailing padding.
        let source = [1, 2, 3, 99, 3, 2, 1];
        let mut dest = [0xa5; 14];
        let result = unsafe {
            t5c_indexed_blit_rgb16(
                source.as_ptr(), source.len(), palette.as_ptr(), palette.len(),
                dest.as_mut_ptr(), dest.len(), 3, 2, 4, 8, 3, 11, 2, 5, 3, 0,
            )
        };
        assert_eq!(result, 1);
        assert_eq!(dest, [0, 248, 224, 7, 31, 0, 165, 165, 31, 0, 224, 7, 0, 248]);
    }

    #[test]
    fn ffi_rejects_bad_buffers_before_writing() {
        let palette = [0; PALETTE_SIZE];
        let source = [0; 8];
        let mut dest = [0xa5; 16];
        for (src_len, pal_len, out_len, width, height, stride, pitch, down) in [
            (3, PALETTE_SIZE, 16, 3, 2, 4, 8, 3),
            (8, PALETTE_SIZE - 1, 16, 3, 2, 4, 8, 3),
            (8, PALETTE_SIZE, 13, 3, 2, 4, 8, 3),
            (8, PALETTE_SIZE, 16, 3, 2, 2, 8, 3),
            (8, PALETTE_SIZE, 16, 3, 2, 4, 5, 3),
            (8, PALETTE_SIZE, 16, 0, 2, 4, 8, 3),
            (8, PALETTE_SIZE, 16, 3, 0, 4, 8, 3),
            (8, PALETTE_SIZE, 16, usize::MAX, 2, usize::MAX, 8, 3),
            (8, PALETTE_SIZE, 16, 3, 2, 4, 8, 32),
        ] {
            let result = unsafe {
                t5c_indexed_blit_rgb16(
                    source.as_ptr(), src_len, palette.as_ptr(), pal_len,
                    dest.as_mut_ptr(), out_len, width, height, stride, pitch,
                    down, 11, 2, 5, 3, 0,
                )
            };
            assert_eq!(result, 0);
            assert_eq!(dest, [0xa5; 16]);
        }
    }
}
