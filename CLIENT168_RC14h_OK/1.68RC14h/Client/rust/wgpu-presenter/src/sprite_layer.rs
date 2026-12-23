// Final-layer static sprites: bounded raw RGB565 input and explicit RGBA alpha.
// Keep the original frame's RGB565 expansion, including its rounding.
use crate::pixels::{self, PackedFormat};

pub const MAX_SPRITE_SIDE: u32 = 512;
const RGB565: PackedFormat = PackedFormat { bits: 16, red: 0xf800, green: 0x07e0, blue: 0x001f };

pub fn required_bytes(w: u32, h: u32, pitch: usize) -> Option<usize> {
    if w > MAX_SPRITE_SIDE || h > MAX_SPRITE_SIDE { return None; }
    pixels::required_bytes(w, h, pitch, 16)
}

// Keep exact packed bytes in the slot cache; skip row padding (which may
// contain arbitrary data). No expansion, color-key conversion or swizzle.
pub fn copy_packed(input:&[u8],w:u32,h:u32,pitch:usize,packed:&mut Vec<u8>)->Result<(),&'static str> {
    let n=required_bytes(w,h,pitch).ok_or("invalid packed sprite geometry")?;
    if input.len()<n { return Err("truncated packed sprite"); }
    let row=w as usize*2;
    packed.resize(row*h as usize,0);
    for y in 0..h as usize {
        packed[y*row..(y+1)*row].copy_from_slice(&input[y*pitch..y*pitch+row]);
    }
    Ok(())
}

pub fn rgba_required_bytes(w:u32,h:u32,pitch:usize)->Option<usize> {
    if w>MAX_SPRITE_SIDE || h>MAX_SPRITE_SIDE { return None; }
    pixels::required_bytes(w,h,pitch,32)
}

// Straight RGBA8 from PNG, preserving every channel and alpha byte.
pub fn copy_rgba(input:&[u8],w:u32,h:u32,pitch:usize,rgba:&mut Vec<u8>)->Result<(),&'static str> {
    let n=rgba_required_bytes(w,h,pitch).ok_or("invalid RGBA sprite geometry")?;
    if input.len()<n { return Err("truncated RGBA sprite"); }
    let row=w as usize*4;
    rgba.resize(row*h as usize,0);
    for y in 0..h as usize {
        rgba[y*row..(y+1)*row].copy_from_slice(&input[y*pitch..y*pitch+row]);
    }
    Ok(())
}

pub fn convert_sprite(input: &[u8], w: u32, h: u32, pitch: usize,
                      key: Option<(u32,u32)>, rgba: &mut Vec<u8>) -> Result<(), &'static str> {
    let n = required_bytes(w,h,pitch).ok_or("invalid sprite geometry")?;
    if input.len() < n { return Err("truncated sprite"); }
    pixels::convert(input,w,h,pitch,RGB565,rgba)?;
    if let Some((lo,hi)) = key {
        for y in 0..h as usize {
            for x in 0..w as usize {
                let i = y * pitch + x * 2;
                let v = u16::from_le_bytes([input[i],input[i+1]]) as u32;
                if v >= lo && v <= hi { rgba[(y*w as usize+x)*4+3] = 0; }
            }
        }
    }
    Ok(())
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Placement {
    pub origin: [i32;2],
    pub frame: [i32;2],
    pub bounds: [i32;4], // clipped, half-open logical rectangle
}

impl Placement {
    pub fn new(frame: [u32;2], image: [u32;2], origin: [i32;2], clip: [i32;4]) -> Option<Self> {
        if frame.iter().any(|&v| v == 0 || v > pixels::MAX_SIDE) ||
            image.iter().any(|&v| v == 0 || v > MAX_SPRITE_SIDE) ||
            clip[0] < 0 || clip[1] < 0 || clip[2] > frame[0] as i32 || clip[3] > frame[1] as i32 ||
            clip[0] >= clip[2] || clip[1] >= clip[3] { return None; }
        let bounds = [
            origin[0].max(clip[0]), origin[1].max(clip[1]),
            origin[0].checked_add(image[0] as i32)?.min(clip[2]),
            origin[1].checked_add(image[1] as i32)?.min(clip[3]),
        ];
        if bounds[0] >= bounds[2] || bounds[1] >= bounds[3] { return None; }
        Some(Self { origin, frame: [frame[0] as i32,frame[1] as i32], bounds })
    }

    pub fn translated(self,image:[u32;2],delta:[i32;2])->Option<Self> {
        let origin=[self.origin[0].checked_add(delta[0])?,self.origin[1].checked_add(delta[1])?];
        Self::new([self.frame[0] as u32,self.frame[1] as u32],image,origin,
            [0,0,self.frame[0],self.frame[1]])
    }

    pub fn uniform(self) -> [u8;32] {
        let v = [self.origin[0],self.origin[1],self.frame[0],self.frame[1],
                 self.bounds[0],self.bounds[1],self.bounds[2],self.bounds[3]];
        let mut bytes=[0;32];
        for (i,x) in v.iter().enumerate() { bytes[i*4..i*4+4].copy_from_slice(&x.to_le_bytes()); }
        bytes
    }

