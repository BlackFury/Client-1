//! DDA sprite metadata and compressed payloads, independent of the renderer.
//! The caller owns all C++ objects and output storage.
use crate::{archive::Handle, zlib::inflate};
use std::{ffi::c_void, mem::{align_of, size_of}, ptr, slice};

const HEADER_LEN: usize = 28;
const DD: u16 = 1;
const NCK: u16 = 2;
const NULL: u16 = 3;
const ZIP: u16 = 9;
const MAX_SPAN: usize = isize::MAX as usize;

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct SpriteHeader {
    pub kind: u16,
    pub flags: u16,
    pub width: u16,
    pub height: u16,
    pub x1: i16,
    pub y1: i16,
    pub x2: i16,
    pub y2: i16,
    pub transparency: u16,
    pub transparent_index: u16,
    pub unpacked: u32,
    pub packed: u32,
}

fn decode_header(data: &[u8]) -> Option<SpriteHeader> {
    let h = data.get(..HEADER_LEN)?;
    let word = |i| u16::from_le_bytes([h[i], h[i+1]]);
    let dword = |i| u32::from_le_bytes([h[i], h[i+1], h[i+2], h[i+3]]);
    let kind = word(0) ^ 0xaaaa;
    if !matches!(kind, DD | NCK | NULL | ZIP) { return None; }
    Some(SpriteHeader {
        kind, flags: word(2) ^ 0x1458, width: word(4) ^ 0x1234,
        height: word(6) ^ 0x6242,
        x1: (word(8) ^ 0x2355) as i16, y1: (word(10) ^ 0xf6c3) as i16,
        x2: (word(12) ^ 0xaaf3) as i16, y2: (word(14) ^ 0xaaaa) as i16,
        transparency: word(16) ^ 0x4321, transparent_index: word(18) ^ 0x1234,
        unpacked: dword(20) ^ 0xddccbbaa, packed: dword(24) ^ 0xaabbccdd,
    })
}

fn plan(h: &SpriteHeader) -> Option<(usize, usize, bool)> {
    let (packed, capacity) = (h.packed as usize, h.unpacked as usize);
    let compressed = h.width > 180 || h.height > 180;
    if !matches!(h.kind, DD | NCK | ZIP) || packed == 0 || capacity == 0
        || packed > MAX_SPAN || capacity > MAX_SPAN || (!compressed && packed > capacity) {
        return None;
    }
    Some((packed, capacity, compressed))
}

fn zip_capacity(bytes: &[u8]) -> Option<usize> {
    if bytes.len() <= 4 { return None; }
    let size = u32::from_le_bytes(bytes[..4].try_into().ok()?) as usize;
    (size > 0 && size <= MAX_SPAN).then_some(size)
}

fn aligned_pixels(width: u16, height: u16) -> Option<usize> {
    let stride = (usize::from(width) + 3) & !3;
    if width == 0 || height == 0 || stride > 65535 { return None; }
    stride.checked_mul(usize::from(height)).filter(|&n| n <= MAX_SPAN)
}

fn decode_zip(bytes: &[u8], output: &mut [u8], width: u16, height: u16) -> Option<usize> {
    let capacity = zip_capacity(bytes)?;
    if output.len() != capacity || aligned_pixels(width, height)? > capacity { return None; }
    let written = inflate(&bytes[4..], output).ok()?;
    (written >= aligned_pixels(width, height)?).then_some(written)
}

fn range(p: usize, n: usize) -> Option<(usize, usize)> {
    if p == 0 || n > MAX_SPAN { return None; }
    Some((p, p.checked_add(n)?))
}
fn disjoint(a: (usize,usize), b: (usize,usize)) -> bool { a.1 <= b.0 || b.1 <= a.0 }

/// Parse the little-endian wire bytes without depending on C++ struct packing.
#[no_mangle]
pub unsafe extern "C" fn t5c_sprite_decode_header(data: *const u8, len: usize, out: *mut SpriteHeader) -> i32 {
    let (Some(a), Some(b)) = (range(data as usize, len), range(out as usize, size_of::<SpriteHeader>())) else { return 0 };
    if len != HEADER_LEN || out as usize % align_of::<SpriteHeader>() != 0 || !disjoint(a,b) { return 0; }
    let Some(header) = decode_header(unsafe { slice::from_raw_parts(data, len) }) else { return 0 };
    unsafe { out.write(header) };
    1
}

/// Read the outer data directly from the existing DDA archive handle, with
/// the historical 180-pixel raw/zlib rule. Output is bounded by the header and
/// actual archive span. No extra allocated input buffer on the raw path.
#[no_mangle]
pub unsafe extern "C" fn t5c_sprite_read_payload(
    handle: *mut c_void, offset: u64, header: *const SpriteHeader,
    output: *mut u8, capacity: usize, written: *mut usize,
) -> i32 {
    let (Some(h), Some(o), Some(w)) = (range(header as usize, size_of::<SpriteHeader>()),
        range(output as usize, capacity), range(written as usize, size_of::<usize>())) else { return 0 };
    if handle.is_null() || header as usize % align_of::<SpriteHeader>() != 0
        || written as usize % align_of::<usize>() != 0
        || !disjoint(h,o) || !disjoint(h,w) || !disjoint(o,w) { return 0; }
    unsafe { written.write(0) };
    let Some((packed, expected, compressed)) = plan(unsafe { &*header }) else { return 0 };
    if capacity != expected { return 0; }
    let archive = unsafe { &*handle.cast::<Handle>() };
    let Ok(mut a) = archive.lock() else { return 0 };
    if a.is_encrypted() || offset.checked_add(packed as u64).is_none_or(|end| end > a.logical_size()) { return 0; }
    // C++ may hand over uninitialized storage.
    unsafe { ptr::write_bytes(output, 0, capacity) };
    let dst = unsafe { slice::from_raw_parts_mut(output, capacity) };
    let result = if compressed {
        let mut src = Vec::new();
        if src.try_reserve_exact(packed).is_err() { return 0; }
        src.resize(packed, 0);
        if a.read_at(offset, &mut src).is_err() { return 0; }
        inflate(&src, dst).ok()
    } else {
        a.read_at(offset, &mut dst[..packed]).ok().map(|_| packed)
    };
    if let Some(n) = result {
        unsafe { written.write(n) };
        1
    } else {
        dst.fill(0);
        0
    }
}

