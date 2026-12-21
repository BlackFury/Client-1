//! Legacy index parsing: byte-exact formats, no native struct casts on disk.
//! Rust retains validated entries and name lookup; native consumers borrow metadata.
use crate::archive;
use std::ffi::c_void;
use std::collections::HashMap;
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

// The fold table comes from the same C runtime as the legacy stricmp calls.
// It avoids interpreting resource IDs as UTF-8 or changing their byte encoding.
struct Lookup {
    fold: [u8; 256],
    names: HashMap<Vec<u8>, usize>,
}

impl Lookup {
    fn build<'a>(fold: [u8; 256], names: impl Iterator<Item = &'a [u8]>,
        count: usize, last_wins: bool) -> Option<Self> {
        let mut lookup = Self { fold, names: HashMap::new() };
        lookup.names.try_reserve(count).ok()?;
        for (i, name) in names.enumerate() {
            let name = terminated(name);
            let mut key = Vec::new();
            key.try_reserve_exact(name.len()).ok()?;
            key.extend(name.iter().map(|&b| lookup.fold[b as usize]));
            if last_wins {
                lookup.names.insert(key, i);
            } else {
                lookup.names.entry(key).or_insert(i);
            }
        }
        Some(lookup)
    }

    fn find(&self, name: &[u8]) -> Option<usize> {
        if name.len() > 255 { return None; }
        let mut key = [0; 255];
        for (k, &b) in key.iter_mut().zip(name) {
            *k = self.fold[b as usize];
        }
        self.names.get(&key[..name.len()]).copied()
    }
}

fn terminated(name: &[u8]) -> &[u8] {
    &name[..name.iter().position(|&b| b == 0).unwrap_or(name.len())]
}

// Historical GetPal scans backwards and accepts strictly longer matching
// prefixes. For palette 1 use the whole ID, otherwise strip 1 or 2 digits.
fn palette_lookup(entries: &[PaletteEntry], fold: &[u8; 256], id: &[u8], number: i32) -> Option<usize> {
    let mut best = None;
    let mut best_len = 0;
    for (i, entry) in entries.iter().enumerate().rev() {
        let name = terminated(&entry.name);
        let prefix = match number {
            1 => name,
            n if n < 10 => {
                if name.is_empty() || n.checked_add(48) != Some(name[name.len()-1] as i8 as i32) {
                    continue;
                }
                &name[..name.len()-1]
            }
            n if (10..=99).contains(&n) && name.len() >= 2 => {
                let (prefix, suffix) = name.split_at(name.len()-2);
                if !suffix[0].is_ascii_digit() || !suffix[1].is_ascii_digit() ||
                    (suffix[0]-b'0') as i32 * 10 + (suffix[1]-b'0') as i32 != n {
                    continue;
                }
                prefix
            }
            _ => continue,
        };
        if prefix.len() > best_len && prefix.len() <= id.len() &&
            prefix.iter().zip(id).all(|(&a, &b)| fold[a as usize] == fold[b as usize]) {
            best = Some(i);
            best_len = prefix.len();
        }
    }
    best
}

