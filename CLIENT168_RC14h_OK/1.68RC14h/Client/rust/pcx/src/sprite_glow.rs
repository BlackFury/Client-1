//! Legacy sprite lightening and edge glow; no Win32 or DirectDraw dependency.
use crate::{indexed::image_len, sprite_blend::disjoint};

#[repr(C)]
#[derive(Clone, Copy)]
pub struct GlowChannels {
    masks: [u32; 3],
    down: [u32; 3],
    up: [u32; 3],
}

impl GlowChannels {
    fn valid(&self) -> bool {
        let [r, g, b] = self.masks;
        self.masks.iter().all(|&m| m != 0 && m <= 0xffff)
            && r & g == 0 && r & b == 0 && g & b == 0
            && self.down.iter().all(|&n| n <= 8)
            && self.up.iter().all(|&n| n < 16)
    }

    fn unpack(&self, pixel: u16) -> [u32; 3] {
        self.masks.map(|mask| (u32::from(pixel) & mask) * 255 / mask)
    }

    fn pack(&self, rgb: [u32; 3]) -> u16 {
        let mut packed = 0u32;
        for i in 0..3 {
            packed += (rgb[i] >> self.down[i]) << self.up[i];
        }
        packed as u16
    }
}

fn glow_pixel(source: u16, dest: u16, radius: usize, edge: bool,
    copy: bool, channels: &GlowChannels) -> u16 {
    let source = channels.unpack(source);
    if radius > 0 && (copy || !edge) {
        return channels.pack(source);
    }
    let dest = channels.unpack(dest);
    let mut result = [0; 3];
    for i in 0..3 {
        result[i] = if radius == 0 {
            source[i].max(dest[i])
        } else {
            (dest[i] + source[i] / 3).min(255)
        };
    }
    channels.pack(result)
}

struct Source {
    ptr: *const u8,
    width: usize,
    height: usize,
    pitch: usize,
}

impl Source {
    // All coordinates passed by the validated rectangle/neighborhood are
    // within the source's initialized visible pixels. Never read row padding.
    unsafe fn pixel(&self, x: usize, y: usize) -> u16 {
        let offset = y * self.pitch + x * 2;
        u16::from_le(unsafe { self.ptr.add(offset).cast::<u16>().read_unaligned() })
    }

    // The historical glow ignores the central row AND column (diagonal
    // quarters only). Keep its two-pixel image border, but honor actual pitch
    // and also guard wider radii and very small sprites.
    unsafe fn needs_glow(&self, x: usize, y: usize, key: u16, radius: usize) -> bool {
        let margin = radius.max(2);
        if x < margin || y < margin ||
            x >= self.width.saturating_sub(margin) ||
            y >= self.height.saturating_sub(margin)
        {
            return true;
        }
        for yy in y - radius..=y + radius {
            if yy == y { continue; }
            for xx in x - radius..=x + radius {
                if xx != x && unsafe { self.pixel(xx, yy) } == key {
                    return true;
                }
            }
        }
        false
    }
}

/// Draw the legacy RGB16 glow into an already initialized background rectangle.
/// Source dimensions describe the complete surface (neighbor lookup may extend
/// outside the clip); destination starts at the clipped rectangle's top-left.
/// Radius 0 is max-per-channel lightening, positive radius is edge-only
/// additive glow, and nonzero copy selects the historical overlap mode.
///
/// # Safety
/// Caller must supply initialized visible pixels, valid disjoint locked
/// buffers, and a valid format descriptor for the whole call. Padding need
/// not be initialized. The source and destination may not be accessed
/// concurrently during the call.
#[no_mangle]
pub unsafe extern "C" fn t5c_sprite_glow_rgb16(
    source: *const u8, source_len: usize, source_pitch: usize,
    source_width: usize, source_height: usize,
    clip_x: usize, clip_y: usize, width: usize, height: usize,
    dest: *mut u8, dest_len: usize, dest_pitch: usize,
    color_key: u32, radius: u32, copy: u32, channels: *const GlowChannels,
) -> i32 {
    if source.is_null() || dest.is_null() || channels.is_null() ||
        source_len > isize::MAX as usize || dest_len > isize::MAX as usize ||
        !disjoint(source as usize, source_len, dest as usize, dest_len) ||
        radius > 16 || clip_x > source_width || clip_y > source_height ||
        width > source_width - clip_x || height > source_height - clip_y
    {
        return 0;
    }
    let Some(source_required) = image_len(source_width, source_height, source_pitch, 2) else {
        return 0;
    };
    let Some(dest_required) = image_len(width, height, dest_pitch, 2) else {
        return 0;
    };
    if source_len < source_required || dest_len < dest_required {
        return 0;
    }
    let channels = unsafe { channels.read_unaligned() };
    if !channels.valid() {
        return 0;
    }
    let radius = radius as usize;
    let source = Source { ptr: source, width: source_width, height: source_height,
        pitch: source_pitch };
    for row in 0..height {
        for col in 0..width {
            let x = clip_x + col;
            let y = clip_y + row;
            let s = unsafe { source.pixel(x, y) };
            if u32::from(s) == color_key {
                continue;
            }
            let edge = radius > 0 && copy == 0 &&
                unsafe { source.needs_glow(x, y, color_key as u16, radius) };
            let dptr = unsafe { dest.add(row * dest_pitch + col * 2).cast::<u16>() };
            // Both the input and destination contain little-endian RGB16.
            let d = u16::from_le(unsafe { dptr.read_unaligned() });
            let result = glow_pixel(s, d, radius, edge, copy != 0, &channels);
            unsafe { dptr.write_unaligned(result.to_le()) };
        }
    }
    1
}

