// Ogg Vorbis source for the native client. Decode one packet at a time;
// compressed bytes are kept immutable and shared across exact loop resets.
// All PCM offsets are byte offsets, aligned to complete channel frames.
use lewton::inside_ogg::OggStreamReader;
use std::{io::Cursor, slice, sync::Arc};

const MAX_COMPRESSED: usize = 32 * 1024 * 1024;
const MAX_PCM: u64 = 512 * 1024 * 1024;
const MAX_PACKET: usize = 4 * 1024 * 1024;

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct VorbisInfo {
    pub sample_rate: u32,
    pub channels: u32,
    pub pcm_bytes: u32,
}

type Reader = OggStreamReader<Cursor<Arc<[u8]>>>;

fn crc_table() -> [u32; 256] {
    let mut table = [0; 256];
    for (n, out) in table.iter_mut().enumerate() {
        let mut r = (n as u32) << 24;
        for _ in 0..8 {
            r = if r & 0x8000_0000 != 0 { (r << 1) ^ 0x04c1_1db7 } else { r << 1 };
        }
        *out = r;
    }
    table
}

// This client deliberately supports a single logical Vorbis stream only.
// Validate all Ogg page boundaries, sequence, CRC, packet size, and EOS before
// opening the codec. The EOS granule is the playable per-channel frame count.
fn inspect(data: &[u8]) -> Option<VorbisInfo> {
    if data.is_empty() || data.len() > MAX_COMPRESSED { return None; }
    let table = crc_table();
    let mut offset = 0usize;
    let mut seq = 0u32;
    let mut serial = None;
    let mut format = None;
    let mut packet_size = 0usize;
    let mut last_granule = 0u64;
    let mut eos = None;
    while offset < data.len() {
        let h = data.get(offset..offset.checked_add(27)?)?;
        if &h[..4] != b"OggS" || h[4] != 0 || h[5] & !7 != 0 { return None; }
        let flags = h[5];
        let gp = u64::from_le_bytes(h[6..14].try_into().ok()?);
        let id = u32::from_le_bytes(h[14..18].try_into().ok()?);
        let page_seq = u32::from_le_bytes(h[18..22].try_into().ok()?);
        let crc = u32::from_le_bytes(h[22..26].try_into().ok()?);
        let laces = data.get(offset + 27..offset.checked_add(27 + h[26] as usize)?)?;
        let start = offset.checked_add(27 + laces.len())?;
        let end = start.checked_add(laces.iter().map(|&x| x as usize).sum::<usize>())?;
        let page = data.get(offset..end)?;
        if eos.is_some() || page_seq != seq || (flags & 1 != 0) != (packet_size != 0) {
            return None;
        }
        if seq == 0 {
            if flags & 2 == 0 || flags & 4 != 0 || laces.first().copied()? != 30 { return None; }
            let ident = data.get(start..start.checked_add(30)?)?;
            if &ident[..7] != b"\x01vorbis" { return None; }
            let channels = ident[11] as u32;
            let rate = u32::from_le_bytes(ident[12..16].try_into().ok()?);
            if !(1..=2).contains(&channels) || !(8000..=192000).contains(&rate) { return None; }
            format = Some((rate, channels));
            serial = Some(id);
        } else if flags & 2 != 0 || serial != Some(id) {
            return None;
        }
        let mut sum = 0u32;
        for (i, &byte) in page.iter().enumerate() {
            let b = if (22..26).contains(&i) { 0 } else { byte };
            sum = (sum << 8) ^ table[((sum >> 24) as u8 ^ b) as usize];
        }
        if sum != crc { return None; }
        for &lace in laces {
            packet_size = packet_size.checked_add(lace as usize)?;
            if packet_size > MAX_PACKET { return None; }
            if lace != 255 { packet_size = 0; }
        }
        if gp != u64::MAX {
            if gp < last_granule { return None; }
            last_granule = gp;
        }
        if flags & 4 != 0 {
            if packet_size != 0 || gp == 0 || gp == u64::MAX || end != data.len() { return None; }
            eos = Some(gp);
        }
        offset = end;
        seq = seq.checked_add(1)?;
    }
    let (sample_rate, channels) = format?;
    let bytes = eos?.checked_mul(u64::from(channels) * 2)?;
    if bytes == 0 || bytes > MAX_PCM { return None; }
    Some(VorbisInfo { sample_rate, channels, pcm_bytes: bytes as u32 })
}

pub struct VorbisDecoder {
    bytes: Arc<[u8]>,
    info: VorbisInfo,
    reader: Reader,
    packet: Vec<i16>,
    packet_pos: usize,
    sample_pos: usize,
}

impl VorbisDecoder {
    fn new(data: &[u8]) -> Option<Self> {
        let info = inspect(data)?;
        let bytes: Arc<[u8]> = Arc::from(data);
        let reader = Reader::new(Cursor::new(Arc::clone(&bytes))).ok()?;
        if u32::from(reader.ident_hdr.audio_channels) != info.channels ||
            reader.ident_hdr.audio_sample_rate != info.sample_rate {
            return None;
        }
        Some(Self { bytes, info, reader, packet: Vec::new(), packet_pos: 0, sample_pos: 0 })
    }

    fn reset(&mut self) -> Option<()> {
        self.reader = Reader::new(Cursor::new(Arc::clone(&self.bytes))).ok()?;
        self.packet.clear();
        self.packet_pos = 0;
        self.sample_pos = 0;
        Some(())
    }

    fn ensure_packet(&mut self) -> Option<()> {
        while self.packet_pos == self.packet.len() {
            self.packet = self.reader.read_dec_packet_itl().ok()??;
            if self.packet.len() % self.info.channels as usize != 0 { return None; }
            self.packet_pos = 0;
        }
        Some(())
    }

