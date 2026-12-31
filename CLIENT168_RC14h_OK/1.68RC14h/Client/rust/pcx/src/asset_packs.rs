//! Shared, data-only override resolver. Existing game IDs and gameplay are
//! unchanged. A pack is explicitly enabled, never discovered/executed.
use std::{ffi::{c_char,CString},fs::File, io::{Read,ErrorKind}, path::Path, ptr, slice, sync::OnceLock};
use crate::png_image::{self,RgbaImage};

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
            2 if name=="cursor" => ("sprites","png"),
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

const MAX_CURSOR_FILE:usize=4*1024*1024;
const MAX_CURSOR_SIDE:usize=512;
struct CursorAsset { image:RgbaImage, source:CString }
#[derive(Default)]
struct CursorResult { asset:Option<CursorAsset>, rejected:u32 }
static CURSOR:OnceLock<CursorResult>=OnceLock::new();

// Resolve once per process, just like the pack manifest. Missing files are
// normal; invalid/unreadable candidates are counted and do not shadow others.
fn load_cursor(resolver:&Resolver, root:&Path) -> CursorResult {
    let mut result=CursorResult::default();
    for ordinal in 0..=resolver.packs.len() {
        let Some(path)=resolver.candidate(2,"cursor",ordinal) else { break; };
        let file=match File::open(root.join(&path)) {
            Ok(f)=>f,
            Err(e) if e.kind()==ErrorKind::NotFound=>continue,
            Err(_)=>{result.rejected+=1;continue;}
        };
        let mut bytes=Vec::new();
        if file.take((MAX_CURSOR_FILE+1) as u64).read_to_end(&mut bytes).is_err() || bytes.len()>MAX_CURSOR_FILE {
            result.rejected+=1;
            continue;
        }
        if terrain && !terrain_png(&bytes) {continue;}
            let Some(image)=png_image::decode_rgba_bounded(&bytes,MAX_CURSOR_SIDE) else {
            result.rejected+=1;continue;
        };
        // A completely invisible cursor is almost certainly a bad override.
        if !image.pixels.chunks_exact(4).any(|p| p[3]!=0) {
            result.rejected+=1;continue;
        }
        let Ok(source)=CString::new(path) else {result.rejected+=1;continue;};
        result.asset=Some(CursorAsset {image,source});
        break;
    }
    result
}

#[repr(C)]
pub struct CursorRgbaView {
    pixels:*const u8,
    len:usize,
    width:u32,
    height:u32,
    path:*const c_char,
    rejected:u32,
}

// All returned pointers belong to immutable process-lifetime Rust storage.
// C++ may borrow them, must never free or mutate them. On failure every field
// is zero except the count of rejected candidates. No decoded bytes are copied
// per frame and assets aren't reloaded until a restart.
#[no_mangle]
pub unsafe extern "C" fn t5c_cursor_rgba(out:*mut CursorRgbaView) -> i32 {
    if out.is_null() || (out as usize)%std::mem::align_of::<CursorRgbaView>()!=0 { return 0; }
    let result=CURSOR.get_or_init(|| {
        let resolver=RESOLVER.get_or_init(|| Resolver::load(Path::new("mods/enabled.txt")));
        load_cursor(resolver,Path::new("."))
    });
    let mut view=CursorRgbaView {pixels:ptr::null(),len:0,width:0,height:0,path:ptr::null(),rejected:result.rejected};
    if let Some(asset)=&result.asset {
        view.pixels=asset.image.pixels.as_ptr();
        view.len=asset.image.pixels.len();
        view.width=asset.image.width as u32;
        view.height=asset.image.height as u32;
        view.path=asset.source.as_ptr();
    }
    unsafe { out.write(view); }
    i32::from(result.asset.is_some())
}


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

