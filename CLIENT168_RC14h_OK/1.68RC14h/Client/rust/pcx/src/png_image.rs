//! Standard lossless PNG input. Retain straight RGBA for future GPU sprites;
//! only the compatibility background output is composited to RGB565/555.
use std::{io::Cursor, slice};
use crate::{channel, indexed::image_len, sprite_blend::disjoint};
const MAX_SIDE: usize = 4096;
const MAX_RGBA: usize = MAX_SIDE * MAX_SIDE * 4;
const MAX_FILE: usize = 64 * 1024 * 1024;

pub(crate) struct RgbaImage { pub width: usize, pub height: usize, pub pixels: Vec<u8> }

fn decode_rgba(bytes: &[u8]) -> Option<RgbaImage> {
    decode_rgba_bounded(bytes,MAX_SIDE)
}

pub(crate) fn decode_rgba_bounded(bytes: &[u8], max_side:usize) -> Option<RgbaImage> {
    if bytes.len() > MAX_FILE || max_side==0 || max_side>MAX_SIDE { return None; }
    let decoder_limit=if max_side==MAX_SIDE {96*1024*1024} else if max_side>512 {32*1024*1024} else {8*1024*1024};
    let mut decoder = png::Decoder::new_with_limits(Cursor::new(bytes), png::Limits { bytes: decoder_limit });
    decoder.set_transformations(png::Transformations::EXPAND | png::Transformations::STRIP_16);
    let mut reader = decoder.read_info().ok()?;
    let info = reader.info();
    let (width,height) = (info.width as usize, info.height as usize);
    if width == 0 || height == 0 || width > max_side || height > max_side
        || info.animation_control.is_some() { return None; }
    let size = reader.output_buffer_size();
    if size == 0 || size > MAX_RGBA { return None; }
    let mut raw = Vec::new();
    raw.try_reserve_exact(size).ok()?;
    raw.resize(size,0);
    let frame = reader.next_frame(&mut raw).ok()?;
    if frame.width as usize != width || frame.height as usize != height || frame.bit_depth != png::BitDepth::Eight { return None; }
    let sample = match frame.color_type {
        png::ColorType::Grayscale => 1,
        png::ColorType::GrayscaleAlpha => 2,
        png::ColorType::Rgb => 3,
        png::ColorType::Rgba => 4,
        png::ColorType::Indexed => return None,
    };
    if frame.buffer_size() != width.checked_mul(height)?.checked_mul(sample)? { return None; }
    reader.finish().ok()?;
    raw.truncate(frame.buffer_size());
    if sample == 4 { return Some(RgbaImage {width,height,pixels:raw}); }
    let mut pixels = Vec::new();
    pixels.try_reserve_exact(width*height*4).ok()?;
    for p in raw.chunks_exact(sample) {
        let rgba = match sample {
            1 => [p[0],p[0],p[0],255],
            2 => [p[0],p[0],p[0],p[1]],
            3 => [p[0],p[1],p[2],255],
            _ => return None,
        };
        pixels.extend_from_slice(&rgba);
    }
    Some(RgbaImage {width,height,pixels})
}

fn fit(image: &RgbaImage, output: &mut [u8], width: usize, height: usize, pitch: usize, masks: [u16;3]) -> Option<()> {
    if width == 0 || height == 0 || width > MAX_SIDE || height > MAX_SIDE
        || output.len() < image_len(width,height,pitch,2)? { return None; }
    let [red,green,blue] = masks;
    if red & green != 0 || red & blue != 0 || green & blue != 0 { return None; }
    let channels = [channel(red)?, channel(green)?, channel(blue)?];
    let (mut cw,mut ch) = (image.width,image.height);
    if image.width*height > image.height*width { cw = (image.height*width/height).max(1); }
    else { ch = (image.width*height/width).max(1); }
    let left = (image.width-cw)/2;
    let top = (image.height-ch)/2;
    for y in 0..height {
        let sy=top+(2*y+1)*ch/(2*height);
        for (x,pixel) in output[y*pitch..y*pitch+width*2].chunks_exact_mut(2).enumerate() {
            let sx=left+(2*x+1)*cw/(2*width);
            let p=&image.pixels[(sy*image.width+sx)*4..][..4];
            let alpha=u32::from(p[3]);
            let mut value=0u16;
            for (i,(down,up)) in channels.iter().enumerate() {
                let v=((u32::from(p[i])*alpha+127)/255) as u16;
                value |= (v >> down) << up;
            }
            pixel.copy_from_slice(&value.to_le_bytes());
        }
    }
    Some(())
}

