//! Legacy RGB565 source-over interpolation with a transparent color key.
//! DirectDraw does not appear here: the caller supplies locked pixel rows.
use crate::indexed::image_len;
use std::slice;

#[inline]
fn blend_channel(source: u32, dest: u32, alpha: u32, paired: bool) -> u32 {
    // The historical packed two-pixel loop used a bias of 64, then
    // subtracted floor(alpha/4). This differs by one at some alpha values
    // from ordinary interpolation; keep its exact rounding.
    if paired {
        ((alpha * (source + 64 - dest)) >> 8) + dest - alpha / 4
    } else {
        (source * alpha + dest * (256 - alpha)) >> 8
    }
}

#[inline]
fn blend_pixel(source: u16, dest: u16, alpha: u32, paired: bool) -> u16 {
    let source = u32::from(source);
    let dest = u32::from(dest);
    let b = blend_channel(source & 31, dest & 31, alpha, paired);
    let g = blend_channel((source >> 5) & 63, (dest >> 5) & 63, alpha, paired);
    let r = blend_channel((source >> 11) & 31, (dest >> 11) & 31, alpha, paired);
    (b | (g << 5) | (r << 11)) as u16
}

fn blend_row(source: &[u8], dest: &mut [u8], alpha: u32, color_key: u32) {
    // The old loops processed the *first* pixel individually if the row
    // width was odd, then handled two pixels at a time for the rest.
    let odd = (source.len() / 2) % 2 != 0;
    for (x, (s, d)) in source.chunks_exact(2).zip(dest.chunks_exact_mut(2)).enumerate() {
        let s = u16::from_le_bytes([s[0], s[1]]);
        if u32::from(s) == color_key {
            continue;
        }
        let d0 = u16::from_le_bytes([d[0], d[1]]);
        d.copy_from_slice(&blend_pixel(s, d0, alpha, !odd || x != 0).to_le_bytes());
    }
}

pub(super) fn disjoint(source: usize, source_len: usize, dest: usize, dest_len: usize) -> bool {
    match (source.checked_add(source_len), dest.checked_add(dest_len)) {
        (Some(source_end), Some(dest_end)) => source_end <= dest || dest_end <= source,
        _ => false,
    }
}

/// Interpolates RGB565 sprite pixels with a color key and legacy 0..256 alpha.
/// Independent pitches are supported; bytes outside the visible rectangles
/// (including row padding) are never accessed or changed.
///
/// # Safety
/// Both pointers must reference valid buffers of the lengths given, and the
/// visible RGB565 pixels in both buffers must be initialized. The buffers must
/// not overlap or be accessed concurrently while blending. Padding bytes need
/// not be initialized. The owner must hold the surface locks for the call.
#[no_mangle]
pub unsafe extern "C" fn t5c_sprite_blend_rgb565(
    source: *const u8, source_len: usize, source_pitch: usize,
    dest: *mut u8, dest_len: usize, dest_pitch: usize,
    width: usize, height: usize, alpha: u16, color_key: u32,
) -> i32 {
    if source.is_null() || dest.is_null()
        || source_len > isize::MAX as usize || dest_len > isize::MAX as usize
        || !disjoint(source as usize, source_len, dest as usize, dest_len)
    {
        return 0;
    }
    let Some(source_required) = image_len(width, height, source_pitch, 2) else {
        return 0;
    };
    let Some(dest_required) = image_len(width, height, dest_pitch, 2) else {
        return 0;
    };
    if source_len < source_required || dest_len < dest_required {
        return 0;
    }
    let alpha = u32::from(alpha.min(256));
    if alpha == 0 {
        return 1;
    }
    let row_bytes = width * 2;
    for y in 0..height {
        // Construct row-only slices: DirectDraw's padding may be uninitialized.
        let s = unsafe { slice::from_raw_parts(source.add(y * source_pitch), row_bytes) };
        let d = unsafe { slice::from_raw_parts_mut(dest.add(y * dest_pitch), row_bytes) };
        blend_row(s, d, alpha, color_key);
    }
    1
}

#[cfg(test)]
mod tests {
    use super::*;

    // Exact unsigned DWORD arithmetic of the historical two-pixel C++ loop.
    fn legacy_pair(s: u32, d: u32, a: u32, key: u16) -> u32 {
        let key = u32::from(key);
        if s == (key | (key << 16)) {
            return d;
        }
        let channel = |shift: u32, mask: u32| {
            let sv = (s >> shift) & mask;
            let dv = (d >> shift) & mask;
            let bias = 64 | (64 << 16);
            let alpha_bias = a / 4 | ((a / 4) << 16);
            let value = (a.wrapping_mul((sv + bias).wrapping_sub(dv)) >> 8)
                .wrapping_add(dv).wrapping_sub(alpha_bias);
            (value & mask) << shift
        };
        let mut result = channel(0, 0x001f001f) | channel(5, 0x003f003f)
            | channel(11, 0x001f001f);
        if s >> 16 == key {
            result = (result & 0xffff) | (d & 0xffff0000);
        } else if s & 0xffff == key {
            result = (result & 0xffff0000) | (d & 0xffff);
        }
        result
    }

