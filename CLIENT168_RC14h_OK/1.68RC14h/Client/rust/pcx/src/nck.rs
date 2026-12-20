//! Decoder for the legacy no-color-key (NCK) indexed sprite stream.
use std::{mem::MaybeUninit, slice};

#[derive(Clone, Copy)]
pub(super) enum Run<'a> {
    Pixels(&'a [u8]),
    Shadow(usize),
}

impl Run<'_> {
    pub(super) fn len(self) -> usize {
        match self {
            Self::Pixels(pixels) => pixels.len(),
            Self::Shadow(len) => len,
        }
    }
}

// The cached expansion treats x as a signed WORD; the historical
// direct renderer treats the same bytes as unsigned. Keep the raw value
// so each consumer can apply its original convention.
pub(super) fn read_chunk(data: &[u8]) -> Option<(u16, Run<'_>, u8, &[u8])> {
    let (header, tail) = data.split_at_checked(5)?;
    let x = u16::from_le_bytes([header[0], header[1]]);
    let count = usize::from(header[2]) * 4 + usize::from(header[3]);
    let (run, tail) = match header[4] {
        0 => {
            let (pixels, tail) = tail.split_at_checked(count)?;
            (Run::Pixels(pixels), tail)
        }
        1 => (Run::Shadow(count), tail),
        _ => return None,
    };
    let (&next, tail) = tail.split_first()?;
    if next > 2 {
        return None;
    }
    Some((x, run, next, tail))
}

// Historical NCK expansion uses absolute signed x and accepts a next-line
// flag on the final row as an end.
fn visit<'a>(
    mut data: &'a [u8],
    stride: usize,
    height: usize,
    mut run: impl FnMut(usize, usize, Run<'a>),
) -> Option<()> {
    let mut y = 0;
    loop {
        let (x, chunk, next, tail) = read_chunk(data)?;
        let count = chunk.len();
        // Empty runs and one-pixel shadows perform no writes in the original.
        if count != 0 && !matches!(chunk, Run::Shadow(1)) {
            let x = usize::try_from(x as i16).ok()?;
            if x.checked_add(count)? > stride {
                return None;
            }
            run(x, y, chunk);
        }
        data = tail;
        match next {
            0 => return Some(()),
            1 => {}
            2 => {
                y += 1;
                if y == height {
                    return Some(());
                }
            }
            _ => return None,
        }
    }
}

fn unpack(
    data: &[u8],
    output: &mut [MaybeUninit<u8>],
    width: usize,
    height: usize,
    transparent: u8,
) -> Option<()> {
    let stride = width.checked_add(3)? & !3;
    let size = stride.checked_mul(height)?;
    if width == 0 || height == 0 || size > output.len() {
        return None;
    }
    // Validate before writing: an invalid stream leaves the destination intact.
    visit(data, stride, height, |_, _, _| {})?;
    let output = &mut output[..size];
    output.fill(MaybeUninit::new(transparent));
    visit(data, stride, height, |x, y, chunk| {
        let row = &mut output[y * stride + x..y * stride + x + chunk.len()];
        match chunk {
            Run::Pixels(pixels) => {
                for (dest, &index) in row.iter_mut().zip(pixels) {
                    dest.write(index);
                }
            }
            Run::Shadow(_) => {
                // In the cached indexed expansion, paint palette index zero
                // for alternating source pixels. The direct-draw path uses
                // destination geometry instead (see nck_draw).
                let start = if (x + y) % 2 == 0 { 1 } else { 0 };
                for dest in row.iter_mut().skip(start).step_by(2) {
                    dest.write(0);
                }
            }
        }
    })
}