    fn read(&mut self, offset: usize, output: &mut [u8]) -> Option<()> {
        let frame = self.info.channels as usize * 2;
        if offset % frame != 0 || output.len() % frame != 0 ||
            offset.checked_add(output.len())? > self.info.pcm_bytes as usize { return None; }
        if output.is_empty() { return Some(()); }
        let target = offset / 2;
        if target < self.sample_pos { self.reset()?; }
        while self.sample_pos < target {
            self.ensure_packet()?;
            let n = (target - self.sample_pos).min(self.packet.len() - self.packet_pos);
            self.packet_pos += n;
            self.sample_pos += n;
        }
        for out in output.chunks_exact_mut(2) {
            self.ensure_packet()?;
            out.copy_from_slice(&self.packet[self.packet_pos].to_le_bytes());
            self.packet_pos += 1;
            self.sample_pos += 1;
        }
        Some(())
    }
}

// Safety: buffers and handles must be valid for their stated length and
// exclusively owned by the caller during each call. C++ serializes streaming
// reads with its existing audio manager critical section.
#[no_mangle]
pub unsafe extern "C" fn t5c_vorbis_open(
    data: *const u8, len: u32, info: *mut VorbisInfo,
) -> *mut VorbisDecoder {
    if info.is_null() { return std::ptr::null_mut(); }
    *info = VorbisInfo::default();
    if data.is_null() || len == 0 || len as usize > MAX_COMPRESSED {
        return std::ptr::null_mut();
    }
    let Some(decoder) = VorbisDecoder::new(slice::from_raw_parts(data, len as usize)) else {
        return std::ptr::null_mut();
    };
    *info = decoder.info;
    Box::into_raw(Box::new(decoder))
}

#[no_mangle]
pub unsafe extern "C" fn t5c_vorbis_read(
    decoder: *mut VorbisDecoder, offset: u32, output: *mut u8, len: u32,
) -> i32 {
    if decoder.is_null() || output.is_null() { return 0; }
    let d = &mut *decoder;
    if offset.checked_add(len).filter(|&n| n <= d.info.pcm_bytes).is_none() {
        return 0;
    }
    let out = slice::from_raw_parts_mut(output, len as usize);
    if d.read(offset as usize, out).is_some() { 1 } else { 0 }
}

#[no_mangle]
pub unsafe extern "C" fn t5c_vorbis_close(decoder: *mut VorbisDecoder) {
    if !decoder.is_null() { drop(Box::from_raw(decoder)); }
}

#[cfg(test)]
mod tests {
    use super::*;
    const MONO: &[u8] = include_bytes!("../tests/fixtures/tone-mono.ogg");
    const STEREO: &[u8] = include_bytes!("../tests/fixtures/tone-stereo.ogg");

    fn compare(data: &[u8], rate: u32, channels: u32) {
        let mut d = VorbisDecoder::new(data).unwrap();
        assert_eq!((d.info.sample_rate, d.info.channels), (rate, channels));
        let frame = channels as usize * 2;
        assert_eq!(d.info.pcm_bytes as usize % frame, 0);
        let mut reference = Vec::new();
        let mut r = Reader::new(Cursor::new(Arc::from(data))).unwrap();
        while let Some(p) = r.read_dec_packet_itl().unwrap() {
            for s in p { reference.extend_from_slice(&s.to_le_bytes()); }
        }
        assert!(reference.len() >= d.info.pcm_bytes as usize);
        reference.truncate(d.info.pcm_bytes as usize);
        assert!(reference.iter().any(|&v| v != 0));
        let mut all = vec![0u8; reference.len()];
        for (i, block) in all.chunks_mut(frame * 257).enumerate() {
            d.read(i * frame * 257, block).unwrap();
        }
        assert_eq!(all, reference);
        let mut part = vec![0; frame * 97];
        d.read(0, &mut part).unwrap();
        assert_eq!(part, reference[..part.len()]);
        d.read(frame * 300, &mut part).unwrap();
        assert_eq!(part, reference[frame * 300..frame * 397]);
        d.read(frame * 11, &mut part).unwrap();
        assert_eq!(part, reference[frame * 11..frame * 108]);
        assert!(d.read(1, &mut part).is_none());
        assert!(d.read(reference.len(), &mut part).is_none());
    }

    #[test] fn mono() { compare(MONO, 22050, 1); }
    #[test] fn stereo() { compare(STEREO, 44100, 2); }
    #[test] fn rejects_corrupt_truncated_and_chained() {
        assert!(VorbisDecoder::new(&MONO[..MONO.len()-1]).is_none());
        let mut copy = MONO.to_vec();
        let n = copy.len()-1;
        copy[n] ^= 1;
        assert!(VorbisDecoder::new(&copy).is_none());
        copy = MONO.to_vec();
        copy.extend_from_slice(STEREO);
        assert!(VorbisDecoder::new(&copy).is_none());
        assert!(VorbisDecoder::new(b"not an ogg").is_none());
    }
    #[test] fn ffi_reads_and_rejects_bad_bounds() {
        unsafe {
            let mut info = VorbisInfo::default();
            let d = t5c_vorbis_open(STEREO.as_ptr(), STEREO.len() as u32, &mut info);
            assert!(!d.is_null());
            assert_eq!(info.pcm_bytes, 52920 * 4);
            let mut data = [0u8; 64];
            assert_eq!(t5c_vorbis_read(d, 0, data.as_mut_ptr(), 64), 1);
            assert_eq!(t5c_vorbis_read(d, u32::MAX, data.as_mut_ptr(), 64), 0);
            t5c_vorbis_close(d);
            t5c_vorbis_close(std::ptr::null_mut());
        }
    }
}