#[no_mangle]
pub unsafe extern "C" fn t5c_sprite_zip_capacity(data: *const u8, len: usize) -> usize {
    if range(data as usize, len).is_none() { return 0; }
    zip_capacity(unsafe { slice::from_raw_parts(data, len) }).unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn t5c_sprite_unpack_zip(
    data: *const u8, len: usize, output: *mut u8, capacity: usize,
    width: u16, height: u16, written: *mut usize,
) -> i32 {
    let (Some(a), Some(b), Some(c)) = (range(data as usize, len), range(output as usize, capacity),
        range(written as usize, size_of::<usize>())) else { return 0 };
    if written as usize % align_of::<usize>() != 0 || !disjoint(a,b) || !disjoint(a,c) || !disjoint(b,c) { return 0; }
    unsafe { written.write(0); ptr::write_bytes(output, 0, capacity) };
    let dst = unsafe { slice::from_raw_parts_mut(output, capacity) };
    match decode_zip(unsafe { slice::from_raw_parts(data, len) }, dst, width, height) {
        Some(n) => { unsafe { written.write(n) }; 1 }
        None => { dst.fill(0); 0 }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use miniz_oxide::deflate::compress_to_vec_zlib;

    fn header_bytes(h: SpriteHeader) -> Vec<u8> {
        let mut bytes = Vec::new();
        for (v,k) in [(h.kind,0xaaaa),(h.flags,0x1458),(h.width,0x1234),(h.height,0x6242),
            (h.x1 as u16,0x2355),(h.y1 as u16,0xf6c3),(h.x2 as u16,0xaaf3),(h.y2 as u16,0xaaaa),
            (h.transparency,0x4321),(h.transparent_index,0x1234)] {
            bytes.extend_from_slice(&(v^k).to_le_bytes());
        }
        bytes.extend_from_slice(&(h.unpacked^0xddccbbaa).to_le_bytes());
        bytes.extend_from_slice(&(h.packed^0xaabbccdd).to_le_bytes());
        bytes
    }
    #[test]
    fn header_all_types_signed_offsets_and_truncations() {
        assert_eq!(size_of::<SpriteHeader>(), HEADER_LEN);
        for kind in [DD,NCK,NULL,ZIP] {
            let h = SpriteHeader { kind, flags: 0x9988, width: 181, height: 9, x1: -32768,
                y1: -1, x2: 32767, y2: 32, transparency: 6, transparent_index: 255, unpacked: 10000, packed: 123 };
            let b = header_bytes(h);
            assert_eq!(decode_header(&b), Some(h));
            for len in 0..HEADER_LEN { assert_eq!(decode_header(&b[..len]), None); }
        }
        assert_eq!(decode_header(&header_bytes(SpriteHeader {kind: 8, ..Default::default()})),None);
    }
    #[test]
    fn outer_raw_threshold_and_bounds() {
        let mut h = SpriteHeader {kind: DD, width:180, height:180, packed:4, unpacked:8, ..Default::default()};
        assert_eq!(plan(&h), Some((4,8,false)));
        h.width=181; assert_eq!(plan(&h),Some((4,8,true)));
        h.width=180; h.height=181; assert_eq!(plan(&h),Some((4,8,true)));
        h.height=180; h.packed=9; assert_eq!(plan(&h),None);
        h.packed=0; assert_eq!(plan(&h),None);
    }
    #[test]
    fn nested_zip_alignment_padding_and_errors() {
        let pixels = [0,1,2,3,4,5,6,7];
        let mut data = 12u32.to_le_bytes().to_vec();
        data.extend(compress_to_vec_zlib(&pixels,6));
        let mut dst = [0u8;12];
        assert_eq!(decode_zip(&data,&mut dst,3,2),Some(8));
        assert_eq!(&dst[..8],&pixels);
        assert_eq!(decode_zip(&data,&mut dst,5,2),None);
        assert_eq!(decode_zip(&data,&mut dst[..8],3,2),None);
        assert_eq!(decode_zip(&data[..data.len()-2],&mut dst,3,2),None);
        assert_eq!(zip_capacity(&[0,0,0,0,1]),None);
        assert_eq!(zip_capacity(&[8,0,0,0]),None);
    }
    #[test]
    fn ffi_rejects_header_alias_and_bad_length() {
        let mut b = header_bytes(SpriteHeader {kind: DD,..Default::default()});
        let mut h = SpriteHeader::default();
        unsafe {
            assert_eq!(t5c_sprite_decode_header(b.as_ptr(), 27, &mut h),0);
            assert_eq!(t5c_sprite_decode_header(b.as_ptr(),28,b.as_mut_ptr().cast()),0);
            assert_eq!(t5c_sprite_decode_header(b.as_ptr(),28,&mut h),1);
        }
        assert_eq!(h.kind,DD);
    }
}