#[cfg(test)]
mod tests {
    use super::*;
    const RGB565: GlowChannels = GlowChannels {
        masks: [0xf800, 0x07e0, 0x001f], down: [3, 2, 3], up: [11, 5, 0],
    };
    const RGB555: GlowChannels = GlowChannels {
        masks: [0x7c00, 0x03e0, 0x001f], down: [3, 3, 3], up: [10, 5, 0],
    };
    fn put(bytes: &mut [u8], pitch: usize, x: usize, y: usize, pixel: u16) {
        let offset = y * pitch + x * 2;
        bytes[offset..offset+2].copy_from_slice(&pixel.to_le_bytes());
    }
    fn get(bytes: &[u8]) -> u16 {
        u16::from_le_bytes([bytes[0], bytes[1]])
    }
    #[test]
    fn legacy_max_and_overlap_colors_match_both_formats() {
        assert_eq!(glow_pixel(0xf800, 0x07e0, 0, false, false, &RGB565), 0xffe0);
        assert_eq!(glow_pixel(0x7c00, 0x03e0, 0, false, false, &RGB555), 0x7fe0);
        assert_eq!(glow_pixel(0xf800, 0x001f, 2, true, false, &RGB565), 0x501f);
        assert_eq!(glow_pixel(0xf800, 0x001f, 2, true, true, &RGB565), 0xf800);
        assert_eq!(glow_pixel(0xffff, 0xffff, 2, true, false, &RGB565), 0xffff);
        // Exhaustively check the historic normalize/quantize round trip.
        for pixel in 0..=u16::MAX {
            assert_eq!(glow_pixel(pixel, 0, 2, false, false, &RGB565), pixel);
            assert_eq!(glow_pixel(pixel, 0, 2, false, true, &RGB555), pixel & 0x7fff);
        }
    }

    #[test]
    fn padded_neighbor_search_respects_clip_diagonals_and_key() {
        let mut source = [0; 112]; // 7*16, each row has two padding bytes (key color).
        for y in 0..7 {
            for x in 0..7 { put(&mut source, 16, x, y, 0xf800); }
        }
        let call = |src: &[u8], dst: &mut [u8], x, y, copy| unsafe {
            t5c_sprite_glow_rgb16(src.as_ptr(), src.len(), 16, 7, 7,
                x, y, 1, 1, dst.as_mut_ptr(), dst.len(), 4, 0, 2, copy, &RGB565)
        };
        let mut dest = [31, 0, 0xa5, 0xa5];
        assert_eq!(call(&source, &mut dest, 3, 3, 0), 1);
        assert_eq!(get(&dest), 0xf800); // padding must NOT trigger glow.
        put(&mut source, 16, 3, 1, 0); // central column is ignored.
        dest[..2].copy_from_slice(&0x001fu16.to_le_bytes());
        assert_eq!(call(&source, &mut dest, 3, 3, 0), 1);
        assert_eq!(get(&dest), 0xf800);
        put(&mut source, 16, 1, 1, 0); // a diagonal outside the clip triggers glow.
        dest[..2].copy_from_slice(&0x001fu16.to_le_bytes());
        assert_eq!(call(&source, &mut dest, 3, 3, 0), 1);
        assert_eq!(get(&dest), 0x501f);
        assert_eq!(call(&source, &mut dest, 3, 3, 1), 1);
        assert_eq!(get(&dest), 0xf800);
        assert_eq!(call(&source, &mut dest, 1, 1, 0), 1); // transparent pixel leaves dest unchanged.
        assert_eq!(dest, [0, 248, 0xa5, 0xa5]);
    }

