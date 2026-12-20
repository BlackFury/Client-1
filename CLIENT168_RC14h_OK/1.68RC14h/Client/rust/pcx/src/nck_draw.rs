//! Direct rendering of NCK runs into a borrowed RGB16 buffer, no graphics API.
use crate::indexed::{image_len, PALETTE_SIZE};
use crate::nck::{read_chunk, Run};
use std::{mem::MaybeUninit, slice};

const MIRROR: u32 = 1;
const OUTLINE: u32 = 2;
const INVISIBLE: u32 = 4;
const OVERLAP: u32 = 8;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct NckDrawParams {
    pub anchor_x: i32,
    pub anchor_y: i32,
    // Source coordinates in drawing order (in mirror mode from the right).
    pub clip_start: i32,
    pub clip_end: i32,
    // Absolute destination y coordinates, exclusive at the bottom.
    pub clip_top: i32,
    pub clip_bottom: i32,
    pub sprite_height: u32,
    pub flags: u32,
    pub outline_color: u32,
    pub down: [u32; 3],
    pub up: [u32; 3],
}

struct Target<'a> {
    bytes: &'a mut [MaybeUninit<u8>],
    width: usize,
    height: usize,
    pitch: usize,
    wrote: bool,
}

impl Target<'_> {
    fn put(&mut self, x: i64, y: usize, color: [u8; 2]) {
        if x < 0 || x >= self.width as i64 || y >= self.height {
            return;
        }
        let offset = y * self.pitch + x as usize * 2;
        self.bytes[offset].write(color[0]);
        self.bytes[offset + 1].write(color[1]);
        self.wrote = true;
    }

    // Equivalent to the legacy check of the destination pointer modulo four.
    // Include the row pitch and base address; even a 2-byte aligned sub-surface
    // need not start at an address divisible by four.
    fn aligned4(&self, x: i64, y: usize) -> bool {
        ((self.bytes.as_ptr() as usize & 3) + (y * self.pitch & 3)
            + x.rem_euclid(2) as usize * 2) & 3 == 0
    }

    fn visible_indices(&self, first: i64, len: i64, mirror: bool) -> (i64, i64) {
        let w = self.width as i64;
        if mirror {
            ((first - w + 1).max(0), (first + 1).min(len))
        } else {
            ((-first).max(0), (w - first).min(len))
        }
    }
}

fn color(palette: &[u8], index: u8, params: &NckDrawParams) -> [u8; 2] {
    let i = usize::from(index) * 3;
    let r = (u32::from(palette[i]) >> params.down[0]) << params.up[0];
    let g = (u32::from(palette[i + 1]) >> params.down[1]) << params.up[1];
    let b = (u32::from(palette[i + 2]) >> params.down[2]) << params.up[2];
    (r.wrapping_add(g).wrapping_add(b) as u16).to_le_bytes()
}

fn draw_run(
    target: &mut Target<'_>,
    y: usize,
    x: u16,
    run: Run<'_>,
    palette: &[u8],
    p: &NckDrawParams,
) {
    let mirror = p.flags & MIRROR != 0;
    let count = run.len() as i64;
    let start = i64::from(p.clip_start);
    let end = i64::from(p.clip_end);
    let x = i64::from(x);
    let skip = (start - x).max(0);
    let advance = (x - start).max(0);
    // Keep the original NCK clipping convention: if the run starts before the
    // clip, it advances its input but not its starting destination pointer.
    let clipped_count = count.min(end - x.max(start) + skip);
    let len = clipped_count - skip;
    if len <= 0 {
        return;
    }
    let anchor = i64::from(p.anchor_x);
    let first = if mirror { anchor - advance - 1 } else { anchor + advance };
    let direction = if mirror { -1 } else { 1 };
    let (lo, hi) = target.visible_indices(first, len, mirror);
    match run {
        Run::Pixels(pixels) => {
            if p.flags & INVISIBLE == 0 {
                for i in lo..hi {
                    let c = color(palette, pixels[(skip + i) as usize], p);
                    target.put(first + direction * i, y, c);
                }
            }
            if p.flags & OUTLINE != 0 {
                let outline = (p.outline_color as u16).to_le_bytes();
                if clipped_count == count {
                    target.put(first, y, outline);
                }
                if mirror {
                    // Historic mirror outline paints one pixel past the run
                    // if its leading input wasn't clipped. Preserve inside
                    // the physical surface, never write beyond the buffer.
                    if skip == 0 {
                        target.put(first - clipped_count, y, outline);
                    }
                } else {
                    target.put(first + len - 1, y, outline);
                }
            }
        }
        Run::Shadow(_) => {
            // Mirror shadows were intentionally skipped; overlap and no-draw
            // also suppress normal shadows. A one-pixel run is always painted.
            if mirror || p.flags & (OVERLAP | INVISIBLE) != 0 {
                return;
            }
            let phase = if len > 1 && (target.aligned4(first, y) != (y % 2 == 0)) { 1 } else { 0 };
            // Intersect physical bounds *after* computing the historical phase.
            let i = lo + ((phase - lo).rem_euclid(2));
            for i in (i..hi).step_by(2) {
                target.put(first + i, y, [0, 0]);
            }
        }
    }
}

