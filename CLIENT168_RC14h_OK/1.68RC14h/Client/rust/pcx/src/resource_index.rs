//! Legacy index parsing: byte-exact formats, no native struct casts on disk.
//! C++ retains lookup/caching semantics and takes copies of the validated entries.
use crate::archive;
use std::ffi::c_void;
use std::{ptr, slice};

const DDA_RECORD: usize = 332;
const PALETTE_RECORD: usize = 832;
const DDA_FILES: u32 = 20;
const VSB_MAX_COUNT: usize = 100_000;

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct SpriteEntry {
    name: [u8; 64],
    offset: u32,
    file: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct PaletteEntry {
    name: [u8; 64],
    colors: [u8; 768],
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct SoundEntry {
    name: [u8; 256],
    offset: u32,
    size: u32,
    rate: u16,
    bits: u8,
    reserved: u8,
}

enum ResourceIndex {
    Sprites { entries: Vec<SpriteEntry>, skipped: usize },
    Palettes { entries: Vec<PaletteEntry>, skipped: usize },
    Sounds { entries: Vec<SoundEntry>, end: u64 },
}

fn name_decoded(src: &[u8], key: u8) -> Option<[u8; 64]> {
    let mut result = [0; 64];
    for (i, &byte) in src.iter().enumerate() {
        let c = byte ^ key;
        if c == 0 { return Some(result); }
        result[i] = c;
    }
    None // No terminator within this field: never read into the next field.
}

fn word_xor(bytes: &[u8], key: u8) -> u32 {
    u32::from_le_bytes([bytes[0]^key, bytes[1]^key, bytes[2]^key, bytes[3]^key])
}

fn parse_sprites(data: &[u8]) -> Option<ResourceIndex> {
    if data.is_empty() || data.len() % DDA_RECORD != 0 { return None; }
    let count = data.len() / DDA_RECORD;
    let mut entries = Vec::new();
    entries.try_reserve_exact(count).ok()?;
    for record in data.chunks_exact(DDA_RECORD) {
        let Some(name) = name_decoded(&record[..64], 0x99) else { continue };
        let offset = word_xor(&record[320..324], 0x99);
        let file = word_xor(&record[324..328], 0x99);
        if file >= DDA_FILES { continue; }
        entries.push(SpriteEntry { name, offset, file });
    }
    let skipped = count - entries.len();
    Some(ResourceIndex::Sprites { entries, skipped })
}

fn parse_palettes(data: &[u8]) -> Option<ResourceIndex> {
    if data.is_empty() || data.len() % PALETTE_RECORD != 0 { return None; }
    let count = data.len() / PALETTE_RECORD;
    let mut entries = Vec::new();
    entries.try_reserve_exact(count).ok()?;
    for record in data.chunks_exact(PALETTE_RECORD) {
        let Some(mut name) = name_decoded(&record[..64], 0x66) else { continue };
        let mut len = name.iter().position(|&b| b == 0)?;
        // Exactly the historical palette convention: remove one trailing P.
        if len != 0 && name[len - 1] == b'P' {
            name[len - 1] = 0;
            len -= 1;
        }
        if len == 0 { continue; }
        let mut colors = [0; 768];
        for (c, &b) in colors.iter_mut().zip(&record[64..]) { *c = b ^ 0x66; }
        entries.push(PaletteEntry { name, colors });
    }
    let skipped = count - entries.len();
    Some(ResourceIndex::Palettes { entries, skipped })
}

fn parse_sounds(
    file_size: u64,
    mut read_at: impl FnMut(u64, &mut [u8]) -> bool,
) -> Option<ResourceIndex> {
    let mut header = [0; 4];
    if file_size < 4 || !read_at(0, &mut header) { return None; }
    let count = u32::from_le_bytes(header) as usize;
    if count == 0 || count > VSB_MAX_COUNT || count as u64 > (file_size - 4) / 13 {
        return None;
    }
    let mut entries = Vec::new();
    entries.try_reserve_exact(count).ok()?;
    let mut pos = 4u64;
    let mut len = [0];
    let mut metadata = [0; 11];
    for _ in 0..count {
        if pos >= file_size || !read_at(pos, &mut len) || len[0] == 0 { return None; }
        pos += 1;
        let n = len[0] as usize;
        let end = pos.checked_add(n as u64 + 11)?;
        if end > file_size { return None; }
        let mut name = [0; 256];
        if !read_at(pos, &mut name[..n]) || name[..n].contains(&0) ||
            !read_at(pos + n as u64, &mut metadata) { return None; }
        entries.push(SoundEntry {
            name,
            offset: u32::from_le_bytes(metadata[..4].try_into().ok()?),
            size: u32::from_le_bytes(metadata[4..8].try_into().ok()?),
            rate: u16::from_le_bytes(metadata[8..10].try_into().ok()?),
            bits: metadata[10],
            reserved: 0,
        });
        pos = end;
    }
    // A reference must point beyond the complete variable-length index.
    // Validate all ranges before handing any metadata to the caller.
    if entries.iter().any(|e| (e.offset as u64) < pos ||
        e.offset as u64 + e.size as u64 > file_size) {
        return None;
    }
    Some(ResourceIndex::Sounds { entries, end: pos })
}

fn boxed(index: Option<ResourceIndex>) -> *mut c_void {
    match index {
        Some(i) => Box::into_raw(Box::new(i)).cast(),
        None => ptr::null_mut(),
    }
}

#[no_mangle]
pub unsafe extern "C" fn t5c_index_parse(
    data: *const u8, len: usize, kind: u32,
) -> *mut c_void {
    if data.is_null() || len == 0 || len > isize::MAX as usize { return ptr::null_mut(); }
    let bytes = unsafe { slice::from_raw_parts(data, len) };
    boxed(match kind {
        0 => parse_sprites(bytes),
        1 => parse_palettes(bytes),
        _ => None,
    })
}

#[no_mangle]
pub unsafe extern "C" fn t5c_index_read_vsb(archive_handle: *mut c_void) -> *mut c_void {
    if archive_handle.is_null() { return ptr::null_mut(); }
    let reader = unsafe { &*archive_handle.cast::<archive::Handle>() };
    let Ok(mut a) = reader.lock() else { return ptr::null_mut(); };
    if !a.is_encrypted() { return ptr::null_mut(); }
    let size = a.logical_size();
    boxed(parse_sounds(size, |offset, buf| a.read_at(offset, buf).is_ok()))
}

#[no_mangle]
pub unsafe extern "C" fn t5c_index_count(handle: *const c_void) -> usize {
    if handle.is_null() { return 0; }
    match unsafe { &*handle.cast::<ResourceIndex>() } {
        ResourceIndex::Sprites { entries, .. } => entries.len(),
        ResourceIndex::Palettes { entries, .. } => entries.len(),
        ResourceIndex::Sounds { entries, .. } => entries.len(),
    }
}

#[no_mangle]
pub unsafe extern "C" fn t5c_index_skipped(handle: *const c_void) -> usize {
    if handle.is_null() { return 0; }
    match unsafe { &*handle.cast::<ResourceIndex>() } {
        ResourceIndex::Sprites { skipped, .. } | ResourceIndex::Palettes { skipped, .. } => *skipped,
        ResourceIndex::Sounds { .. } => 0,
    }
}

#[no_mangle]
pub unsafe extern "C" fn t5c_index_vsb_end(handle: *const c_void) -> u64 {
    if handle.is_null() { return 0; }
    match unsafe { &*handle.cast::<ResourceIndex>() } {
        ResourceIndex::Sounds { end, .. } => *end,
        _ => 0,
    }
}

macro_rules! getter {
    ($fn_name:ident, $variant:ident, $entry:ty) => {
        #[no_mangle]
        pub unsafe extern "C" fn $fn_name(
            handle: *const c_void, index: usize, out: *mut $entry,
        ) -> i32 {
            if handle.is_null() || out.is_null() || (out as usize) % std::mem::align_of::<$entry>() != 0 {
                return 0;
            }
            if let ResourceIndex::$variant { entries, .. } = unsafe { &*handle.cast::<ResourceIndex>() } {
                if let Some(entry) = entries.get(index) {
                    unsafe { out.write(*entry) };
                    return 1;
                }
            }
            0
        }
    };
}
getter!(t5c_index_sprite_at, Sprites, SpriteEntry);
getter!(t5c_index_palette_at, Palettes, PaletteEntry);
getter!(t5c_index_sound_at, Sounds, SoundEntry);

#[no_mangle]
pub unsafe extern "C" fn t5c_index_free(handle: *mut c_void) {
    if !handle.is_null() {
        unsafe { drop(Box::from_raw(handle.cast::<ResourceIndex>())) };
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn sprite_record(name: &[u8], offset: u32, file: u32) -> Vec<u8> {
        let mut bytes = vec![0; DDA_RECORD];
        bytes[..name.len()].copy_from_slice(name);
        bytes[320..324].copy_from_slice(&offset.to_le_bytes());
        bytes[324..328].copy_from_slice(&file.to_le_bytes());
        bytes.iter_mut().for_each(|b| *b ^= 0x99);
        bytes
    }
    #[test]
    fn sprites_preserve_order_and_duplicates_skip_bad_records() {
        let bytes = [sprite_record(b"A", 7, 0), sprite_record(b"a", 9, 19),
            sprite_record(&[b'x'; 64], 10, 0), sprite_record(b"B", 12, 20)].concat();
        let ResourceIndex::Sprites { entries, skipped } = parse_sprites(&bytes).unwrap() else { panic!() };
        assert_eq!(skipped, 2);
        assert_eq!(entries.len(), 2);
        assert_eq!(&entries[0].name[..2], b"A\0");
        assert_eq!(entries[1].name[..2], *b"a\0");
        assert_eq!((entries[1].offset, entries[1].file), (9, 19));
        assert!(parse_sprites(&bytes[..bytes.len()-1]).is_none());
    }
    #[test]
    fn palettes_strip_only_uppercase_p_and_keep_exact_rgb() {
        let mut raw = vec![0; PALETTE_RECORD * 3];
        raw[..4].copy_from_slice(b"AB2P");
        raw[PALETTE_RECORD..PALETTE_RECORD+3].copy_from_slice(b"ABp");
        for i in 0..768 { raw[64+i] = (i % 251) as u8; }
        let encoded: Vec<_> = raw.iter().map(|b| *b ^ 0x66).collect();
        let ResourceIndex::Palettes { entries, skipped } = parse_palettes(&encoded).unwrap() else { panic!() };
        assert_eq!(skipped, 1);
        assert_eq!(&entries[0].name[..4], b"AB2\0");
        assert_eq!(&entries[1].name[..4], b"ABp\0");
        assert_eq!(&entries[0].colors[..], &raw[64..832]);
        assert!(parse_palettes(&encoded[..encoded.len()-1]).is_none());
    }
    fn vsb_fixture() -> Vec<u8> {
        let long_name = [b'Q'; 255];
        let names: [&[u8]; 3] = [b"First", b"first", &long_name];
        let index_end = 4 + names.iter().map(|n| n.len() + 12).sum::<usize>();
        let mut data = (names.len() as u32).to_le_bytes().to_vec();
        for (i, name) in names.iter().enumerate() {
            data.push(name.len() as u8);
            data.extend_from_slice(name);
            data.extend_from_slice(&((index_end + i * 4) as u32).to_le_bytes());
            data.extend_from_slice(&4u32.to_le_bytes());
            data.extend_from_slice(&22050u16.to_le_bytes());
            data.push(16);
        }
        data.resize(index_end + 12, 0);
        data
    }
    fn vsb(data: &[u8]) -> Option<ResourceIndex> {
        parse_sounds(data.len() as u64, |pos, out| {
            let start = pos as usize;
            if let Some(bytes) = data.get(start..start + out.len()) {
                out.copy_from_slice(bytes); true
            } else { false }
        })
    }
    #[test]
    fn vsb_variable_records_and_bounds() {
        let mut data = vsb_fixture();
        let ResourceIndex::Sounds { entries, end } = vsb(&data).unwrap() else { panic!() };
        assert_eq!(entries.len(),3);
        assert_eq!(&entries[0].name[..6], b"First\0");
        assert_eq!(&entries[1].name[..6], b"first\0");
        assert_eq!(entries[2].name[254],b'Q');
        assert_eq!(entries[2].name[255],0);
        assert_eq!(entries[0].offset as u64,end);
        assert_eq!((entries[0].size, entries[0].rate, entries[0].bits),(4,22050,16));
        assert!(vsb(&data[..data.len()-1]).is_none());
        data[10..14].copy_from_slice(&4u32.to_le_bytes());
        assert!(vsb(&data).is_none());
        data[..4].copy_from_slice(&u32::MAX.to_le_bytes());
        assert!(vsb(&data).is_none());
    }
}
