//! Read-only legacy resource archives. No format changes or whole-file copies.
use std::ffi::c_void;
use std::fs::File;
use std::io::{self, BufReader, Read, Seek, SeekFrom};
use std::path::Path;
use std::ptr;
use std::slice;
use std::sync::Mutex;

const PAGE: usize = 4096;
const PAGES: usize = 4096;
const DDA_PREFIX: u64 = 4;
const KEYS: [u8; PAGES] = keys();

const fn keys() -> [u8; PAGES] {
    let mut keys = [0; PAGES];
    let mut seed = 666666u32;
    let mut i = 0;
    while i < PAGES {
        seed = seed.wrapping_mul(7563921).wrapping_add(1);
        keys[i] = (seed % 255) as u8;
        i += 1;
    }
    keys
}

fn xor_at(mut data: &mut [u8], mut offset: u64) {
    while !data.is_empty() {
        let start = (offset % PAGE as u64) as usize;
        let key = KEYS[((offset / PAGE as u64) % PAGES as u64) as usize];
        let count = data.len().min(PAGE - start);
        let (part, rest) = data.split_at_mut(count);
        for byte in part {
            *byte ^= key;
        }
        data = rest;
        offset += count as u64;
    }
}

pub(crate) struct Archive {
    reader: BufReader<File>,
    physical_size: u64,
    prefix: u64,
    encrypted: bool,
    position: Option<u64>,
}

impl Archive {
    fn open(path: &Path, encrypted: bool) -> io::Result<Self> {
        let file = File::open(path)?;
        let metadata = file.metadata()?;
        let physical_size = metadata.len();
        let prefix = if encrypted { 0 } else { DDA_PREFIX };
        if !metadata.is_file() || physical_size < prefix {
            return Err(io::Error::new(io::ErrorKind::InvalidData, "invalid archive"));
        }
        Ok(Self {
            reader: BufReader::with_capacity(64 * 1024, file),
            physical_size,
            prefix,
            encrypted,
            position: Some(0),
        })
    }

    pub(crate) fn logical_size(&self) -> u64 { self.physical_size - self.prefix }

    pub(crate) fn is_encrypted(&self) -> bool { self.encrypted }

    fn physical_offset(&self, offset: u64, len: usize) -> Option<u64> {
        let start = offset.checked_add(self.prefix)?;
        let end = start.checked_add(len as u64)?;
        (end <= self.physical_size).then_some(start)
    }

    pub(crate) fn read_at(&mut self, offset: u64, data: &mut [u8]) -> io::Result<()> {
        let start = self.physical_offset(offset, data.len()).ok_or_else(|| {
            io::Error::new(io::ErrorKind::UnexpectedEof, "archive range")
        })?;
        if data.is_empty() {
            return Ok(());
        }
        let previous = self.position.take();
        // Keep BufReader's read-ahead for sequential index reads; seek only
        // when the next logical offset is not the previous end.
        if previous != Some(start) {
            self.reader.seek(SeekFrom::Start(start))?;
        }
        self.reader.read_exact(data)?;
        self.position = Some(start + data.len() as u64);
        if self.encrypted {
            xor_at(data, start);
        }
        Ok(())
    }
}

pub(crate) type Handle = Mutex<Archive>;

// Windows path conversion is handled by the C++ caller (legacy ACP -> UTF-16).
// UTF-16 is passed explicitly so wchar_t width and locale are not ABI concerns.
#[no_mangle]
pub unsafe extern "C" fn t5c_archive_open(
    path: *const u16,
    path_len: usize,
    encrypted: i32,
    physical_size: *mut u64,
) -> *mut c_void {
    if physical_size.is_null() || path.is_null() || path_len == 0
        || path_len > 32767 || !matches!(encrypted, 0 | 1)
    {
        return ptr::null_mut();
    }
    unsafe { physical_size.write_unaligned(0) };
    let units = unsafe { slice::from_raw_parts(path, path_len) };
    if units.contains(&0) {
        return ptr::null_mut();
    }
    #[cfg(windows)]
    let path_buf = {
        use std::os::windows::ffi::OsStringExt;
        std::path::PathBuf::from(std::ffi::OsString::from_wide(units))
    };
    #[cfg(not(windows))]
    let path_buf = match String::from_utf16(units) {
        Ok(s) => std::path::PathBuf::from(s),
        Err(_) => return ptr::null_mut(),
    };
    match Archive::open(&path_buf, encrypted == 1) {
        Ok(a) => {
            unsafe { physical_size.write_unaligned(a.physical_size) };
            Box::into_raw(Box::new(Mutex::new(a))).cast()
        }
        Err(_) => ptr::null_mut(),
    }
}