fn draw(
    mut data: &[u8],
    palette: &[u8],
    target: &mut Target<'_>,
    p: &NckDrawParams,
) -> Option<bool> {
    if palette.len() != PALETTE_SIZE || p.sprite_height == 0 || p.clip_start < 0
        || p.flags & !(MIRROR | OUTLINE | INVISIBLE | OVERLAP) != 0
        || p.down.iter().chain(p.up.iter()).any(|&v| v >= 32)
        || target.width > i32::MAX as usize || target.height > i32::MAX as usize
        || target.bytes.len() < image_len(target.width, target.height, target.pitch, 2)?
    {
        return None;
    }
    if p.clip_end <= p.clip_start || p.clip_bottom <= p.clip_top {
        return Some(false);
    }
    let mut row = 0i64;
    loop {
        let y = i64::from(p.anchor_y) + row;
        // The legacy loop stops at the bottom clip without reading more runs.
        if row >= i64::from(p.sprite_height) || y >= i64::from(p.clip_bottom)
            || y >= target.height as i64
        {
            return Some(target.wrote);
        }
        let (x, run, next, tail) = read_chunk(data)?;
        if y >= 0 && y >= i64::from(p.clip_top) {
            draw_run(target, y as usize, x, run, palette, p);
        }
        data = tail;
        match next {
            0 => return Some(target.wrote),
            1 => {}
            2 => row += 1,
            _ => return None,
        }
    }
}