    fn legacy_single(s: u16, d: u16, a: u32) -> u16 {
        let s = u32::from(s);
        let d = u32::from(d);
        let channel = |shift: u32, mask: u32| {
            let sv = (s >> shift) & mask;
            let dv = (d >> shift) & mask;
            ((a.wrapping_mul(sv.wrapping_sub(dv)) >> 8).wrapping_add(dv)) << shift
        };
        (channel(0, 31) | channel(5, 63) | channel(11, 31)) as u16
    }

    #[test]
    fn matches_legacy_pixel_math_at_every_alpha() {
        let mut state = 0x71948b37u32;
        let mut next = || {
            state = state.wrapping_mul(1664525).wrapping_add(1013904223);
            state
        };
        for alpha in 0..=256 {
            for _ in 0..512 {
                let s = next();
                let d = next();
                let key = match next() % 3 {
                    0 => s as u16,
                    1 => (s >> 16) as u16,
                    _ => next() as u16,
                };
                let expected = legacy_pair(s, d, alpha, key);
                let mut actual = d.to_le_bytes();
                blend_row(&s.to_le_bytes(), &mut actual, alpha, u32::from(key));
                assert_eq!(u32::from_le_bytes(actual), expected);
                assert_eq!(blend_pixel(s as u16, d as u16, alpha, false),
                    legacy_single(s as u16, d as u16, alpha));
            }
        }
        let mut actual = [7, 8, 9, 10];
        blend_row(&[31, 0, 31, 0], &mut actual, 140, 31);
        assert_eq!(actual, [7, 8, 9, 10]);
    }

    #[test]
    fn odd_row_preserves_the_old_distinct_first_pixel_rounding() {
        let source = [0; 6];
        let mut dest = [1, 0, 1, 0, 1, 0];
        blend_row(&source, &mut dest, 1, 0xffff);
        assert_eq!(dest, [0, 0, 1, 0, 1, 0]);
    }

    #[test]
    fn clips_to_visible_rows_and_preserves_padding() {
        let source = [0, 248, 224, 7, 31, 0, 0xaa, 0xbb,
                      31, 0, 255, 255, 0, 248];
        let mut dest = [0, 0, 0x34, 0x12, 0, 0, 0xa5, 0xa5, 0xa5, 0xa5,
                        0, 0, 0, 0, 0, 0, 0xa5];
        let result = unsafe {
            t5c_sprite_blend_rgb565(source.as_ptr(), source.len(), 8,
                dest.as_mut_ptr(), dest.len(), 10, 3, 2, 128, 0x07e0)
        };
        assert_eq!(result, 1);
        assert_eq!(dest, [0, 120, 0x34, 0x12, 15, 0, 0xa5, 0xa5, 0xa5, 0xa5,
                          15, 0, 0xef, 0x7b, 0, 120, 0xa5]);
    }

    #[test]
    fn one_pixel_and_alpha_limits_do_not_touch_neighbors() {
        let source = [0, 248, 31, 0];
        let mut dest = [31, 0, 0xfe, 0xca];
        let mut call = |alpha| unsafe {
            t5c_sprite_blend_rgb565(source.as_ptr(), source.len(), 4,
                dest.as_mut_ptr(), dest.len(), 4, 1, 1, alpha, 0xffff)
        };
        assert_eq!(call(0), 1);
        assert_eq!(call(400), 1);
        assert_eq!(dest, [0, 248, 0xfe, 0xca]);
    }

    #[test]
    fn invalid_lengths_pitches_dimensions_and_aliases_do_not_write() {
        let source = [0; 8];
        let mut dest = [0xa5; 8];
        for (src_len, dst_len, src_pitch, dst_pitch, width, height) in [
            (7, 8, 4, 4, 2, 2), (8, 7, 4, 4, 2, 2),
            (8, 8, 3, 4, 2, 2), (8, 8, 4, 3, 2, 2),
            (8, 8, 4, 4, 0, 2), (8, 8, 4, 4, 2, 0),
            (8, 8, 4, 4, usize::MAX, 2), (8, 8, usize::MAX, 4, 2, 2),
        ] {
            assert_eq!(unsafe {
                t5c_sprite_blend_rgb565(source.as_ptr(), src_len, src_pitch,
                    dest.as_mut_ptr(), dst_len, dst_pitch, width, height, 128, 0)
            }, 0);
            assert_eq!(dest, [0xa5; 8]);
        }
        let ptr = dest.as_mut_ptr();
        assert_eq!(unsafe {
            t5c_sprite_blend_rgb565(ptr, 4, 4, ptr.add(2), 4, 4, 2, 1, 128, 0)
        }, 0);
        assert_eq!(unsafe {
            t5c_sprite_blend_rgb565(std::ptr::null(), 8, 4, ptr, 8, 4, 2, 2, 128, 0)
        }, 0);
        assert_eq!(dest, [0xa5; 8]);
    }
}
