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
const MAX_WORLD_BYTES:usize=32*1024*1024;
type WorldKey=(Vec<u8>,u32,u32);
struct WorldAsset { image:RgbaImage, scale:u32 }
#[derive(Default)]
struct WorldCache {
    entries:std::collections::HashMap<WorldKey,Option<Box<WorldAsset>>>,
    bytes:usize,
}
static WORLD:OnceLock<std::sync::Mutex<WorldCache>>=OnceLock::new();
fn world_stem(name:&[u8],w:u32,h:u32)->Option<String> {
    if name.is_empty() || name.len()>96 || w==0 || h==0 || w>512 || h>512 {return None;}
    let escaped:String=name.iter().map(|b|format!("{b:02x}")).collect();
    Some(format!("s-{escaped}-{w}x{h}"))
}
fn load_world(resolver:&Resolver,root:&Path,stem:&str,w:u32,h:u32)->Option<WorldAsset> {
    for ordinal in 0..=resolver.packs.len() {
        let provider=resolver.packs.get(ordinal).map(|p|format!("mods/{p}")).unwrap_or_else(||"assets".into());
        for scale in [4,2,1] {
            let path=root.join(format!("{provider}/world/{stem}-{scale}x.png"));
            let Ok(file)=File::open(path) else {continue};
            let mut bytes=Vec::new();
            if file.take((MAX_WORLD_BYTES+1) as u64).read_to_end(&mut bytes).is_err() || bytes.len()>MAX_WORLD_BYTES {continue;}
            let Some(image)=png_image::decode_rgba_bounded(&bytes,2048) else {continue};
            if image.width!=(w*scale) as usize || image.height!=(h*scale) as usize ||
                !image.pixels.chunks_exact(4).any(|p|p[3]!=0) {continue;}
            return Some(WorldAsset {image,scale});
        }
    }
    None
}
#[repr(C)]
pub struct WorldRgbaView {pixels:*const u8,len:usize,width:u32,height:u32,scale:u32}
#[no_mangle]
pub unsafe extern "C" fn t5c_world_sprite_rgba(name:*const u8,len:usize,w:u32,h:u32,out:*mut WorldRgbaView)->i32 {
    if out.is_null() || out as usize%std::mem::align_of::<WorldRgbaView>()!=0 {return 0;}
    unsafe {out.write(WorldRgbaView {pixels:ptr::null(),len:0,width:0,height:0,scale:0});}
    if name.is_null() || len==0 || len>96 {return 0;}
    let name=unsafe {slice::from_raw_parts(name,len)};
    static FLAGS:OnceLock<(bool,bool)>=OnceLock::new();
    let (enabled,inventory)=*FLAGS.get_or_init(||(
        std::env::var("T5C_WORLD_HD").ok().as_deref()==Some("1"),
        std::env::var("T5C_WORLD_HD_INVENTORY").ok().as_deref()==Some("1")));
    if !enabled && !inventory {return 0;}
    if w==0 || h==0 || w>512 || h>512 {return 0;}
    let Ok(mut cache)=WORLD.get_or_init(Default::default).lock() else {return 0};
    let key=(name.to_vec(),w,h);
    if !cache.entries.contains_key(&key) {
        if cache.entries.len()>=8192 {return 0;}
        let Some(stem)=world_stem(name,w,h) else {return 0};
        if inventory {
            use std::io::Write;
            if let Ok(mut f)=std::fs::OpenOptions::new().create(true).append(true).open("T5C-world-assets.tsv") {
                let display=String::from_utf8_lossy(name).replace(['\t','\r','\n']," ");
                let _=writeln!(f,"{stem}\t{w}\t{h}\t{display}");
            }
        }
        let resolver=RESOLVER.get_or_init(||Resolver::load(Path::new("mods/enabled.txt")));
        let found=if enabled {load_world(resolver,Path::new("."),&stem,w,h)} else {None};
        let found=found.filter(|a|a.image.pixels.len()<=MAX_WORLD_BYTES-cache.bytes);
        if let Some(a)=&found {cache.bytes+=a.image.pixels.len();}
        cache.entries.insert(key.clone(),found.map(Box::new));
    }
    let Some(asset)=cache.entries.get(&key).and_then(|a|a.as_ref()) else {return 0;};
    unsafe {out.write(WorldRgbaView {pixels:asset.image.pixels.as_ptr(),len:asset.image.pixels.len(),
        width:asset.image.width as u32,height:asset.image.height as u32,scale:asset.scale});}
    1
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn world_key_and_dimensions() {
        assert_eq!(world_stem(b"A /",32,16).as_deref(),Some("s-41202f-32x16"));
        assert!(world_stem(b"x",0,16).is_none());
        assert!(world_stem(&[0;97],32,16).is_none());
        let root=std::env::temp_dir().join(format!("t5c-world-pack-{}",std::process::id()));
        for dir in ["mods/high/world","mods/low/world","assets/world"] {std::fs::create_dir_all(root.join(dir)).unwrap();}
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
        assert_eq!(load_world(&r,&root,&stem,2,3).unwrap().scale,2);
        std::fs::write(root.join(format!("mods/high/world/{stem}-1x.png")),png(2,3)).unwrap();
        assert_eq!(load_world(&r,&root,&stem,2,3).unwrap().scale,1);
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