enum ResourceIndex {
    Sprites { entries: Vec<SpriteEntry>, skipped: usize, lookup: Option<Lookup> },
    Palettes { entries: Vec<PaletteEntry>, skipped: usize, fold: Option<[u8; 256]> },
    Sounds { entries: Vec<SoundEntry>, end: u64, lookup: Option<Lookup> },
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
    Some(ResourceIndex::Sprites { entries, skipped, lookup: None })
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
    Some(ResourceIndex::Palettes { entries, skipped, fold: None })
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
    Some(ResourceIndex::Sounds { entries, end: pos, lookup: None })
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

/// Prepare once before publishing the resource handle to the legacy caches.
#[no_mangle]
pub unsafe extern "C" fn t5c_index_prepare_lookup(handle: *mut c_void, fold: *const u8) -> i32 {
    if handle.is_null() || fold.is_null() { return 0; }
    let table = unsafe { *fold.cast::<[u8; 256]>() };
    match unsafe { &mut *handle.cast::<ResourceIndex>() } {
        ResourceIndex::Sprites { entries, lookup, .. } => {
            *lookup = Lookup::build(table, entries.iter().map(|e| e.name.as_slice()), entries.len(), true);
            lookup.is_some() as i32
        }
        ResourceIndex::Sounds { entries, lookup, .. } => {
            *lookup = Lookup::build(table, entries.iter().map(|e| e.name.as_slice()), entries.len(), false);
            lookup.is_some() as i32
        }
        ResourceIndex::Palettes { fold, .. } => { *fold = Some(table); 1 }
    }
}

#[no_mangle]
pub unsafe extern "C" fn t5c_index_find(handle: *const c_void, id: *const u8, len: usize) -> usize {
    if handle.is_null() || id.is_null() || len > 255 { return usize::MAX; }
    let id = unsafe { slice::from_raw_parts(id, len) };
    match unsafe { &*handle.cast::<ResourceIndex>() } {
        ResourceIndex::Sprites { lookup: Some(lookup), .. } |
        ResourceIndex::Sounds { lookup: Some(lookup), .. } =>
            lookup.find(id).unwrap_or(usize::MAX),
        _ => usize::MAX,
    }
}

#[no_mangle]
pub unsafe extern "C" fn t5c_index_palette_find(handle: *const c_void, id: *const u8, len: usize, number: i32) -> usize {
    if handle.is_null() || id.is_null() || len > isize::MAX as usize { return usize::MAX; }
    let id = unsafe { slice::from_raw_parts(id, len) };
    match unsafe { &*handle.cast::<ResourceIndex>() } {
        ResourceIndex::Palettes { entries, fold: Some(fold), .. } =>
            palette_lookup(entries, fold, id, number).unwrap_or(usize::MAX),
        _ => usize::MAX,
    }
}

#[no_mangle]
pub unsafe extern "C" fn t5c_index_unique(handle: *const c_void) -> usize {
    if handle.is_null() { return 0; }
    match unsafe { &*handle.cast::<ResourceIndex>() } {
        ResourceIndex::Sprites { lookup: Some(lookup), .. } |
        ResourceIndex::Sounds { lookup: Some(lookup), .. } => lookup.names.len(),
        _ => 0,
    }
}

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
        let ResourceIndex::Sprites { entries, skipped, .. } = parse_sprites(&bytes).unwrap() else { panic!() };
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
        let ResourceIndex::Palettes { entries, skipped, .. } = parse_palettes(&encoded).unwrap() else { panic!() };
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
        let ResourceIndex::Sounds { entries, end, .. } = vsb(&data).unwrap() else { panic!() };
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
    fn ascii_fold() -> [u8; 256] {
        std::array::from_fn(|i| (i as u8).to_ascii_lowercase())
    }

    #[test]
    fn lookup_duplicate_precedence_and_byte_keys() {
        let names: [&[u8]; 4] = [b"First\0", b"first\0", b"F\xE9\0", b"F\xC9\0"];
        let first = Lookup::build(ascii_fold(), names.into_iter(), names.len(), false).unwrap();
        let last = Lookup::build(ascii_fold(), names.into_iter(), names.len(), true).unwrap();
        assert_eq!(first.find(b"FIRST"), Some(0));
        assert_eq!(last.find(b"FIRST"), Some(1));
        assert_eq!(last.names.len(), 3);
        assert_eq!(last.find(b"f\xE9"), Some(2));
        assert_eq!(last.find(b"f\xC9"), Some(3));
        assert_eq!(last.find(b"missing"), None);
        // Caller-defined CRT folding (instead of assuming ASCII or UTF-8).
        let mut fold = ascii_fold();
        fold[0xC9] = 0xE9;
        let custom = Lookup::build(fold, names.into_iter(), names.len(), true).unwrap();
        assert_eq!(custom.find(b"f\xE9"), Some(3));
    }

    #[test]
    fn palette_longest_prefix_reverse_ties_and_number_suffix() {
        let names: [&[u8]; 8] = [b"A", b"Arm", b"arm", b"Arm2", b"Arm12", b"A2", b"12", b"Other"];
        let entries: Vec<_> = names.into_iter().map(|n| {
            let mut name = [0;64];
            name[..n.len()].copy_from_slice(n);
            PaletteEntry { name, colors: [0;768] }
        }).collect();
        let fold = ascii_fold();
        assert_eq!(palette_lookup(&entries, &fold, b"ARMour", 1), Some(2));
        assert_eq!(palette_lookup(&entries, &fold, b"ARMour", 2), Some(3));
        assert_eq!(palette_lookup(&entries, &fold, b"ARMour", 12), Some(4));
        assert_eq!(palette_lookup(&entries, &fold, b"X", 12), None);
        assert_eq!(palette_lookup(&entries, &fold, b"AR", 1), Some(0));
        assert_eq!(palette_lookup(&entries, &fold, b"Other", 100), None);
    }

}
