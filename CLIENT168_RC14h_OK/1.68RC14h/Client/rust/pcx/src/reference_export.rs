//! Opt-in, exact-target diagnostic. Never reconstruct artwork from the framebuffer.
use crate::nck::{read_chunk,Run};
use std::{fs,io::BufWriter,path::Path,slice};

struct Reference {
    rgba:Vec<u8>,
    coverage:Vec<u8>,
    shadow:Vec<u8>,
}
fn empty(w:usize,h:usize)->Reference {
    Reference{rgba:vec![0;w*h*4],coverage:vec![0;w*h],shadow:vec![0;w*h]}
}
fn set_color(r:&mut Reference,i:usize,palette:&[u8],index:u8) {
    let v=index as usize*3;
    r.rgba[i*4..i*4+3].copy_from_slice(&palette[v..v+3]);
    r.rgba[i*4+3]=255;
    r.coverage[i]=255;
}
fn decode(data:&[u8],palette:&[u8],mode:u32,w:usize,h:usize,stride:usize,transparent:i32)->Option<Reference> {
    if w==0 || h==0 || w>512 || h>512 || palette.len()!=768 {return None;}
    let mut r=empty(w,h);
    match mode {
        1|9=>{
            if stride<w || data.len()<stride.checked_mul(h)? {return None;}
            for y in 0..h {for x in 0..w {
                let index=data[y*stride+x];
                if index as i32!=transparent {set_color(&mut r,y*w+x,palette,index);}
            }}
        }
        2=>{
            let mut tail=data;
            let mut y=0usize;
            loop {
                let (x,run,next,rest)=read_chunk(tail)?;
                let start=x as usize;let end=start.checked_add(run.len())?;
                // NCK expansion may contain aligned row padding. Keep only the
                // logical canvas and do not infer pixels outside it.
                if run.len()!=0 && end>((w+3)&!3) {return None;}
                if y>=h {return None;}
                for px in start.min(w)..end.min(w) {
                    let i=y*w+px;
                    match run {
                        Run::Pixels(p)=>set_color(&mut r,i,palette,p[px-start]),
                        Run::Shadow(_)=>{r.shadow[i]=255;r.coverage[i]=255;}
                    }
                }
                tail=rest;
                match next {0=>break,1=>{},2=>{y+=1;if y==h {break;}},_=>return None}
            }
        }
        _=>return None
    }
    Some(r)
}
fn png_file(path:&Path,w:u32,h:u32,rgba:&[u8],color:png::ColorType)->Option<()> {
    let f=BufWriter::new(fs::File::create(path).ok()?);
    let mut e=png::Encoder::new(f,w,h);
    e.set_color(color);
    e.set_depth(png::BitDepth::Eight);
    e.set_source_srgb(png::SrgbRenderingIntent::Perceptual);
    let mut writer=e.write_header().ok()?;
    writer.write_image_data(rgba).ok()?;
    writer.finish().ok()?;
    Some(())
}
const STEM:&str="s-526f636b446f6f7231-40x99";
fn write_reference(r:&Reference,palette:&[u8],w:u32,h:u32,dir:&Path,stem:&str)->Option<()> {
    fs::create_dir_all(dir).ok()?;
    png_file(&dir.join(format!("{stem}-source.png")),w,h,&r.rgba,png::ColorType::Rgba)?;
    png_file(&dir.join(format!("{stem}-source-coverage.png")),w,h,&r.coverage,png::ColorType::Grayscale)?;
    png_file(&dir.join(format!("{stem}-shadow-coverage.png")),w,h,&r.shadow,png::ColorType::Grayscale)?;
    fs::write(dir.join(format!("{stem}-palette.rgb")),palette).ok()?;
    Some(())
}
// The native caller filters name and dimensions, this ABI independently checks
// the exact pilot geometry. Buffers are read-only and never retained.
#[no_mangle]
pub unsafe extern "C" fn t5c_reference_export_source(data:*const u8,len:usize,palette:*const u8,mode:u32,
    w:u32,h:u32,stride:u32,transparent:i32)->i32 {
    if data.is_null() || palette.is_null() || len==0 || len>1024*1024 || w!=40 || h!=99 ||
        stride>512 || !(-1..=255).contains(&transparent) {return 0;}
    let p=unsafe{slice::from_raw_parts(palette,768)};
    let b=unsafe{slice::from_raw_parts(data,len)};
    let Some(r)=decode(b,p,mode,w as usize,h as usize,stride as usize,transparent) else {return 0;};
    i32::from(write_reference(&r,p,w,h,Path::new("T5C-reference"),STEM).is_some())
}
// Actual RAW destination coverage (not the color-index mask) from the exact
// decoded surface. A separate PNG preserves color-key collisions and checker
// pixels instead of guessing at them from a screenshot.
#[no_mangle]
pub unsafe extern "C" fn t5c_reference_export_runtime_mask(data:*const u8,len:usize,w:u32,h:u32,pitch:u32,
    keyed:u32,low:u32,high:u32)->i32 {
    if data.is_null() || w!=40 || h!=99 || pitch<w*2 || pitch>8192 || keyed>1 || low>high ||
        len!=(h as usize-1)*pitch as usize+w as usize*2 {return 0;}
    let b=unsafe{slice::from_raw_parts(data,len)};
    i32::from(write_runtime(b,w,h,pitch,keyed,low,high,Path::new("T5C-reference"),STEM).is_some())
}
fn write_runtime(b:&[u8],w:u32,h:u32,pitch:u32,keyed:u32,low:u32,high:u32,dir:&Path,stem:&str)->Option<()> {
    if w==0 || h==0 || pitch<w*2 || pitch>8192 || keyed>1 || low>high ||
        b.len()!=(h as usize-1)*pitch as usize+w as usize*2 {return None;}
    let mut mask=vec![0;w as usize*h as usize];
    for y in 0..h as usize {for x in 0..w as usize {
        let i=y*pitch as usize+x*2;
        let v=u16::from_le_bytes([b[i],b[i+1]]) as u32;
        mask[y*w as usize+x]=if keyed!=0 && v>=low && v<=high {0}else{255};
    }}
    fs::create_dir_all(dir).ok()?;
    png_file(&dir.join(format!("{stem}-runtime-coverage.png")),w,h,&mask,png::ColorType::Grayscale)
}