    // Independent reproduction of the previous C++ per-channel arithmetic.
    fn legacy_reference(s: u16, d: u16, radius: usize, edge: bool,
        overlap: bool, format: GlowChannels) -> u16 {
        let c = |i: usize| {
            let mask = format.masks[i];
            let sv = (u32::from(s) & mask) * 255 / mask;
            let dv = (u32::from(d) & mask) * 255 / mask;
            let byte = if radius == 0 {
                if sv > dv { sv } else { dv }
            } else if edge && !overlap {
                let v = dv + sv / 3;
                if v > 255 { 255 } else { v }
            } else { sv };
            (byte >> format.down[i]) << format.up[i]
        };
        (c(0) + c(1) + c(2)) as u16
    }

    #[test]
    fn compares_legacy_lightening_and_glow_over_random_colors() {
        let mut state = 0x7ad31ca0u32;
        let mut next = || {
            state = state.wrapping_mul(1664525).wrapping_add(1013904223);
            (state >> 16) as u16
        };
        for format in [RGB565, RGB555] {
            for _ in 0..4096 {
                let source = next();
                let dest = next();
                for (radius, edge, overlap) in [(0, false, false), (2, true, false),
                    (2, false, false), (2, true, true)] {
                    assert_eq!(glow_pixel(source, dest, radius, edge, overlap, &format),
                        legacy_reference(source, dest, radius, edge, overlap, format));
                }
            }
        }
    }

    #[test]
    fn multiple_clipped_rows_preserve_destination_stride() {
        let mut source = [0; 30];
        put(&mut source, 10, 1, 1, 0xf800);
        put(&mut source, 10, 2, 1, 0);
        put(&mut source, 10, 1, 2, 0x001f);
        put(&mut source, 10, 2, 2, 0x07e0);
        let mut dest = [224, 7, 0x34, 0x12, 0xa5, 0xa5, 0xa5, 0xa5,
                        0, 248, 0, 248, 0xa5];
        assert_eq!(unsafe {
            t5c_sprite_glow_rgb16(source.as_ptr(), source.len(), 10, 4, 3,
                1, 1, 2, 2, dest.as_mut_ptr(), dest.len(), 8, 0, 0, 0, &RGB565)
        }, 1);
        assert_eq!(dest, [224, 255, 0x34, 0x12, 0xa5, 0xa5, 0xa5, 0xa5,
                          31, 248, 224, 255, 0xa5]);
    }

    #[test]
    fn tiny_sprite_and_invalid_parameters_do_not_overrun() {
        let source = [0, 248];
        let mut dest = [31, 0, 0xa5, 0xa5];
        let call = |dst: &mut [u8], width, radius, channels| unsafe {
            t5c_sprite_glow_rgb16(source.as_ptr(), 2, 2, 1, 1, 0, 0,
                width, 1, dst.as_mut_ptr(), dst.len(), 4, 0, radius, 0, channels)
        };
        assert_eq!(call(&mut dest, 1, 2, &RGB565), 1);
        assert_eq!(dest, [31, 80, 0xa5, 0xa5]);
        assert_eq!(call(&mut dest, 2, 2, &RGB565), 0);
        assert_eq!(call(&mut dest, 1, 17, &RGB565), 0);
        let invalid = GlowChannels { masks: [0, 0x07e0, 31], ..RGB565 };
        assert_eq!(call(&mut dest, 1, 2, &invalid), 0);
        let ptr = dest.as_mut_ptr();
        assert_eq!(unsafe {
            t5c_sprite_glow_rgb16(ptr, 4, 4, 1, 1, 0, 0, 1, 1,
                ptr, 4, 4, 0, 2, 0, &RGB565)
        }, 0);
        assert_eq!(dest, [31, 80, 0xa5, 0xa5]);
    }
}
