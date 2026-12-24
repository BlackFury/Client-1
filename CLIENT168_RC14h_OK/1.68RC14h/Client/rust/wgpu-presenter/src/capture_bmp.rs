// Screen capture from the fully composed GPU color attachment; no dependency
// on the historical RGB565 work surfaces or the Windows compositor.
use std::{fs::OpenOptions, io::{self,Write}, path::{Path,PathBuf}};

fn header(w:u32,h:u32,row:u32)->[u8;54] {
    let mut b=[0u8;54];
    b[..2].copy_from_slice(b"BM");
    b[2..6].copy_from_slice(&(54+row*h).to_le_bytes());
    b[10..14].copy_from_slice(&54u32.to_le_bytes());
    b[14..18].copy_from_slice(&40u32.to_le_bytes());
    b[18..22].copy_from_slice(&w.to_le_bytes());
    // Negative height: top-down (same coordinate space as GPU).
    b[22..26].copy_from_slice(&(-(h as i32)).to_le_bytes());
    b[26..28].copy_from_slice(&1u16.to_le_bytes());
    b[28..30].copy_from_slice(&24u16.to_le_bytes());
    b[34..38].copy_from_slice(&(row*h).to_le_bytes());
    b
}
fn write_bmp(mut output:impl Write,pixels:&[u8],w:u32,h:u32,pitch:u32,bgra:bool)->io::Result<()> {
    if w==0 || h==0 || w>8192 || h>8192 || pitch<w*4 ||
        pixels.len()<pitch as usize*h as usize {
        return Err(io::Error::new(io::ErrorKind::InvalidInput,"invalid capture geometry"));
    }
    let stride=(w*3+3)&!3;
    output.write_all(&header(w,h,stride))?;
    let mut row=vec![0u8;stride as usize];
    for y in 0..h as usize {
        let start=y*pitch as usize;
        for (src,dst) in pixels[start..start+w as usize*4].chunks_exact(4).zip(row.chunks_exact_mut(3)) {
            if bgra { dst.copy_from_slice(&src[..3]); } else { dst.copy_from_slice(&[src[2],src[1],src[0]]); }
        }
        output.write_all(&row)?;
    }
    output.flush()
}
pub fn save(dir:&Path,pixels:&[u8],w:u32,h:u32,pitch:u32,bgra:bool)->io::Result<PathBuf> {
    for id in 1..=999_999 {
        let path=dir.join(format!("img{id:03}.bmp"));
        let mut file=match OpenOptions::new().write(true).create_new(true).open(&path) {
            Ok(f)=>f,
            Err(e) if e.kind()==io::ErrorKind::AlreadyExists=>continue,
            Err(e)=>return Err(e),
        };
        let result=write_bmp(&mut file,pixels,w,h,pitch,bgra);
        drop(file);
        if let Err(e)=result { let _=std::fs::remove_file(&path);return Err(e); }
        return Ok(path);
    }
    Err(io::Error::new(io::ErrorKind::AlreadyExists,"screenshot numbering exhausted"))
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn bmp_top_down_colors_and_padding() {
        let mut data=[9u8;16];
        data[..4].copy_from_slice(&[255,20,10,255]);
        data[8..12].copy_from_slice(&[5,15,250,255]);
        let mut bmp=Vec::new();
        write_bmp(&mut bmp,&data,1,2,8,false).unwrap();
        assert_eq!(&bmp[..2],b"BM");
        assert_eq!(i32::from_le_bytes(bmp[22..26].try_into().unwrap()),-2);
        assert_eq!(&bmp[54..],&[10,20,255,0,250,15,5,0]);
        let mut bgra=Vec::new();
        write_bmp(&mut bgra,&data,1,2,8,true).unwrap();
        assert_eq!(&bgra[54..],&[255,20,10,0,5,15,250,0]);
        assert!(write_bmp(Vec::new(),&data,3,2,8,false).is_err());
    }
}
