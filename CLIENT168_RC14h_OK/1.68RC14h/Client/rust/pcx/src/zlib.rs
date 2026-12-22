//! RFC1950 zlib/DEFLATE decoding using a pure Rust backend.
use miniz_oxide::inflate::{decompress_slice_iter_to_slice, TINFLStatus};
use std::mem::{align_of, size_of};
use std::ptr;
use std::slice;

const OK: i32 = 0;
const DATA_ERROR: i32 = -3;
const BUF_ERROR: i32 = -5;

pub(crate) fn inflate(input: &[u8], output: &mut [u8]) -> Result<usize, i32> {
    // Match historical uncompress(): accept a complete zlib stream (including
    // checksum), allow trailing padding and do not require exact output capacity.
    // Decode directly into the caller's bounded buffer, no unbounded Vec growth.
    match decompress_slice_iter_to_slice(output, std::iter::once(input), true, false) {
        Ok(n) => Ok(n),
        Err(TINFLStatus::HasMoreOutput) => Err(BUF_ERROR),
        Err(_) => Err(DATA_ERROR),
    }
}

fn range(address: usize, len: usize) -> Option<(usize, usize)> {
    if len > isize::MAX as usize || (len != 0 && address == 0) {
        return None;
    }
    Some((address, address.checked_add(len)?))
}

fn overlaps(a: (usize, usize), b: (usize, usize)) -> bool {
    a.0 != a.1 && b.0 != b.1 && a.0 < b.1 && b.0 < a.1
}

/// Writes the exact output length on success. The caller must supply valid,
/// disjoint input, output and length buffers. Malformed/short streams are
/// rejected, the output is cleared, and no bytes outside capacity are touched.
#[no_mangle]
pub unsafe extern "C" fn t5c_zlib_inflate(
    source: *const u8,
    source_len: usize,
    dest: *mut u8,
    capacity: usize,
    written: *mut usize,
) -> i32 {
    let (Some(src), Some(dst), Some(count)) = (
        range(source as usize, source_len),
        range(dest as usize, capacity),
        range(written as usize, size_of::<usize>()),
    ) else {
        return DATA_ERROR;
    };
    if written as usize % align_of::<usize>() != 0
        || overlaps(src, dst) || overlaps(src, count) || overlaps(dst, count)
    {
        return DATA_ERROR;
    }
    unsafe { written.write(0) };
    let input = if source_len == 0 { &[][..] } else {
        unsafe { slice::from_raw_parts(source, source_len) }
    };
    // C++ may hand over uninitialized new[] storage.
    let mut empty = [];
    let output = if capacity == 0 { &mut empty[..] } else {
        unsafe {
            ptr::write_bytes(dest, 0, capacity);
            slice::from_raw_parts_mut(dest, capacity)
        }
    };
    match inflate(input, output) {
        Ok(len) => {
            unsafe { written.write(len) };
            OK
        }
        Err(code) => {
            output.fill(0);
            code
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use miniz_oxide::deflate::compress_to_vec_zlib;

    #[test]
    fn legacy_streams_exact_capacity_and_trailing_padding() {
        let data: Vec<u8> = (0..400_123).map(|i| (i % 251) as u8).collect();
        for level in [0, 1, 6, 9] {
            let mut packed = compress_to_vec_zlib(&data, level);
            let mut out = vec![0; data.len()];
            assert_eq!(inflate(&packed, &mut out), Ok(data.len()));
            assert_eq!(out, data);
            packed.extend([0xab, 0xcd, 0]);
            out.resize(data.len() + 5, 0);
            assert_eq!(inflate(&packed, &mut out), Ok(data.len()));
            assert_eq!(&out[..data.len()], data.as_slice());
        }
    }

    #[test]
    fn rejects_bad_checksum_truncated_header_and_small_buffer() {
        let data = b"legacy archive test legacy archive test";
        let mut packed = compress_to_vec_zlib(data, 6);
        let mut out = [0; 128];
        assert_eq!(inflate(&packed[..packed.len() - 2], &mut out), Err(DATA_ERROR));
        assert_eq!(inflate(&packed[..1], &mut out), Err(DATA_ERROR));
        assert_eq!(inflate(&packed, &mut out[..8]), Err(BUF_ERROR));
        let end = packed.len() - 1;
        packed[end] ^= 0x80;
        assert_eq!(inflate(&packed, &mut out), Err(DATA_ERROR));
    }

    #[test]
    fn ffi_bounds_and_zero_length() {
        let data = b"test";
        let packed = compress_to_vec_zlib(data, 6);
        let mut out = [0xAB; 8];
        let mut size = 99;
        unsafe {
            assert_eq!(t5c_zlib_inflate(packed.as_ptr(), packed.len(),
                out.as_mut_ptr(), 4, &mut size), OK);
            assert_eq!(size, 4);
            assert_eq!(&out[..4], data);
            assert_eq!(&out[4..], &[0xAB; 4]);
            assert_eq!(t5c_zlib_inflate(packed.as_ptr(), packed.len(),
                out.as_mut_ptr(), 3, &mut size), BUF_ERROR);
            assert_eq!(size, 0);
            assert_eq!(&out[..3], &[0; 3]);
            assert_eq!(t5c_zlib_inflate(out.as_ptr(), 4,
                out.as_mut_ptr(), 4, &mut size), DATA_ERROR);
            let empty = compress_to_vec_zlib(b"", 6);
            assert_eq!(t5c_zlib_inflate(empty.as_ptr(), empty.len(),
                out.as_mut_ptr(), 1, &mut size), OK);
            assert_eq!(size, 0);
        }
    }
}