    // The integer shader consumes the actual 32-bit legacy key range.
    // Key comparison happens before channel expansion and sRGB decoding.
    pub fn packed_uniform(self,key:Option<(u32,u32)>) -> [u8;48] {
        let mut bytes=[0;48];
        bytes[..32].copy_from_slice(&self.uniform());
        if let Some((lo,hi))=key {
            bytes[32..36].copy_from_slice(&lo.to_le_bytes());
            bytes[36..40].copy_from_slice(&hi.to_le_bytes());
            bytes[40..44].copy_from_slice(&1u32.to_le_bytes());
        }
        bytes
    }

    // Conservative scissor around the logically clipped sprite. The shader
    // uses the same sampling coordinate as the frame for exact fractional scaling.
    pub fn scissor(self, output: [u32;2]) -> [u32;4] {
        let floor = |v:i32,axis:usize| (v as u64*output[axis] as u64/self.frame[axis] as u64) as u32;
        let ceil = |v:i32,axis:usize| ((v as u64*output[axis] as u64+self.frame[axis] as u64-1)/self.frame[axis] as u64) as u32;
        let x=floor(self.bounds[0],0); let y=floor(self.bounds[1],1);
        [x,y,ceil(self.bounds[2],0)-x,ceil(self.bounds[3],1)-y]
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn color_key_preserves_exact_frame_colors_and_padded_rows() {
        let input=[0x00,0xf8,0xe0,0x07,0xaa,0xbb,0x1f,0x00,0xff,0xff];
        let mut rgba=Vec::new();
        convert_sprite(&input,2,2,6,Some((0x001f,0x07e0)),&mut rgba).unwrap();
        assert_eq!(rgba,[255,0,0,255,0,255,0,0,0,0,255,0,255,255,255,255]);
        convert_sprite(&input,2,2,6,None,&mut rgba).unwrap();
        assert_eq!(rgba,[255,0,0,255,0,255,0,255,0,0,255,255,255,255,255,255]);
        // The legacy blitter compares a 16-bit pixel to the 32-bit key range.
        convert_sprite(&input,2,2,6,Some((0xffffffff,0xffffffff)),&mut rgba).unwrap();
        assert!(rgba.chunks_exact(4).all(|p| p[3]==255));
        assert!(convert_sprite(&input[..9],2,2,6,None,&mut rgba).is_err());
        assert!(required_bytes(513,1,1026).is_none());
    }
    #[test]
    fn packed_rows_and_key_uniform_are_exact() {
        let mut output=Vec::new();
        let pixels=[0x00,0xf8,0xe0,0x07,0xcd,0xab,0x1f,0x00,0xff,0xff];
        copy_packed(&pixels,2,2,6,&mut output).unwrap();
        assert_eq!(output,[0x00,0xf8,0xe0,0x07,0x1f,0x00,0xff,0xff]);
        assert!(copy_packed(&pixels[..9],2,2,6,&mut output).is_err());
        assert!(copy_packed(&pixels,513,1,1026,&mut output).is_err());
        let p=Placement::new([2,2],[2,2],[0,0],[0,0,2,2]).unwrap();
        let u=p.packed_uniform(Some((0x1234,0xffffffff)));
        assert_eq!(&u[..32],&p.uniform());
        assert_eq!(&u[32..],&[0x34,0x12,0,0,255,255,255,255,1,0,0,0,0,0,0,0]);
        assert_eq!(&p.packed_uniform(None)[32..],&[0;16]);
    }
    #[test]
    fn native_rgba_keeps_full_color_and_alpha_with_padded_rows() {
        let input=[13,27,42,128,255,1,2,0,0xaa,0xbb,5,7,9,255,129,130,131,1];
        let mut output=Vec::new();
        copy_rgba(&input,2,2,10,&mut output).unwrap();
        assert_eq!(output,[13,27,42,128,255,1,2,0,5,7,9,255,129,130,131,1]);
        assert!(copy_rgba(&input[..17],2,2,10,&mut output).is_err());
        assert!(rgba_required_bytes(513,1,513*4).is_none());
        assert!(rgba_required_bytes(2,2,7).is_none());
    }
    #[test]
    fn retained_cursor_reclips_without_changing_frame_or_sprite() {
        let p=Placement::new([100,80],[16,20],[-5,4],[0,0,100,80]).unwrap();
        let q=p.translated([16,20],[10,70]).unwrap();
        assert_eq!(q.origin,[5,74]);
        assert_eq!(q.bounds,[5,74,21,80]);
        assert_eq!(q.translated([16,20],[-10,-70]),Some(p));
        assert!(p.translated([16,20],[1000,0]).is_none());
        assert!(p.translated([16,20],[i32::MIN,0]).is_none());
    }
    #[test]
    fn clip_edges_and_fractional_scaling() {
        let p=Placement::new([10,8],[4,3],[-2,6],[0,0,10,8]).unwrap();
        assert_eq!(p.bounds,[0,6,2,8]);
        assert_eq!(p.scissor([15,12]),[0,9,3,3]);
        let p=Placement::new([10,8],[4,3],[8,-1],[0,0,10,8]).unwrap();
        assert_eq!(p.bounds,[8,0,10,2]);
        assert_eq!(p.scissor([13,9]),[10,0,3,3]);
        assert_eq!(p.uniform()[0..4],8i32.to_le_bytes());
        assert!(Placement::new([10,8],[4,3],[10,0],[0,0,10,8]).is_none());
        assert!(Placement::new([10,8],[4,3],[i32::MAX,0],[0,0,10,8]).is_none());
        assert!(Placement::new([10,8],[4,3],[0,0],[0,0,11,8]).is_none());
    }
}