#[no_mangle]
pub unsafe extern "C" fn t5c_archive_read(
    handle: *mut c_void,
    offset: u64,
    output: *mut u8,
    len: usize,
) -> i32 {
    if handle.is_null() || len > isize::MAX as usize || (len != 0 && output.is_null()) {
        return 0;
    }
    let archive = unsafe { &*handle.cast::<Handle>() };
    let Ok(mut a) = archive.lock() else { return 0 };
    if a.physical_offset(offset, len).is_none() {
        return 0;
    }
    if len == 0 {
        return 1;
    }
    // C++ may supply a freshly allocated/uninitialized buffer. Initialize it
    // before constructing a Rust slice; never expose stale bytes on short read.
    unsafe { ptr::write_bytes(output, 0, len) };
    let data = unsafe { slice::from_raw_parts_mut(output, len) };
    if a.read_at(offset, data).is_err() {
        data.fill(0);
        return 0;
    }
    1
}

#[no_mangle]
pub unsafe extern "C" fn t5c_archive_close(handle: *mut c_void) {
    if !handle.is_null() {
        // Caller owns the handle and must stop all readers before closing it.
        unsafe { drop(Box::from_raw(handle.cast::<Handle>())) };
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;
    use std::sync::atomic::{AtomicU32, Ordering};

    struct Fixture(std::path::PathBuf);
    impl Fixture {
        fn new(data: &[u8]) -> Self {
            static NEXT: AtomicU32 = AtomicU32::new(0);
            let name = format!("t5c-archive-{}-{}.bin", std::process::id(),
                NEXT.fetch_add(1, Ordering::Relaxed));
            let path = std::env::temp_dir().join(name);
            fs::write(&path, data).unwrap();
            Self(path)
        }
    }
    impl Drop for Fixture {
        fn drop(&mut self) { let _ = fs::remove_file(&self.0); }
    }

    #[test]
    fn plain_header_random_and_sequential_reads() {
        let bytes = b"HEADabcdefghijklmnopqrstuvwxyz";
        let f = Fixture::new(bytes);
        let mut a = Archive::open(&f.0, false).unwrap();
        let mut out = [0; 5];
        a.read_at(0, &mut out).unwrap();
        assert_eq!(&out, b"abcde");
        a.read_at(5, &mut out).unwrap();
        assert_eq!(&out, b"fghij");
        a.read_at(21, &mut out).unwrap();
        assert_eq!(&out, b"vwxyz");
        a.read_at(1, &mut out).unwrap();
        assert_eq!(&out, b"bcdef");
        assert!(a.read_at(22, &mut out).is_err());
        assert!(a.read_at(u64::MAX, &mut out).is_err());
        assert!(a.read_at(26, &mut []).is_ok());
        assert_eq!(fs::read(&f.0).unwrap(), bytes);
    }

    #[test]
    fn xor_boundary_and_period() {
        // Independent legacy seed reference, sampled at page starts (the
        // Win32 C++ integration test also uses the actual RandomTable).
        let mut seed = 666666u32;
        let mut enc: Vec<u8> = Vec::new();
        let period = PAGE * PAGES;
        let plain: Vec<u8> = (0..period + 128).map(|i| (i % 251) as u8).collect();
        for (page, part) in plain.chunks(PAGE).enumerate() {
            if page % PAGES == 0 { seed = 666666; }
            seed = seed.wrapping_mul(7563921).wrapping_add(1);
            let key = (seed % 255) as u8;
            enc.extend(part.iter().map(|b| *b ^ key));
        }
        let f = Fixture::new(&enc);
        let mut a = Archive::open(&f.0, true).unwrap();
        for start in [0, PAGE - 5, PAGE + 3, period - 19, period, 99] {
            let mut out = [0; 42];
            a.read_at(start as u64, &mut out).unwrap();
            assert_eq!(out.as_slice(), &plain[start..start + out.len()]);
        }
        assert_eq!(fs::read(&f.0).unwrap(), enc);
    }

    #[test]
    fn missing_truncated_and_invalid_ranges() {
        let f = Fixture::new(b"abc");
        assert!(Archive::open(&f.0, false).is_err());
        let mut a = Archive::open(&f.0, true).unwrap();
        let mut out = [0; 4];
        assert!(a.read_at(0, &mut out).is_err());
        assert!(a.read_at(u64::MAX, &mut []).is_err());
        drop(a);
        fs::remove_file(&f.0).unwrap();
        assert!(Archive::open(&f.0, true).is_err());
    }
}
