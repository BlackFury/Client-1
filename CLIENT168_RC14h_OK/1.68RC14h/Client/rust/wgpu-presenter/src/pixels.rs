// The compatibility renderer receives the completed packed DirectDraw frame.
// This conversion deliberately knows nothing about Win32 or GPU APIs.
pub const MAX_SIDE: u32 = 8192;

#[derive(Clone, Copy)]
pub struct PackedFormat {
    pub bits: u32,
    pub red: u32,
    pub green: u32,
    pub blue: u32,
}

struct Channel {
    mask: u32,
    shift: u32,
    lut: [u8; 256],
}

impl Channel {
    fn new(mask: u32, bits: u32) -> Option<Self> {
        if mask == 0 || (bits < 32 && mask >> bits != 0) {
            return None;
        }
        let shift = mask.trailing_zeros();
        let max = mask >> shift;
        // The legacy formats have contiguous channels of at most eight bits.
        if max > 255 || (max & (max + 1)) != 0 {
            return None;
        }
        let mut lut = [0; 256];
        for v in 0..=max {
            lut[v as usize] = ((v * 255 + max / 2) / max) as u8;
        }
        Some(Self { mask, shift, lut })
    }

    fn value(&self, packed: u32) -> u8 {
        self.lut[((packed & self.mask) >> self.shift) as usize]
    }
}

pub fn required_bytes(width: u32, height: u32, pitch: usize, bits: u32) -> Option<usize> {
    if width == 0 || height == 0 || width > MAX_SIDE || height > MAX_SIDE ||
        !matches!(bits, 16 | 32) {
        return None;
    }
    let row = (width as usize).checked_mul((bits / 8) as usize)?;
    if pitch < row {
        return None;
    }
    let needed = (height as usize - 1).checked_mul(pitch)?.checked_add(row)?;
    if needed > isize::MAX as usize {
        return None;
    }
    Some(needed)
}

pub fn convert(
    input: &[u8], width: u32, height: u32, pitch: usize,
    fmt: PackedFormat, output: &mut Vec<u8>,
) -> Result<(), &'static str> {
    let needed = required_bytes(width, height, pitch, fmt.bits).ok_or("invalid frame geometry")?;
    if input.len() < needed {
        return Err("truncated frame");
    }
    if fmt.red & fmt.green != 0 || fmt.red & fmt.blue != 0 || fmt.green & fmt.blue != 0 {
        return Err("overlapping color masks");
    }
    let red = Channel::new(fmt.red, fmt.bits).ok_or("unsupported red mask")?;
    let green = Channel::new(fmt.green, fmt.bits).ok_or("unsupported green mask")?;
    let blue = Channel::new(fmt.blue, fmt.bits).ok_or("unsupported blue mask")?;
    let row_bytes = (width as usize) * (fmt.bits / 8) as usize;
    let out_row = (width as usize) * 4;
    let out_size = out_row.checked_mul(height as usize).ok_or("output size overflow")?;
    output.resize(out_size, 0);
    for y in 0..height as usize {
        let row = &input[y * pitch..y * pitch + row_bytes];
        let dest = &mut output[y * out_row..(y + 1) * out_row];
        if fmt.bits == 16 {
            for (p, dst) in row.chunks_exact(2).zip(dest.chunks_exact_mut(4)) {
                let v = u16::from_le_bytes([p[0], p[1]]) as u32;
                dst.copy_from_slice(&[red.value(v), green.value(v), blue.value(v), 255]);
            }
        } else {
            for (p, dst) in row.chunks_exact(4).zip(dest.chunks_exact_mut(4)) {
                let v = u32::from_le_bytes([p[0], p[1], p[2], p[3]]);
                dst.copy_from_slice(&[red.value(v), green.value(v), blue.value(v), 255]);
            }
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    const RGB565: PackedFormat = PackedFormat { bits: 16, red: 0xf800, green: 0x07e0, blue: 0x001f };

    #[test]
    fn converts_padded_rgb565_rows() {
        let input = [0x00,0xf8, 0xe0,0x07, 0xaa,0xbb, 0x1f,0x00, 0xff,0xff];
        let mut out = vec![];
        convert(&input, 2, 2, 6, RGB565, &mut out).unwrap();
        assert_eq!(out, [255,0,0,255, 0,255,0,255, 0,0,255,255, 255,255,255,255]);
    }

    #[test]
    fn converts_555_and_32bit_with_actual_masks() {
        let mut out = vec![];
        let f = PackedFormat { bits:16, red:0x7c00, green:0x03e0, blue:0x001f };
        convert(&[0x00,0x7c, 0x10,0x00], 2, 1, 4, f, &mut out).unwrap();
        assert_eq!(out, [255,0,0,255, 0,0,132,255]);
        let f = PackedFormat {bits:32, red:0x00ff0000, green:0x0000ff00, blue:0x000000ff};
        convert(&[12,34,56,0], 1, 1, 4, f, &mut out).unwrap();
        assert_eq!(out, [56,34,12,255]);
    }

    #[test]
    fn invalid_geometry_and_masks_never_read_past_input() {
        let mut out = vec![];
        assert!(convert(&[0;7], 2,2,4,RGB565,&mut out).is_err());
        assert!(required_bytes(2,2,3,16).is_none());
        assert!(required_bytes(2,2,usize::MAX,16).is_none());
        assert!(required_bytes(0,1,1,16).is_none());
        assert!(required_bytes(MAX_SIDE + 1,1,32,16).is_none());
        let overlap = PackedFormat {green:0xf800,..RGB565};
        assert!(convert(&[0;2],1,1,2,overlap,&mut out).is_err());
        let noncontiguous = PackedFormat {red:0x5000,..RGB565};
        assert!(convert(&[0;2],1,1,2,noncontiguous,&mut out).is_err());
    }
}