const ARM_HEIGHTS:[u32;17]=[51,50,48,47,47,47,48,50,53,53,53,52,51,50,50,50,51];
fn arm_stem(index:u32,w:u32,h:u32)->Option<String> {
    if w!=60 || ARM_HEIGHTS.get(index as usize).copied()!=Some(h) {return None;}
    // The exact case-sensitive bytes are fixed and the filename never uses
    // unchecked archive text or caller-controlled path components.
    Some(format!("s-36346b41726d6f7253686f705369676e2d{:02x}-60x{h}",b'a'+index as u8))
}
fn arm_directory(session:&[u8])->Option<std::path::PathBuf> {
    if session.is_empty() || session.len()>64 ||
        !session.iter().all(|b|b.is_ascii_alphanumeric() || *b==b'-') ||
        !session[0].is_ascii_alphanumeric() {return None;}
    // prefix avoids reserved Windows device names even for manual sessions.
    let session=std::str::from_utf8(session).ok()?;
    Some(Path::new("T5C-reference-armurerie").join(format!("session-{session}")))
}
#[no_mangle]
pub unsafe extern "C" fn t5c_armor_reference_source(session:*const u8,session_len:usize,index:u32,
    data:*const u8,len:usize,palette:*const u8,mode:u32,w:u32,h:u32,stride:u32,transparent:i32)->i32 {
    if session.is_null() || session_len==0 || session_len>64 || data.is_null() || palette.is_null() ||
        len==0 || len>1024*1024 || stride>512 || !(-1..=255).contains(&transparent) {return 0;}
    let Some(stem)=arm_stem(index,w,h) else {return 0;};
    let Some(dir)=arm_directory(unsafe {slice::from_raw_parts(session,session_len)}) else {return 0;};
    let p=unsafe {slice::from_raw_parts(palette,768)};
    let b=unsafe {slice::from_raw_parts(data,len)};
    let Some(r)=decode(b,p,mode,w as usize,h as usize,stride as usize,transparent) else {return 0;};
    i32::from(write_reference(&r,p,w,h,&dir,&stem).is_some())
}
#[no_mangle]
pub unsafe extern "C" fn t5c_armor_reference_runtime(session:*const u8,session_len:usize,index:u32,
    data:*const u8,len:usize,w:u32,h:u32,pitch:u32,keyed:u32,low:u32,high:u32)->i32 {
    if session.is_null() || session_len==0 || session_len>64 || data.is_null() ||
        pitch<w.saturating_mul(2) || pitch>8192 || keyed>1 || low>high {return 0;}
    let Some(stem)=arm_stem(index,w,h) else {return 0;};
    if len!=(h as usize-1)*pitch as usize+w as usize*2 {return 0;}
    let Some(dir)=arm_directory(unsafe {slice::from_raw_parts(session,session_len)}) else {return 0;};
    i32::from(write_runtime(unsafe {slice::from_raw_parts(data,len)},w,h,pitch,keyed,low,high,&dir,&stem).is_some())
}