/// Draw packed NCK directly into a little-endian 16-bit pixel buffer.
/// Returns 2 if pixels were written, 1 for a successful no-op, 0 for invalid
/// parameters or a malformed stream (which may have drawn preceding runs).
///
/// # Safety
/// The input, palette, params, and destination memory must be valid for their
/// stated sizes; the destination may be uninitialized, must not overlap any
/// input, and is only written in the visible rectangle. No pointers retained.
#[no_mangle]
pub unsafe extern "C" fn t5c_nck_draw_rgb16(
    data: *const u8, data_len: usize,
    palette: *const u8, palette_len: usize,
    dest: *mut u8, dest_len: usize,
    width: usize, height: usize, pitch: usize,
    params: *const NckDrawParams,
) -> i32 {
    if data.is_null() || palette.is_null() || dest.is_null() || params.is_null()
        || data_len > isize::MAX as usize || dest_len > isize::MAX as usize
        || palette_len != PALETTE_SIZE
    {
        return 0;
    }
    let data = unsafe { slice::from_raw_parts(data, data_len) };
    let palette = unsafe { slice::from_raw_parts(palette, palette_len) };
    let bytes = unsafe { slice::from_raw_parts_mut(dest.cast::<MaybeUninit<u8>>(), dest_len) };
    let params = unsafe { &*params };
    let mut target = Target { bytes, width, height, pitch, wrote: false };
    match draw(data, palette, &mut target, params) {
        Some(true) => 2,
        Some(false) => 1,
        None => 0,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn params() -> NckDrawParams {
        NckDrawParams { anchor_x: 1, anchor_y: 0, clip_start: 0, clip_end: 7,
            clip_top: 0, clip_bottom: 2, sprite_height: 2, flags: 0,
            outline_color: 0x1234, down: [3, 2, 3], up: [11, 5, 0] }
    }

    fn palette() -> [u8; PALETTE_SIZE] {
        let mut p = [0; PALETTE_SIZE];
        for (i, c) in p.chunks_exact_mut(3).enumerate() {
            c.copy_from_slice(&[i as u8, (255 - i) as u8, (i * 13) as u8]);
        }
        p
    }

    fn abi(data: &[u8], palette: &[u8], dest: &mut [u8],
        w: usize, h: usize, pitch: usize, p: &NckDrawParams) -> i32 {
        unsafe { t5c_nck_draw_rgb16(data.as_ptr(), data.len(), palette.as_ptr(),
            palette.len(), dest.as_mut_ptr(), dest.len(), w, h, pitch, p) }
    }

    // Standalone reference matching the original inner loops: same advance,
    // adjusted skip, old clipping expression and outline pointer convention.
    // Clamp actual writes to physical bounds as the new adapter does.
    fn reference(data: &[u8], palette: &[u8], dest: &mut [u8], base: usize,
        w: usize, h: usize, pitch: usize, p: &NckDrawParams) {
        let mut i = 0;
        let mut y = i64::from(p.anchor_y);
        let mut rows = 0;
        let mirror = p.flags & MIRROR != 0;
        let mut put = |x: i64, y: i64, color: u16| {
            if x >= 0 && x < w as i64 && y >= 0 && y < h as i64 {
                let offset = y as usize * pitch + x as usize * 2;
                dest[offset..offset+2].copy_from_slice(&color.to_le_bytes());
            }
        };
        while rows < p.sprite_height && y < i64::from(p.clip_bottom) && y < h as i64 {
            let adv = i64::from(u16::from_le_bytes([data[i], data[i+1]]));
            let original = i64::from(data[i+2])*4 + i64::from(data[i+3]);
            let shadow = data[i+4] == 1;
            i += 5;
            let mut adv = adv;
            let mut skip = i64::from(p.clip_start);
            if skip != 0 {
                if adv > skip { adv -= skip; skip = 0; }
                else { skip -= adv; adv = 0; }
            }
            if y >= 0 && y >= i64::from(p.clip_top)
                && adv < i64::from(p.clip_end) - i64::from(p.clip_start) {
                let n = original.min(i64::from(p.clip_end)
                    - (i64::from(p.clip_start) - skip) - adv);
                let mut x = if mirror { i64::from(p.anchor_x) - adv - 1 }
                    else { i64::from(p.anchor_x) + adv };
                if n > skip {
                    if shadow {
                        if !mirror && p.flags & (OVERLAP | INVISIBLE) == 0 {
                            let mut count = n - skip;
                            let ptr_mod = (base as i64 + y * pitch as i64 + x * 2).rem_euclid(4);
                            if count > 1 && ((y % 2 == 0 && ptr_mod != 0) || (y % 2 != 0 && ptr_mod == 0)) {
                                x += 1;
                                count -= 1;
                            }
                            while count > 0 { put(x,y,0); x += 2; count -= 2; }
                        }
                    } else {
                        let step = if mirror { -1 } else { 1 };
                        if p.flags & INVISIBLE == 0 {
                            for j in 0..n-skip {
                                let pi = usize::from(data[i + (skip+j) as usize])*3;
                                let mut c = 0u32;
                                for k in 0..3 {
                                    c = c.wrapping_add((u32::from(palette[pi+k]) >> p.down[k]) << p.up[k]);
                                }
                                put(x+j*step, y, c as u16);
                            }
                        }
                        if p.flags & OUTLINE != 0 {
                            if n == original { put(x,y,p.outline_color as u16); }
                            if mirror {
                                if skip == 0 { put(x-n,y,p.outline_color as u16); }
                            } else { put(x+n-skip-1,y,p.outline_color as u16); }
                        }
                    }
                }
            }
            if !shadow { i += original as usize; }
            let next = data[i];
            i += 1;
            if next == 0 { break; }
            if next == 2 { y += 1; rows += 1; }
        }
    }

    #[test]
    fn compares_normal_mirror_clipped_and_effects_to_legacy() {
        let data = [
            0,0,0,2,0,10,20,1,
            2,0,0,3,1,1,
            5,0,0,1,1,1,
            6,0,0,2,0,40,50,2,
            1,0,1,2,0,60,70,80,90,100,110,1,
            7,0,0,1,1,0,
        ];
        let pal = palette();
        // Compare for both byte alignments/pitches, clipped source runs,
        // shadow parity, invisible outlines, left/right overflow and RGB555.
        for pitch in [20, 22] {
            for offset in 0..=2 {
                for x in -2..=10 {
                    for y in -1..=1 {
                        for start in 0..=3 {
                            for end in [4, 7, 9] {
                                for flags in 0..16 {
                                    let mut p = params();
                                    p.anchor_x=x; p.anchor_y=y; p.clip_start=start; p.clip_end=end;
                                    p.flags=flags;
                                    if flags % 3 == 0 { p.down=[3,3,3]; p.up=[10,5,0]; }
                                    let mut actual = vec![0x5a; pitch * 3 + 4];
                                    let mut expected = actual.clone();
                                    let base = actual[offset..].as_ptr() as usize & 3;
                                    reference(&data,&pal,&mut expected[offset..],base,9,3,pitch,&p);
                                    assert_ne!(abi(&data,&pal,&mut actual[offset..],9,3,pitch,&p),0);
                                    assert_eq!(actual,expected,"x={x} y={y} start={start} end={end} flags={flags}");
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    #[test]
    fn single_shadow_mirror_and_padding() {
        let data = [1,0,0,1,1,0];
        let pal=palette();
        let mut p=params();
        let mut dst=[0x5a;20];
        assert_eq!(abi(&data,&pal,&mut dst,4,2,10,&p),2);
        assert_eq!(dst[4..6],[0,0]);
        assert_eq!(dst[8..10],[0x5a;2]);
        p.flags=MIRROR;
        assert_eq!(abi(&data,&pal,&mut dst,4,2,10,&p),1);
    }

    #[test]
    fn invalid_source_and_geometry_are_bounded() {
        let pal=palette();
        let p=params();
        let data=[0,0,0,2,0,10,20,0];
        let mut dst=[0x5a;20];
        for len in 0..data.len() {
            assert_eq!(abi(&data[..len],&pal,&mut dst,4,2,10,&p),0);
            assert_eq!(dst,[0x5a;20]);
        }
        assert_eq!(abi(&data,&pal,&mut dst,4,2,7,&p),0);
        assert_eq!(abi(&data,&pal,&mut dst[..12],4,2,10,&p),0);
        assert_eq!(dst,[0x5a;20]);
    }
}