// World artwork names are losslessly escaped, never used as filesystem paths.
const MAX_WORLD_FILE:usize=32*1024*1024;
const MAX_WORLD_BYTES:usize=64*1024*1024;
const MAX_WORLD_ENTRIES:usize=16384;
const MAX_INVENTORY:usize=65536;
type WorldKey=(Vec<u8>,u32,u32);
type CacheKey=(Vec<u8>,u32,u32,bool);
struct WorldAsset { image:RgbaImage, scale:u32, id:u32, provider:u32 }
// Pack-specific counters, unaffected by décor and inventory-only lookups.
// The ABI uses only 64-bit counters; the old RGBA lease layout stays intact.
#[repr(C)]
#[derive(Clone,Copy,Default)]
pub struct WorldV10CacheStats {
    hits:u64,loads:u64,rejected:u64,evictions:u64,
    bytes:u64,entries:u64,load_us:u64,load_max_us:u64,
    total_bytes:u64,total_entries:u64,
}
struct WorldEntry { asset:Option<std::sync::Arc<WorldAsset>>, touch:u64 }
#[derive(Default)]
struct WorldCache {
    entries:std::collections::HashMap<CacheKey,WorldEntry>,
    bytes:usize, clock:u64, next_id:u32, characters:[WorldV10CacheStats;2],
}
impl WorldCache {
    // A view pins the Arc: do not evict its bytes while native code borrows
    // them. Negative entries are evictable too and never permanently exhaust
    // the catalog. Failed allocation/capacity does not poison an asset ID.
    fn evict_one(&mut self,need_bytes:bool)->bool {
        let key=self.entries.iter().filter(|(_,e)| match &e.asset {
            Some(a)=>std::sync::Arc::strong_count(a)==1,
            None=>!need_bytes,
        }).min_by_key(|(_,e)|(e.asset.is_some(),e.touch)).map(|(k,_)|k.clone());
        let Some(key)=key else {return false;};
        if let Some(e)=self.entries.remove(&key) {
            if let Some(a)=e.asset {
                self.bytes-=a.image.pixels.len();
                if let Some(stats)=self.characters.get_mut(a.provider.wrapping_sub(10) as usize) {
                    stats.evictions=stats.evictions.saturating_add(1);
                    stats.bytes-=a.image.pixels.len() as u64;
                    stats.entries-=1;
                }
            }
        }
        true
    }
    fn acquire(&mut self,key:CacheKey,budget:usize,max_entries:usize,load:impl FnOnce()->Option<WorldAsset>)
        ->Option<std::sync::Arc<WorldAsset>> {
        self.clock=self.clock.saturating_add(1);
        if let Some(e)=self.entries.get_mut(&key) {
            e.touch=self.clock;
            if let Some(stats)=e.asset.as_ref().and_then(|a|self.characters.get_mut(a.provider.wrapping_sub(10) as usize)) {
                stats.hits=stats.hits.saturating_add(1);
            }
            return e.asset.clone();
        }
        // The resolver and decode still run in exactly the same order with
        // the same cache limits. Only the opt-in timer adds work on a miss.
        let start=world_character_diagnostics().then(std::time::Instant::now);
        let candidate=load();
        let size=candidate.as_ref().map_or(0,|a|a.image.pixels.len());
        let provider=candidate.as_ref().map_or(0,|a|a.provider);
        if let Some(stats)=self.characters.get_mut(provider.wrapping_sub(10) as usize) {
            if let Some(start)=start {
                let elapsed=start.elapsed().as_micros().min(u128::from(u64::MAX)) as u64;
                stats.load_us=stats.load_us.saturating_add(elapsed);
                stats.load_max_us=stats.load_max_us.max(elapsed);
            }
        }
        if size>budget || max_entries==0 {
            self.reject_character(provider);return None;
        }
        while size>budget-self.bytes {
            if !self.evict_one(true) {self.reject_character(provider);return None;}
        }
        while self.entries.len()>=max_entries {
            if !self.evict_one(false) {self.reject_character(provider);return None;}
        }
        let asset=if let Some(mut a)=candidate {
            let Some(id)=self.next_id.checked_add(1) else {self.reject_character(provider);return None;};
            self.next_id=id;
            a.id=self.next_id;
            self.bytes+=size;
            if let Some(stats)=self.characters.get_mut(provider.wrapping_sub(10) as usize) {
                stats.loads=stats.loads.saturating_add(1);
                stats.bytes+=size as u64;
                stats.entries+=1;
            }
            Some(std::sync::Arc::new(a))
        } else {None};
        self.entries.insert(key,WorldEntry {asset:asset.clone(),touch:self.clock});
        asset
    }
    fn reject_character(&mut self,provider:u32) {
        if let Some(stats)=self.characters.get_mut(provider.wrapping_sub(10) as usize) {stats.rejected=stats.rejected.saturating_add(1);}
    }
    fn character_snapshot(&self,provider:u32)->Option<WorldV10CacheStats> {
        Some(WorldV10CacheStats {total_bytes:self.bytes as u64,total_entries:self.entries.len() as u64,..*self.characters.get(provider.wrapping_sub(10) as usize)?})
    }
}
static WORLD:OnceLock<std::sync::Mutex<WorldCache>>=OnceLock::new();
fn world_stem(name:&[u8],w:u32,h:u32)->Option<String> {
    if name.is_empty() || name.len()>96 || w==0 || h==0 || w>512 || h>512 {return None;}
    let escaped:String=name.iter().map(|b|format!("{b:02x}")).collect();
    Some(format!("s-{escaped}-{w}x{h}"))
}
// Terrain accepts straight RGBA8 PNGs in sRGB (untagged is interpreted as sRGB).
// Reject non-sRGB embedded profiles/gamma rather than silently changing the artwork.
fn terrain_png(bytes:&[u8])->bool {
    if bytes.len()<33 || &bytes[..8]!=b"\x89PNG\r\n\x1a\n" || &bytes[12..16]!=b"IHDR" ||
        bytes[24]!=8 || bytes[25]!=6 {return false;}
    let mut at=8;
    while at+12<=bytes.len() {
        let n=u32::from_be_bytes(bytes[at..at+4].try_into().unwrap()) as usize;
        let Some(end)=at.checked_add(12).and_then(|v|v.checked_add(n)) else {return false;};
        if end>bytes.len() {return false;}
        let tag=&bytes[at+4..at+8];
        if tag==b"iCCP" || (tag==b"gAMA" && (n!=4 || bytes[at+8..at+12]!=45455u32.to_be_bytes())) {return false;}
        if tag==b"IEND" {return true;}
        at=end;
    }
    false
}
fn load_world(resolver:&Resolver,root:&Path,stem:&str,w:u32,h:u32,terrain:bool)->Option<WorldAsset> {
    for ordinal in 0..=resolver.packs.len() {
        let provider=resolver.packs.get(ordinal).map(|p|format!("mods/{p}")).unwrap_or_else(||"assets".into());
        for scale in [4,2,1] {
            let path=root.join(format!("{provider}/world/{stem}-{scale}x.png"));
            let Ok(file)=File::open(path) else {continue};
            let mut bytes=Vec::new();
            if file.take((MAX_WORLD_FILE+1) as u64).read_to_end(&mut bytes).is_err() || bytes.len()>MAX_WORLD_FILE {continue;}
            if terrain && !terrain_png(&bytes) {continue;}
            let Some(image)=png_image::decode_rgba_bounded(&bytes,2048) else {continue;};
            if image.width!=(w*scale) as usize || image.height!=(h*scale) as usize ||
                !image.pixels.chunks_exact(4).any(|p|p[3]!=0) {continue;}
            // Identify the actual provider which won the existing priority
            // search, not a guessed sprite prefix or a requested key.
            let provider=match resolver.packs.get(ordinal).map(String::as_str) {
                Some("t5c-personnages-v10")=>10,Some("t5c-personnages-v11")=>11,_=>0,
            };
            return Some(WorldAsset {image,scale,id:0,provider});
        }
    }
    None
}
fn world_character_diagnostics()->bool {
    static ENABLED:OnceLock<bool>=OnceLock::new();
    *ENABLED.get_or_init(||["T5C_WORLD_HD_V10_DIAGNOSTICS","T5C_WORLD_HD_V11_DIAGNOSTICS"].iter().any(|key|std::env::var(key).ok().as_deref()==Some("1")))
}
fn world_flags()->(bool,bool) {
    static FLAGS:OnceLock<(bool,bool)>=OnceLock::new();
    *FLAGS.get_or_init(||(
        std::env::var("T5C_WORLD_HD").ok().as_deref()==Some("1"),
        std::env::var("T5C_WORLD_HD_INVENTORY").ok().as_deref()==Some("1")))
}
fn display_name(name:&[u8])->String {
    String::from_utf8_lossy(name).replace(['\t','\r','\n']," ")
}
// Inventory lifetime is independent of decoded image eviction. The main
// TSV stays compatible; terrain has its own file and explicitly does not
// claim that an observed map-assembly draw is already replaceable.
struct Inventory<K> {
    seen:std::collections::HashSet<K>,
}
impl<K> Default for Inventory<K> {
    fn default()->Self {Self {seen:Default::default()}}
}
impl<K:std::hash::Hash+Eq> Inventory<K> {
    fn append(&mut self,path:&Path,key:K,line:impl FnOnce()->String)->bool {
        use std::io::Write;
        if self.seen.len()>=MAX_INVENTORY || self.seen.contains(&key) {return false;}
        let Ok(mut f)=std::fs::OpenOptions::new().create(true).append(true).open(path) else {return false;};
        if writeln!(f,"{}",line()).is_err() {return false;}
        self.seen.insert(key);true
    }
}
type TerrainKey=(WorldKey,u32,u32,[i32;4],u32,u32);
static WORLD_INVENTORY:OnceLock<std::sync::Mutex<Inventory<WorldKey>>>=OnceLock::new();
static TERRAIN_INVENTORY:OnceLock<std::sync::Mutex<Inventory<TerrainKey>>>=OnceLock::new();
#[no_mangle]
pub unsafe extern "C" fn t5c_terrain_asset_observed(name:*const u8,len:usize,w:u32,h:u32,
    mode:u32,transparency:u32,ox1:i32,oy1:i32,ox2:i32,oy2:i32,mirror:u32,wrap:u32)->i32 {
    if !world_flags().1 || name.is_null() || len==0 || len>96 || mirror>1 || wrap>1 {return 0;}
    let name=unsafe {slice::from_raw_parts(name,len)};
    if w==0 || h==0 || w>512 || h>512 {return 0;}
    let Ok(mut inv)=TERRAIN_INVENTORY.get_or_init(Default::default).lock() else {return 0;};
    let key=((name.to_vec(),w,h),mode,transparency,[ox1,oy1,ox2,oy2],mirror,wrap);
    i32::from(inv.append(Path::new("T5C-terrain-assets.tsv"),key,|| {
        let stem=world_stem(name,w,h).expect("validated dimensions and name");
        format!("{stem}\t{w}\t{h}\t{}\t{mode}\t{transparency}\t{ox1}\t{oy1}\t{ox2}\t{oy2}\t{mirror}\t{wrap}\tmap-assembly-only",display_name(name))
    }))
}
#[repr(C)]
pub struct WorldRgbaView {pixels:*const u8,len:usize,width:u32,height:u32,scale:u32,id:u32,lease:*const std::ffi::c_void}
#[no_mangle]
pub unsafe extern "C" fn t5c_world_sprite_acquire(name:*const u8,len:usize,w:u32,h:u32,out:*mut WorldRgbaView)->i32 {
    unsafe {world_sprite_acquire(name,len,w,h,out,false)}
}
#[no_mangle]
pub unsafe extern "C" fn t5c_terrain_sprite_acquire(name:*const u8,len:usize,w:u32,h:u32,out:*mut WorldRgbaView)->i32 {
    unsafe {world_sprite_acquire(name,len,w,h,out,true)}
}
unsafe fn world_sprite_acquire(name:*const u8,len:usize,w:u32,h:u32,out:*mut WorldRgbaView,terrain:bool)->i32 {
    if out.is_null() || out as usize%std::mem::align_of::<WorldRgbaView>()!=0 {return 0;}
    unsafe {out.write(WorldRgbaView {pixels:ptr::null(),len:0,width:0,height:0,scale:0,id:0,lease:ptr::null()});}
    if name.is_null() || len==0 || len>96 {return 0;}
    let name=unsafe {slice::from_raw_parts(name,len)};
    let (enabled,inventory)=world_flags();
    if !enabled && !inventory {return 0;}
    if w==0 || h==0 || w>512 || h>512 {return 0;}
    let key=(name.to_vec(),w,h);
    if inventory {
        if let Ok(mut inv)=WORLD_INVENTORY.get_or_init(Default::default).lock() {
            inv.append(Path::new("T5C-world-assets.tsv"),key.clone(),|| {
                let stem=world_stem(name,w,h).expect("validated dimensions and name");
                format!("{stem}\t{w}\t{h}\t{}",display_name(name))
            });
        }
    }
    if !enabled {return 0;}
    let Ok(mut cache)=WORLD.get_or_init(Default::default).lock() else {return 0};
    let Some(asset)=cache.acquire((key.0,key.1,key.2,terrain),MAX_WORLD_BYTES,MAX_WORLD_ENTRIES,|| {
        let stem=world_stem(name,w,h)?;
        let resolver=RESOLVER.get_or_init(||Resolver::load(Path::new("mods/enabled.txt")));
        load_world(resolver,Path::new("."),&stem,w,h,terrain)
    }) else {return 0;};
    let view=WorldRgbaView {pixels:asset.image.pixels.as_ptr(),len:asset.image.pixels.len(),
        width:asset.image.width as u32,height:asset.image.height as u32,scale:asset.scale,id:asset.id,
        lease:std::sync::Arc::into_raw(asset).cast()};
    unsafe {out.write(view);}
    1
}
// These functions use a live opaque lease under the caller's existing
// ownership contract. They do not acquire, decode or release a texture.
#[no_mangle]
pub unsafe extern "C" fn t5c_world_sprite_is_v10(lease:*const std::ffi::c_void)->i32 {
    if lease.is_null() {return 0;}
    i32::from(unsafe {&*lease.cast::<WorldAsset>()}.provider==10)
}
#[no_mangle]
pub unsafe extern "C" fn t5c_world_sprite_character_provider(lease:*const std::ffi::c_void)->u32 {
    if lease.is_null() {return 0;}
    unsafe {&*lease.cast::<WorldAsset>()}.provider
}
#[no_mangle]
pub unsafe extern "C" fn t5c_world_v10_cache_stats(out:*mut WorldV10CacheStats)->i32 {
    unsafe {t5c_world_character_cache_stats(10,out)}
}
#[no_mangle]
pub unsafe extern "C" fn t5c_world_character_cache_stats(provider:u32,out:*mut WorldV10CacheStats)->i32 {
    if out.is_null() || out as usize%std::mem::align_of::<WorldV10CacheStats>()!=0 {return 0;}
    let Some(cache)=WORLD.get() else {return 0;};
    // Diagnostic snapshot must never wait for the gameplay's decoder lock.
    let Ok(c)=cache.try_lock() else {return 0;};
    let Some(stats)=c.character_snapshot(provider) else {return 0;};
    unsafe {out.write(stats);}
    1
}
// Exactly one release per successful acquire. No borrowed pointer survives
// its native RAII guard, even when another thread is loading new textures.
#[no_mangle]
pub unsafe extern "C" fn t5c_world_sprite_release(lease:*const std::ffi::c_void) {
    if !lease.is_null() {drop(unsafe {std::sync::Arc::from_raw(lease.cast::<WorldAsset>())});}
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn world_cache_evicts_lru_and_pins_native_views() {
        let mut c=WorldCache::default();
        let key=|n:u8| (vec![n],1,1,false);
        let load=||Some(WorldAsset {image:RgbaImage {width:1,height:1,pixels:vec![255;4]},scale:1,id:0,provider:0});
        let a=c.acquire(key(1),8,3,load).unwrap();
        let b=c.acquire(key(2),8,3,load).unwrap();let b_id=b.id;
        // Both views are pinned. A miss does not become a permanent negative.
        assert!(c.acquire(key(3),8,3,load).is_none());
        assert_eq!(a.image.pixels,[255;4]);
        drop(b);
        let d=c.acquire(key(3),8,3,load).unwrap();
        assert_ne!(d.id,b_id);assert_eq!(c.bytes,8);
        drop(d);drop(a);
        let again=c.acquire(key(2),8,3,load).unwrap();
        assert_ne!(again.id,b_id);
        assert!(c.entries.contains_key(&key(3)));
        assert!(!c.entries.contains_key(&key(1)));
        drop(again);
        assert!(c.acquire(key(4),8,3,||None).is_none());
        assert!(c.acquire(key(4),8,3,||panic!("negative cache missed")).is_none());
        assert!(c.acquire(key(5),8,3,||None).is_none());
        assert!(c.entries.len()<=3 && c.bytes<=8);
    }
    #[test]
    fn v10_stats_count_only_actual_provider_and_preserve_eviction() {
        let mut c=WorldCache::default();
        let key=|n:u8| (vec![n],1,1,false);
        let load=|provider|Some(WorldAsset {image:RgbaImage {width:1,height:1,pixels:vec![255;4]},scale:1,id:0,provider});
        let a=c.acquire(key(1),8,4,||load(10)).unwrap();
        let b=c.acquire(key(2),8,4,||load(0)).unwrap();
        assert_eq!(c.character_snapshot(10).unwrap().loads,1);
        assert_eq!(c.character_snapshot(10).unwrap().bytes,4);
        assert_eq!(c.character_snapshot(10).unwrap().total_bytes,8);
        let h=c.acquire(key(1),8,4,||panic!("cache miss")).unwrap();
        assert_eq!(c.character_snapshot(10).unwrap().hits,1);
        assert_eq!(unsafe {t5c_world_sprite_is_v10(std::sync::Arc::as_ptr(&h).cast())},1);
        assert_eq!(unsafe {t5c_world_sprite_is_v10(std::sync::Arc::as_ptr(&b).cast())},0);
        assert!(c.acquire(key(3),8,4,||load(10)).is_none());
        assert_eq!(c.character_snapshot(10).unwrap().rejected,1);
        drop(h);drop(a);
        let d=c.acquire(key(3),8,4,||load(10)).unwrap();
        assert_eq!(c.character_snapshot(10).unwrap().evictions,1);
        assert_eq!(c.character_snapshot(10).unwrap().loads,2);
        assert_eq!(c.character_snapshot(10).unwrap().entries,1);
        assert_eq!(c.character_snapshot(10).unwrap().bytes,4);
        drop(d);drop(b);
    }
    #[test]
    fn terrain_inventory_is_deduplicated_and_separate() {
        let root=std::env::temp_dir().join(format!("t5c-inventory-{}",std::process::id()));
        std::fs::create_dir_all(&root).unwrap();
        let mut world=Inventory::default();let mut terrain=Inventory::default();
        let p=root.join("world.tsv");let q=root.join("terrain.tsv");
        let line="s-61-1x1\t1\t1\ta".to_owned();
        assert!(world.append(&p,1,||line.clone()));
        assert!(!world.append(&p,1,||line.clone()));
        assert!(terrain.append(&q,1,||format!("{line}\tmap-assembly-only")));
        assert_eq!(std::fs::read_to_string(p).unwrap().lines().count(),1);
        assert!(std::fs::read_to_string(q).unwrap().contains("map-assembly-only"));
        std::fs::remove_dir_all(root).unwrap();
    }
    #[test]
    fn world_key_and_dimensions() {
        assert_eq!(world_stem(b"A /",32,16).as_deref(),Some("s-41202f-32x16"));
        assert!(world_stem(b"x",0,16).is_none());
        assert!(world_stem(&[0;97],32,16).is_none());
        let root=std::env::temp_dir().join(format!("t5c-world-pack-{}",std::process::id()));
        for dir in ["mods/high/world","mods/low/world","mods/t5c-personnages-v10/world","mods/t5c-personnages-v11/world","assets/world"] {std::fs::create_dir_all(root.join(dir)).unwrap();}
        let png=|w:u32,h:u32| {
            let mut out=Vec::new();
            {let mut e=png::Encoder::new(&mut out,w,h);e.set_color(png::ColorType::Rgba);e.set_depth(png::BitDepth::Eight);
             e.write_header().unwrap().write_image_data(&vec![255;(w*h*4) as usize]).unwrap();}
            out
        };
        let stem=world_stem(b"A /",2,3).unwrap();
        std::fs::write(root.join(format!("mods/high/world/{stem}-4x.png")),png(7,12)).unwrap();
        std::fs::write(root.join(format!("mods/high/world/{stem}-2x.png")),b"bad").unwrap();
        std::fs::write(root.join(format!("mods/low/world/{stem}-2x.png")),png(4,6)).unwrap();
        let r=Resolver::parse(b"high\nlow");
        assert_eq!(load_world(&r,&root,&stem,2,3,false).unwrap().scale,2);
        assert_eq!(load_world(&r,&root,&stem,2,3,true).unwrap().scale,2);
        std::fs::write(root.join(format!("mods/high/world/{stem}-1x.png")),png(2,3)).unwrap();
        assert_eq!(load_world(&r,&root,&stem,2,3,false).unwrap().scale,1);
        assert_eq!(load_world(&r,&root,&stem,2,3,true).unwrap().scale,1);
        let new_stem=world_stem(b"Not on any list",3,5).unwrap();
        assert!(load_world(&r,&root,&new_stem,3,5,true).is_none());
        let new_path=root.join(format!("mods/high/world/{new_stem}-4x.png"));
        std::fs::write(&new_path,png(12,20)).unwrap();
        assert_eq!(load_world(&r,&root,&new_stem,3,5,true).unwrap().scale,4);
        std::fs::remove_file(new_path).unwrap();
        assert!(load_world(&r,&root,&new_stem,3,5,true).is_none());
        std::fs::write(root.join(format!("mods/t5c-personnages-v10/world/{stem}-4x.png")),png(8,12)).unwrap();
        let r=Resolver::parse(b"high\nt5c-personnages-v10");
        assert_eq!(load_world(&r,&root,&stem,2,3,false).unwrap().provider,0);
        std::fs::remove_file(root.join(format!("mods/high/world/{stem}-1x.png"))).unwrap();
        let a=load_world(&r,&root,&stem,2,3,false).unwrap();
        assert_eq!(a.scale,4);assert_eq!(a.provider,10);
        std::fs::write(root.join(format!("mods/t5c-personnages-v11/world/{stem}-4x.png")),png(8,12)).unwrap();
        let r=Resolver::parse(b"t5c-personnages-v11\nt5c-personnages-v10");
        let v11=load_world(&r,&root,&stem,2,3,false).unwrap();
        assert_eq!(v11.provider,11);
        let mut c=WorldCache::default();
        let lease=c.acquire((b"x".to_vec(),2,3,false),1024,4,||Some(v11)).unwrap();
        assert_eq!(unsafe {t5c_world_sprite_character_provider(std::sync::Arc::as_ptr(&lease).cast())},11);
        assert_eq!(c.character_snapshot(11).unwrap().loads,1);
        assert_eq!(c.character_snapshot(10).unwrap().loads,0);
        std::fs::remove_dir_all(root).unwrap();
    }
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
        assert_eq!(r.candidate(2,"cursor",0).as_deref(),Some("mods/first/sprites/cursor.png"));
        assert_eq!(r.candidate(2,"cursor",2).as_deref(),Some("assets/sprites/cursor.png"));
        assert_eq!(r.candidate(2,"../cursor",0),None);
        assert_eq!(r.candidate(2,"cursor.png",0),None);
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
    #[test]
    fn cursor_pack_png_priority_and_alpha_fallback() {
        use std::{fs,time::{SystemTime,UNIX_EPOCH}};
        let root=std::env::temp_dir().join(format!("t5c-cursor-test-{}-{}",std::process::id(),SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_nanos()));
        for dir in ["mods/high/sprites","mods/low/sprites","assets/sprites"] {
            fs::create_dir_all(root.join(dir)).unwrap();
        }
        let png=|w:u32,rgba:&[u8]| {
            let mut out=Vec::new();
            {
                let mut enc=png::Encoder::new(&mut out,w,1);
                enc.set_color(png::ColorType::Rgba);
                enc.set_depth(png::BitDepth::Eight);
                enc.write_header().unwrap().write_image_data(rgba).unwrap();
            }
            out
        };
        let r=Resolver::parse(b"high\nlow\n");
        let high=root.join("mods/high/sprites/cursor.png");
        let low=root.join("mods/low/sprites/cursor.png");
        let base=root.join("assets/sprites/cursor.png");
        fs::write(&high,b"corrupt").unwrap();
        let pixels=[13,27,42,128,100,200,30,0];
        fs::write(&low,png(2,&pixels)).unwrap();
        fs::write(&base,png(1,&[9,8,7,255])).unwrap();
        let got=load_cursor(&r,&root);
        assert_eq!(got.rejected,1);
        let got=got.asset.unwrap();
        assert_eq!(got.source.to_str().unwrap(),"mods/low/sprites/cursor.png");
        assert_eq!(got.image.pixels,pixels);
        fs::write(&high,png(1,&[22,33,44,255])).unwrap();
        assert_eq!(load_cursor(&r,&root).asset.unwrap().image.pixels,[22,33,44,255]);
        fs::write(&high,png(513,&vec![255;513*4])).unwrap();
        fs::write(&low,png(1,&[6,7,8,0])).unwrap();
        let fallback=load_cursor(&r,&root);
        assert_eq!(fallback.rejected,2);
        assert_eq!(fallback.asset.unwrap().image.pixels,[9,8,7,255]);
        fs::remove_file(&base).unwrap();
        assert!(load_cursor(&r,&root).asset.is_none());
        fs::remove_dir_all(&root).unwrap();
    }

}
