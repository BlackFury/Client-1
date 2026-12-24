//! Opt-in, fixed-target diagnostic. Never reconstruct artwork from the framebuffer.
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
fn write_reference(r:&Reference,palette:&[u8],w:u32,h:u32,dir:&Path)->Option<()> {
    fs::create_dir_all(dir).ok()?;
    png_file(&dir.join(format!("{STEM}-source.png")),w,h,&r.rgba,png::ColorType::Rgba)?;
    png_file(&dir.join(format!("{STEM}-source-coverage.png")),w,h,&r.coverage,png::ColorType::Grayscale)?;
    png_file(&dir.join(format!("{STEM}-shadow-coverage.png")),w,h,&r.shadow,png::ColorType::Grayscale)?;
    fs::write(dir.join(format!("{STEM}-palette.rgb")),palette).ok()?;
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
    i32::from(write_reference(&r,p,w,h,Path::new("T5C-reference")).is_some())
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
    let mut mask=vec![0;w as usize*h as usize];
    for y in 0..h as usize {for x in 0..w as usize {
        let i=y*pitch as usize+x*2;
        let v=u16::from_le_bytes([b[i],b[i+1]]) as u32;
        mask[y*w as usize+x]=if keyed!=0 && v>=low && v<=high {0}else{255};
    }}
    let dir=Path::new("T5C-reference");
    if fs::create_dir_all(dir).is_err(){return 0;}
    i32::from(png_file(&dir.join(format!("{STEM}-runtime-coverage.png")),w,h,&mask,png::ColorType::Grayscale).is_some())
}

#[cfg(test)]
mod tests {
    use super::*;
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
        write_reference(&r,&p,2,2,&dir).unwrap();
        let image=crate::png_image::decode_rgba_bounded(&fs::read(dir.join(format!("{STEM}-source.png"))).unwrap(),512).unwrap();
        assert_eq!(image.pixels,r.rgba);assert_eq!((image.width,image.height),(2,2));
        fs::remove_dir_all(dir).unwrap();
    }
}
