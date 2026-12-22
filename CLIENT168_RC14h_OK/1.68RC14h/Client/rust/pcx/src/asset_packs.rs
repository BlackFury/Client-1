//! Shared, data-only override resolver. Existing game IDs and gameplay are
//! unchanged. A pack is explicitly enabled, never discovered/executed.
use std::{fs::File, io::Read, path::Path, slice, sync::OnceLock};

const MAX_PACKS: usize = 32;
const MAX_MANIFEST: usize = 16 * 1024;
const MAX_ID: usize = 48;
const MAX_ASSET: usize = 256;

#[derive(Default)]
struct Resolver { packs: Vec<String> }

fn safe_pack(s: &str) -> bool {
    !s.is_empty() && s.len() <= MAX_ID
        && s.bytes().all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || matches!(b, b'-' | b'_'))
        && s.as_bytes()[0].is_ascii_alphanumeric()
        // Reserved Windows path components.
        && !matches!(s, "con"|"prn"|"aux"|"nul"|"com1"|"com2"|"com3"|"com4"|"com5"|"com6"|"com7"|"com8"|"com9"|"lpt1"|"lpt2"|"lpt3"|"lpt4"|"lpt5"|"lpt6"|"lpt7"|"lpt8"|"lpt9")
}

impl Resolver {
    fn parse(bytes: &[u8]) -> Self {
        let mut result = Self::default();
        if bytes.len() > MAX_MANIFEST { return result; }
        let Ok(text) = std::str::from_utf8(bytes) else { return result };
        for line in text.trim_start_matches('\u{feff}').lines() {
            let id = line.split('#').next().unwrap_or("").trim().to_ascii_lowercase();
            if !safe_pack(&id) || result.packs.contains(&id) { continue; }
            result.packs.push(id);
            if result.packs.len() == MAX_PACKS { break; }
        }
        result
    }

    fn load(path: &Path) -> Self {
        let Ok(file) = File::open(path) else { return Self::default() };
        let mut bytes = Vec::new();
        if file.take((MAX_MANIFEST + 1) as u64).read_to_end(&mut bytes).is_err() {
            return Self::default();
        }
        Self::parse(&bytes)
    }

    fn candidate(&self, kind: u32, name: &str, ordinal: usize) -> Option<String> {
        if name.is_empty() || name.len() > MAX_ASSET { return None; }
        let (subdir, ext) = match kind {
            0 if matches!(name, "startup" | "world") => ("screens", "png"),
            // Match the existing escaped VSB ID convention (s-...). Only
            // ASCII, no drive letters, dots, separators, or device paths.
            1 if name.starts_with("s-") && name.len() > 2
                && name.bytes().all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || matches!(b, b' ' | b'-' | b'_' | b'~'))
                => ("audio", "ogg"),
            _ => return None,
        };
        let root = if let Some(pack) = self.packs.get(ordinal) {
            format!("mods/{pack}")
        } else if ordinal == self.packs.len() {
            "assets".to_owned()
        } else {
            return None;
        };
        Some(format!("{root}/{subdir}/{name}.{ext}"))
    }
}

static RESOLVER: OnceLock<Resolver> = OnceLock::new();

/// Return the next candidate, not necessarily an existing/valid file.
/// The caller tries decoding candidates in order; an invalid override
/// must not prevent falling back to the next provider. Paths are relative
/// ASCII, NUL-terminated, always within the named asset category.
#[no_mangle]
pub unsafe extern "C" fn t5c_asset_candidate(
    kind: u32, name: *const u8, name_len: usize, ordinal: usize,
    output: *mut u8, capacity: usize,
) -> i32 {
    if name.is_null() || output.is_null() || name_len == 0 || name_len > MAX_ASSET
        || capacity == 0 || capacity > isize::MAX as usize
        || !crate::sprite_blend::disjoint(name as usize, name_len, output as usize, capacity) { return 0; }
    unsafe { output.write(0) };
    let Ok(name) = std::str::from_utf8(unsafe { slice::from_raw_parts(name, name_len) }) else { return 0 };
    let resolver = RESOLVER.get_or_init(|| Resolver::load(Path::new("mods/enabled.txt")));
    let Some(path) = resolver.candidate(kind, name, ordinal) else { return 0 };
    if path.len() >= capacity { return 0; }
    unsafe {
        std::ptr::copy_nonoverlapping(path.as_ptr(), output, path.len());
        output.add(path.len()).write(0);
    }
    1
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn priority_explicit_only_and_no_traversal() {
        let r = Resolver::parse(b" # comment\r\n First\r\n../escape\nC:\\bad\nfirst # duplicate\nSecond\nNUL\n");
        assert_eq!(r.packs, ["first", "second"]);
        assert_eq!(r.candidate(0,"startup",0).as_deref(),Some("mods/first/screens/startup.png"));
        assert_eq!(r.candidate(0,"startup",1).as_deref(),Some("mods/second/screens/startup.png"));
        assert_eq!(r.candidate(0,"startup",2).as_deref(),Some("assets/screens/startup.png"));
        assert_eq!(r.candidate(0,"startup",3),None);
        assert_eq!(r.candidate(1,"s-a~2f b",0).as_deref(),Some("mods/first/audio/s-a~2f b.ogg"));
        for bad in ["../x","s-../escape","s-a.png","s-\\x","s-c:x","s-",""] {
            assert_eq!(r.candidate(1,bad,0),None);
        }
        assert_eq!(r.candidate(0,"arbitrary",0),None);
        assert_eq!(r.candidate(9,"startup",0),None);
    }
    #[test]
    fn malformed_or_oversized_manifest_still_native() {
        for bytes in [&[0xff][..],&vec![b'a';MAX_MANIFEST+1][..]] {
            let r=Resolver::parse(bytes);
            assert!(r.packs.is_empty());
            assert_eq!(r.candidate(0,"world",0).as_deref(),Some("assets/screens/world.png"));
        }
        let r = Resolver::parse((0..100).map(|i|format!("pack{i}\n")).collect::<String>().as_bytes());
        assert_eq!(r.packs.len(),MAX_PACKS);
        assert_eq!(r.candidate(0,"world",MAX_PACKS).as_deref(),Some("assets/screens/world.png"));
    }
}