/// Expand an NCK sprite into 8-bit indices with four-byte row alignment.
///
/// # Safety
/// The caller must supply valid disjoint memory ranges. The input is initialized,
/// but the output can be uninitialized. Both ranges must stay valid for the call.
/// On success all aligned rows are initialized; on failure no bytes are written.
#[no_mangle]
pub unsafe extern "C" fn t5c_nck_unpack_indexed(
    data: *const u8,
    data_len: usize,
    output: *mut u8,
    output_len: usize,
    width: usize,
    height: usize,
    transparent: u8,
) -> i32 {
    if data.is_null() || output.is_null()
        || data_len > isize::MAX as usize || output_len > isize::MAX as usize
    {
        return 0;
    }
    let data = unsafe { slice::from_raw_parts(data, data_len) };
    let output = unsafe { slice::from_raw_parts_mut(output.cast::<MaybeUninit<u8>>(), output_len) };
    i32::from(unpack(data, output, width, height, transparent).is_some())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn decode(data: &[u8], w: usize, h: usize, output: &mut [u8]) -> bool {
        unsafe {
            t5c_nck_unpack_indexed(data.as_ptr(), data.len(), output.as_mut_ptr(), output.len(),
                w, h, 99) == 1
        }
    }

    #[test]
    fn mixed_chunks_shadow_parity_transparency_and_padding() {
        let data = [
            1, 0, 0, 2, 0, 10, 11, 1, // row 0 indices
            3, 0, 1, 0, 1, 2, // shadow, x = 3..6, aligned padding included
            0, 0, 1, 1, 1, 1, // row 1 shadow, x = 0..4
            5, 0, 0, 1, 1, 1, // single-pixel shadow is a no-op
            5, 0, 0, 1, 0, 22, 0, // index with explicit end
        ];
        let mut output = [0xaa; 18];
        assert!(decode(&data, 6, 2, &mut output));
        assert_eq!(output, [99, 10, 11, 0, 99, 0, 99, 99,
                            0, 99, 0, 99, 0, 22, 99, 99, 0xaa, 0xaa]);
    }

    #[test]
    fn final_row_advance_empty_run_and_trailing_bytes() {
        let mut output = [0xaa; 8];
        let data = [255, 255, 0, 0, 0, 2, 0, 0, 0, 1, 0, 7, 2, 0xff];
        assert!(decode(&data, 3, 2, &mut output));
        assert_eq!(output, [99, 99, 99, 99, 7, 99, 99, 99]);
    }

    #[test]
    fn malformed_streams_do_not_write() {
        let valid = [0, 0, 0, 2, 0, 7, 8, 1, 0, 0, 0, 1, 0, 9, 0];
        let invalid: &[&[u8]] = &[
            &[255, 255, 0, 1, 0, 7, 0], // negative x
            &[3, 0, 0, 2, 0, 7, 8, 0], // span exceeds stride
            &[0, 0, 0, 1, 9, 0], // unknown chunk kind
            &[0, 0, 0, 1, 0, 7, 9], // unknown continuation
            &[0, 0, 0, 1, 0, 7, 2], // missing more rows
        ];
        for data in invalid.iter().copied().chain((0..valid.len()).map(|n| &valid[..n])) {
            let mut output = [0xaa; 8];
            assert!(!decode(data, 4, 2, &mut output), "{data:?}");
            assert_eq!(output, [0xaa; 8]);
        }
        let mut output = [0xaa; 7];
        assert!(!decode(&valid, 4, 2, &mut output));
        assert!(!decode(&valid, 0, 2, &mut output));
        assert!(!decode(&valid, usize::MAX, 2, &mut output));
        assert_eq!(output, [0xaa; 7]);
    }

    #[test]
    fn differential_legacy_expansion_many_synthetic_sprites() {
        // Independent, straightforward reference of the C++ expansion.
        for width in 1..=33 {
            let stride = (width + 3) & !3;
            for height in 1..=17 {
                let mut expected = vec![99; stride * height];
                let mut packed = Vec::new();
                for y in 0..height {
                    let x = (width * 7 + y * 3) % stride;
                    let len = stride - x;
                    let shadow = (width + y) % 3 == 0;
                    packed.extend_from_slice(&(x as u16).to_le_bytes());
                    packed.extend_from_slice(&[(len / 4) as u8, (len % 4) as u8, u8::from(shadow)]);
                    for i in 0..len {
                        if !shadow {
                            let index = (x * 19 + y * 13 + i) as u8;
                            packed.push(index);
                            expected[y * stride + x + i] = index;
                        } else if len > 1 && (i + x) % 2 != y % 2 {
                            expected[y * stride + x + i] = 0;
                        }
                    }
                    packed.push(if y + 1 == height { 0 } else { 2 });
                }
                let mut output = vec![0xaa; stride * height];
                assert!(decode(&packed, width, height, &mut output));
                assert_eq!(output, expected);
            }
        }
    }
}