// Source IDs are deliberately not HD stems; take those from actual inventories.
fn bench_directory(session:&[u8])->Option<std::path::PathBuf> {
    if session.is_empty() || session.len()>64 || !session[0].is_ascii_alphanumeric() ||
        !session.iter().all(|b|b.is_ascii_alphanumeric() || *b==b'-') {return None;}
    Some(Path::new("T5C-reference-bancs").join(format!("session-{}",std::str::from_utf8(session).ok()?)))
}
fn bench_stem(id:u32,w:u32,h:u32,kind:&str)->Option<String> {
    if !(1..=32).contains(&id) || w!=84 || h!=60 {return None;}
    Some(format!("bench-{kind}-{id:03}"))
}
#[no_mangle]
pub unsafe extern "C" fn t5c_bench_reference_source(session:*const u8,session_len:usize,id:u32,
    data:*const u8,len:usize,palette:*const u8,mode:u32,w:u32,h:u32,stride:u32,transparent:i32)->i32 {
    if session.is_null() || session_len==0 || session_len>64 || data.is_null() || palette.is_null() ||
        len==0 || len>1024*1024 || stride>512 || !(-1..=255).contains(&transparent) {return 0;}
    let Some(stem)=bench_stem(id,w,h,"source") else {return 0;};
    let Some(dir)=bench_directory(unsafe {slice::from_raw_parts(session,session_len)}) else {return 0;};
    let p=unsafe {slice::from_raw_parts(palette,768)};
    let b=unsafe {slice::from_raw_parts(data,len)};
    let Some(r)=decode(b,p,mode,w as usize,h as usize,stride as usize,transparent) else {return 0;};
    if write_reference(&r,p,w,h,&dir,&stem).is_none() {return 0;}
    let color:Vec<_>=r.rgba.chunks_exact(4).map(|p|p[3]).collect();
    i32::from(png_file(&dir.join(format!("{stem}-color-coverage.png")),w,h,&color,png::ColorType::Grayscale).is_some())
}
#[no_mangle]
pub unsafe extern "C" fn t5c_bench_reference_runtime(session:*const u8,session_len:usize,id:u32,
    data:*const u8,len:usize,w:u32,h:u32,pitch:u32,keyed:u32,low:u32,high:u32)->i32 {
    if session.is_null() || session_len==0 || session_len>64 || data.is_null() ||
        pitch<w.saturating_mul(2) || pitch>8192 || keyed>1 || low>high {return 0;}
    let Some(stem)=bench_stem(id,w,h,"runtime") else {return 0;};
    if len!=(h as usize-1)*pitch as usize+w as usize*2 {return 0;}
    let Some(dir)=bench_directory(unsafe {slice::from_raw_parts(session,session_len)}) else {return 0;};
    i32::from(write_runtime(unsafe {slice::from_raw_parts(data,len)},w,h,pitch,keyed,low,high,&dir,&stem).is_some())
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn bench_exact_geometry_session_and_source_alpha() {
        assert_eq!(bench_stem(1,84,60,"source").as_deref(),Some("bench-source-001"));
        assert!(bench_stem(1,83,60,"source").is_none());
        assert!(bench_stem(33,84,60,"source").is_none());
        assert!(bench_directory(b"../bad").is_none());
        let mut palette=[0;768];palette[3..6].copy_from_slice(&[80,100,120]);
        let mut pixels=vec![0;84*60];pixels[84*59+83]=1;
        let r=decode(&pixels,&palette,1,84,60,84,0).unwrap();
        assert_eq!(&r.rgba[..4],&[0,0,0,0]);
        assert_eq!(&r.rgba[r.rgba.len()-4..],&[80,100,120,255]);
        assert_eq!(r.coverage.iter().filter(|v|**v!=0).count(),1);
    }

    #[test]
    fn armor_seventeen_exact_canvases_unique_paths_and_masks() {
        let root=std::env::temp_dir().join(format!("t5c-armor-reference-{}",std::process::id()));
        let mut stems=std::collections::HashSet::new();
        let mut palette=[0u8;768];palette[3..6].copy_from_slice(&[21,43,65]);
        for (i,&h) in ARM_HEIGHTS.iter().enumerate() {
            let stem=arm_stem(i as u32,60,h).unwrap();
            assert!(stems.insert(stem.clone()));
            assert!(arm_stem(i as u32,61,h).is_none());
            assert!(arm_stem(i as u32,60,h+1).is_none());
            let mut raw=vec![0;60*h as usize];raw[1]=1;
            let r=decode(&raw,&palette,1,60,h as usize,60,0).unwrap();
            write_reference(&r,&palette,60,h,&root,&stem).unwrap();
            let path=root.join(format!("{stem}-source.png"));
            let image=crate::png_image::decode_rgba_bounded(&fs::read(path).unwrap(),512).unwrap();
            assert_eq!((image.width,image.height),(60,h as usize));
            assert_eq!(&image.pixels[..8],&[0,0,0,0,21,43,65,255]);
            let mut packed=vec![0;60*h as usize*2];packed[2]=1;
            write_runtime(&packed,60,h,120,1,0,0,&root,&stem).unwrap();
            let mask=crate::png_image::decode_rgba_bounded(&fs::read(root.join(format!("{stem}-runtime-coverage.png"))).unwrap(),512).unwrap();
            assert_eq!(&mask.pixels[..8],&[0,0,0,255,255,255,255,255]);
        }
        assert_eq!(stems.len(),17);
        assert!(arm_stem(17,60,51).is_none());
        assert_eq!(arm_stem(0,60,51).as_deref(),Some("s-36346b41726d6f7253686f705369676e2d61-60x51"));
        assert_eq!(arm_stem(16,60,51).as_deref(),Some("s-36346b41726d6f7253686f705369676e2d71-60x51"));
        for bad in [b"../x".as_slice(),b"C:drive",b"/absolute",b""] {assert!(arm_directory(bad).is_none());}
        assert!(arm_directory(b"test-abc123").unwrap().ends_with("session-test-abc123"));
        assert_eq!(fs::read_dir(&root).unwrap().count(),17*5);
        fs::remove_dir_all(root).unwrap();
    }
    #[test]
    fn original_nck_opaque_black_and_shadow_are_distinct() {
        let mut p=[0u8;768];p[3..6].copy_from_slice(&[21,45,67]);
        let stream=[1,0,0,2,0,0,1,1,3,0,0,2,1,2,0,0,0,1,0,1,0];
        let r=decode(&stream,&p,2,5,2,0,255).unwrap();
        assert_eq!(&r.rgba[..20],&[0,0,0,0,0,0,0,255,21,45,67,255,0,0,0,0,0,0,0,0]);
        assert_eq!(&r.coverage,[0,255,255,255,255,255,0,0,0,0].as_slice());
        assert_eq!(&r.shadow,[0,0,0,255,255,0,0,0,0,0].as_slice());
        assert!(decode(&stream[..5],&p,2,5,2,0,255).is_none());
    }
    #[test]
    fn raw_full_canvas_and_source_key() {
        let mut p=[0u8;768];p[3..6].copy_from_slice(&[1,2,3]);
        let r=decode(&[2,1,99,1,2,99],&p,1,2,2,3,2).unwrap();
        assert_eq!(r.coverage,vec![0,255,255,0]);
        assert_eq!(&r.rgba[4..8],&[1,2,3,255]);
        assert_eq!(r.shadow,vec![0;4]);
        let dir=std::env::temp_dir().join(format!("t5c-reference-test-{}",std::process::id()));
        write_reference(&r,&p,2,2,&dir,STEM).unwrap();
        let image=crate::png_image::decode_rgba_bounded(&fs::read(dir.join(format!("{STEM}-source.png"))).unwrap(),512).unwrap();
        assert_eq!(image.pixels,r.rgba);assert_eq!((image.width,image.height),(2,2));
        fs::remove_dir_all(dir).unwrap();
    }
}