#[no_mangle]
pub unsafe extern "C" fn t5c_png_fit_rgb16(
    input: *const u8, input_len: usize, output: *mut u8, output_len: usize,
    width: usize, height: usize, pitch: usize, red: u16, green: u16, blue: u16,
) -> i32 {
    if input.is_null() || output.is_null() || input_len == 0 || input_len > MAX_FILE
        || output_len > isize::MAX as usize
        || !disjoint(input as usize,input_len,output as usize,output_len) { return 0; }
    let Some(img)=decode_rgba(unsafe { slice::from_raw_parts(input,input_len) }) else { return 0 };
    let dst=unsafe { slice::from_raw_parts_mut(output,output_len) };
    i32::from(fit(&img,dst,width,height,pitch,[red,green,blue]).is_some())
}

#[cfg(test)]
mod tests {
    use super::*;
    fn encode(width:u32,height:u32, color:png::ColorType, depth:png::BitDepth, bytes:&[u8]) -> Vec<u8> {
        let mut png=Vec::new();
        {
            let mut enc=png::Encoder::new(&mut png,width,height);
            enc.set_color(color);
            enc.set_depth(depth);
            let mut w=enc.write_header().unwrap();
            w.write_image_data(bytes).unwrap();
        }
        png
    }
    #[test]
    fn straight_rgba_and_rgb565_alpha_and_row_padding() {
        let p=encode(2,2,png::ColorType::Rgba,png::BitDepth::Eight,&[
            255,0,0,255,0,255,0,255,0,0,255,0,255,255,255,128]);
        let img=decode_rgba(&p).unwrap();
        assert_eq!(img.pixels[11],0);
        let mut dst=[0xa6;12];
        assert!(fit(&img,&mut dst,2,2,6,[0xf800,0x07e0,0x001f]).is_some());
        assert_eq!(&dst,[0,248,224,7,0xa6,0xa6,0,0,16,132,0xa6,0xa6].as_slice());
        assert!(fit(&img,&mut dst,2,2,3,[0xf800,0x07e0,0x001f]).is_none());
    }
    #[test]
    fn rgb_gray_16bit_and_palette_to_rgba() {
        let rgb=encode(1,1,png::ColorType::Rgb,png::BitDepth::Eight,&[1,2,3]);
        assert_eq!(decode_rgba(&rgb).unwrap().pixels,[1,2,3,255]);
        let gray=encode(1,1,png::ColorType::GrayscaleAlpha,png::BitDepth::Sixteen,&[0x12,0xff,0x34,0xff]);
        assert_eq!(decode_rgba(&gray).unwrap().pixels,[0x12,0x12,0x12,0x34]);
        let mut data=Vec::new();
        {
            let mut enc=png::Encoder::new(&mut data,2,1);
            enc.set_color(png::ColorType::Indexed);
            enc.set_depth(png::BitDepth::Eight);
            enc.set_palette(vec![255,0,0,0,255,0]);
            enc.set_trns(vec![255,0]);
            let mut w=enc.write_header().unwrap();
            w.write_image_data(&[0,1]).unwrap();
        }
        assert_eq!(decode_rgba(&data).unwrap().pixels,[255,0,0,255,0,255,0,0]);
    }
    #[test]
    fn aspect_crop_and_malformed_limits() {
        let p=encode(4,1,png::ColorType::Rgb,png::BitDepth::Eight,&[
            255,0,0,0,255,0,0,0,255,255,255,255]);
        let img=decode_rgba(&p).unwrap();
        let mut dst=[0;2];
        assert!(fit(&img,&mut dst,1,1,2,[0xf800,0x07e0,0x001f]).is_some());
        assert_eq!(dst,[224,7]); // centered crop uses column 1
        assert!(decode_rgba(&p[..p.len()/2]).is_none());
        assert!(decode_rgba(b"not png").is_none());
        let big=encode(4097,1,png::ColorType::Grayscale,png::BitDepth::Eight,&vec![0;4097]);
        assert!(decode_rgba(&big).is_none());
    }
}
