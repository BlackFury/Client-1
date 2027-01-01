//! CPU RGB565 surface storage and drawing, independent of DirectDraw and wgpu.
use crate::indexed::image_len;
use std::{mem, slice};

#[repr(C)]
#[derive(Clone, Copy)]
pub struct SurfaceView {
    pub data: *mut u8,
    pub len: usize,
    pub width: usize,
    pub height: usize,
    pub pitch: usize,
}

#[repr(C)]
pub struct OwnedSurface {
    pub view: SurfaceView,
    pub capacity: usize,
}

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct SurfaceRect {
    pub left: i32,
    pub top: i32,
    pub right: i32,
    pub bottom: i32,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct SurfaceBlit {
    pub flags: u32,
    pub key_low: u32,
    pub key_high: u32,
}

const MIRROR_X: u32 = 1;
const MIRROR_Y: u32 = 2;
const SOURCE_KEY: u32 = 4;
const MAX_SURFACE_BYTES: usize = 256 * 1024 * 1024;

impl SurfaceView {
    fn valid(self) -> bool {
        !self.data.is_null() && self.len <= isize::MAX as usize
            && self.width <= i32::MAX as usize && self.height <= i32::MAX as usize
            && image_len(self.width, self.height, self.pitch, 2).is_some_and(|n| n <= self.len)
            && (self.data as usize).checked_add(self.len).is_some()
    }
    fn overlaps(self, other: Self) -> bool {
        let a = self.data as usize;
        let b = other.data as usize;
        a < b + other.len && b < a + self.len
    }
}

fn allocate(width: usize, height: usize) -> Option<OwnedSurface> {
    let pitch = width.checked_mul(2)?.checked_add(3)? & !3;
    let len = pitch.checked_mul(height)?;
    if width == 0 || height == 0 || len > MAX_SURFACE_BYTES {
        return None;
    }
    // DWORD-aligned base and pitch for the legacy C++ WORD/DWORD loops.
    let mut bytes = Vec::<u32>::new();
    bytes.try_reserve_exact(len / 4).ok()?;
    bytes.resize(len / 4, 0);
    let view = SurfaceView { data: bytes.as_mut_ptr().cast::<u8>(), len, width, height, pitch };
    let capacity = bytes.capacity();
    mem::forget(bytes);
    Some(OwnedSurface { view, capacity })
}

/// Allocate initialized, four-byte-aligned rows. The caller owns the returned
/// record and must free it exactly once via t5c_surface_free_rgb565.
/// # Safety
/// out must be writable and must not already hold an allocation.
#[no_mangle]
pub unsafe extern "C" fn t5c_surface_alloc_rgb565(
    width: usize, height: usize, out: *mut OwnedSurface,
) -> i32 {
    if out.is_null() { return 0; }
    match allocate(width, height) {
        Some(owned) => { unsafe { out.write(owned) }; 1 }
        None => 0,
    }
}

/// # Safety
/// Pass a live record returned by alloc, or a zeroed/previously freed record.
/// The memory must no longer be borrowed or used by another thread.
#[no_mangle]
pub unsafe extern "C" fn t5c_surface_free_rgb565(owned: *mut OwnedSurface) {
    if owned.is_null() { return; }
    let o = unsafe { &mut *owned };
    if !o.view.data.is_null() {
        unsafe { drop(Vec::from_raw_parts(o.view.data.cast::<u32>(), o.view.len / 4, o.capacity)) };
        o.view.data = std::ptr::null_mut();
        o.view.len = 0;
        o.capacity = 0;
    }
}

impl SurfaceRect {
    fn width(self) -> i64 { i64::from(self.right) - i64::from(self.left) }
    fn height(self) -> i64 { i64::from(self.bottom) - i64::from(self.top) }
    fn visible(self, width: usize, height: usize) -> (i64, i64, i64, i64) {
        (i64::from(self.left).max(0), i64::from(self.top).max(0),
         i64::from(self.right).min(width as i64), i64::from(self.bottom).min(height as i64))
    }
}

fn fill(dest: &mut [u8], view: SurfaceView, rect: SurfaceRect, color: u16) {
    let (l,t,r,b) = rect.visible(view.width, view.height);
    if l >= r || t >= b { return; }
    let c = color.to_le_bytes();
    for y in t as usize..b as usize {
        let row = &mut dest[y * view.pitch + l as usize * 2..y * view.pitch + r as usize * 2];
        if c[0] == c[1] {
            row.fill(c[0]);
        } else {
            for pix in row.chunks_exact_mut(2) { pix.copy_from_slice(&c); }
        }
    }
}

// Common unscaled opaque copy. Intersect both physical surfaces while
// preserving the correspondence between source and destination rectangles.
fn plain_region(src: SurfaceView, dst: SurfaceView, sr: SurfaceRect, dr: SurfaceRect)
    -> Option<(usize, usize, usize, usize, usize, usize)>
{
    let (l,t,r,b) = dr.visible(dst.width, dst.height);
    let dx = i64::from(dr.left) - i64::from(sr.left);
    let dy = i64::from(dr.top) - i64::from(sr.top);
    let l = l.max(dx);
    let t = t.max(dy);
    let r = r.min(dx + src.width as i64);
    let b = b.min(dy + src.height as i64);
    if l >= r || t >= b { return None; }
    Some(((l-dx) as usize,(t-dy) as usize,l as usize,t as usize,
        (r-l) as usize,(b-t) as usize))
}

fn plain(sr: SurfaceRect, dr: SurfaceRect, p: SurfaceBlit) -> bool {
    p.flags == 0 && sr.width() == dr.width() && sr.height() == dr.height()
}

// Opaque stretch (including the legacy zoom reference): build the exact
// nearest-neighbour horizontal map once. On Win32 the old inner loop used
// a 64-bit division per pixel. Reuse an already stretched row when the
// next destination row samples the same source row. No change in sampling,
// clipping, pixel format, pitch, or the CPU reference used by the GPU.
fn stretch_opaque(src: &[u8], sv: SurfaceView, dest: &mut [u8], dv: SurfaceView,
                  sr: SurfaceRect, dr: SurfaceRect) -> bool {
    if sr.left<0 || sr.top<0 || sr.right as usize>sv.width || sr.bottom as usize>sv.height {
        return false; // original general path handles out-of-source samples
    }
    let (l,t,r,b)=dr.visible(dv.width,dv.height);
    if l>=r || t>=b {return true;}
    let width=(r-l) as usize;
    if width>8192 {return false;} // bounded scratch; ordinary fallback
    let sw=sr.width() as u64;let sh=sr.height() as u64;
    let dw=dr.width() as u64;let dh=dr.height() as u64;
    let mut xs=Vec::new();
    if xs.try_reserve_exact(width).is_err() {return false;}
    for x in l..r {
        let rx=(x-i64::from(dr.left)) as u64*sw/dw;
        xs.push((sr.left as usize+rx as usize)*2);
    }
    let mut previous:Option<(usize,usize)>=None;
    let row_len=width*2;
    for y in t..b {
        let sy=sr.top as usize+(((y-i64::from(dr.top)) as u64*sh/dh) as usize);
        let de=y as usize*dv.pitch+l as usize*2;
        if let Some((old_sy,old_de))=previous {
            if old_sy==sy {
                dest.copy_within(old_de..old_de+row_len,de);
                previous=Some((sy,de));
                continue;
            }
        }
        let so=sy*sv.pitch;
        let row=&src[so..so+sv.width*2];
        for (out,&off) in dest[de..de+row_len].chunks_exact_mut(2).zip(&xs) {
            out[0]=row[off];out[1]=row[off+1];
        }
        previous=Some((sy,de));
    }
    true
}

fn draw(src: &[u8], sv: SurfaceView, dest: &mut [u8], dv: SurfaceView,
        sr: SurfaceRect, dr: SurfaceRect, p: SurfaceBlit) {
    if sr.width() <= 0 || sr.height() <= 0 || dr.width() <= 0 || dr.height() <= 0 { return; }
    if plain(sr, dr, p) {
        if let Some((sx,sy,dx,dy,w,h)) = plain_region(sv,dv,sr,dr) {
            for y in 0..h {
                let so=(sy+y)*sv.pitch+sx*2;
                let de=(dy+y)*dv.pitch+dx*2;
                dest[de..de+w*2].copy_from_slice(&src[so..so+w*2]);
            }
        }
        return;
    }
    // RAW color-key sprites are normally unscaled and already clipped by
    // the caller. Clip both surfaces once, then walk contiguous rows.
    // Avoid per-pixel coordinate conversions, physical bounds checks and
    // mirror/stretch branches. The inclusive key is unchanged.
    if p.flags == SOURCE_KEY && sr.width() == dr.width() && sr.height() == dr.height() {
        if let Some((sx,sy,dx,dy,w,h)) = plain_region(sv,dv,sr,dr) {
            for y in 0..h {
                let so=(sy+y)*sv.pitch+sx*2;
                let de=(dy+y)*dv.pitch+dx*2;
                let a=&src[so..so+w*2];
                let b=&mut dest[de..de+w*2];
                for (ink,out) in a.chunks_exact(2).zip(b.chunks_exact_mut(2)) {
                    let col=u32::from(u16::from_le_bytes([ink[0],ink[1]]));
                    if col < p.key_low || col > p.key_high {
                        out.copy_from_slice(ink);
                    }
                }
            }
        }
        return;
    }
    if p.flags==0 && stretch_opaque(src,sv,dest,dv,sr,dr) {return;}
    let (l,t,r,b)=dr.visible(dv.width,dv.height);
    if l >= r || t >= b { return; }
    let sw=sr.width() as u64;
    let sh=sr.height() as u64;
    let dw=dr.width() as u64;
    let dh=dr.height() as u64;
    // RECT extents are at most u32::MAX, so the products fit u64.
    for y in t..b {
        let mut ry=(y-i64::from(dr.top)) as u64;
        if sh != dh { ry=ry*sh/dh; }
        if p.flags & MIRROR_Y != 0 { ry=sh-1-ry; }
        let sy=i64::from(sr.top)+ry as i64;
        if sy < 0 || sy >= sv.height as i64 { continue; }
        for x in l..r {
            let mut rx=(x-i64::from(dr.left)) as u64;
            if sw != dw { rx=rx*sw/dw; }
            if p.flags & MIRROR_X != 0 { rx=sw-1-rx; }
            let sx=i64::from(sr.left)+rx as i64;
            if sx < 0 || sx >= sv.width as i64 { continue; }
            let so=sy as usize*sv.pitch+sx as usize*2;
            let col=u32::from(u16::from_le_bytes([src[so],src[so+1]]));
            if p.flags & SOURCE_KEY != 0 && col >= p.key_low && col <= p.key_high { continue; }
            let de=y as usize*dv.pitch+x as usize*2;
            dest[de..de+2].copy_from_slice(&src[so..so+2]);
        }
    }
}

fn self_draw(bytes: &mut [u8], v: SurfaceView, sr: SurfaceRect, dr: SurfaceRect,
             p: SurfaceBlit) -> Option<()> {
    if sr.width() <= 0 || sr.height() <= 0 || dr.width() <= 0 || dr.height() <= 0 {
        return Some(());
    }
    if plain(sr,dr,p) {
        if let Some((sx,sy,dx,dy,w,h)) = plain_region(v,v,sr,dr) {
            // Memmove semantics for horizontal and vertical overlap.
            for row in 0..h {
                let y=if dy > sy { h-1-row } else { row };
                let so=(sy+y)*v.pitch+sx*2;
                let de=(dy+y)*v.pitch+dx*2;
                bytes.copy_within(so..so+w*2,de);
            }
        }
    } else {
        // Rare keyed or stretched self-blit: snapshot before modifying pixels.
        let mut copy=Vec::new();
        copy.try_reserve_exact(bytes.len()).ok()?;
        copy.extend_from_slice(bytes);
        draw(&copy,v,bytes,v,sr,dr,p);
    }
    Some(())
}

fn valid_blit(p: SurfaceBlit) -> bool {
    p.flags & !(MIRROR_X|MIRROR_Y|SOURCE_KEY) == 0
}

/// # Safety
/// View and rectangle must reference valid records; pixel memory must be
/// initialized, writable, and not concurrently accessed or aliased.
#[no_mangle]
pub unsafe extern "C" fn t5c_surface_fill_rgb565(
    dest: *const SurfaceView, rect: *const SurfaceRect, color: u32,
) -> i32 {
    if dest.is_null() || rect.is_null() { return 0; }
    let v=unsafe { *dest };
    if !v.valid() { return 0; }
    let dest=unsafe { slice::from_raw_parts_mut(v.data,v.len) };
    fill(dest,v,unsafe { *rect },color as u16);
    1
}

/// # Safety
/// All records must be valid; both pixel buffers must be initialized and
/// exclusively accessible for this call. Identical views use the self-blit
/// path; partially overlapping buffers are rejected before creating slices.
#[no_mangle]
pub unsafe extern "C" fn t5c_surface_blit_rgb565(
    source: *const SurfaceView, dest: *const SurfaceView,
    sr: *const SurfaceRect, dr: *const SurfaceRect, params: *const SurfaceBlit,
) -> i32 {
    if source.is_null() || dest.is_null() || sr.is_null() || dr.is_null() || params.is_null() {
        return 0;
    }
    let (sv,dv,sr,dr,p)=unsafe { (*source,*dest,*sr,*dr,*params) };
    if !sv.valid() || !dv.valid() || !valid_blit(p) { return 0; }
    if sv.data == dv.data && sv.len == dv.len && sv.width == dv.width &&
        sv.height == dv.height && sv.pitch == dv.pitch {
        let b=unsafe { slice::from_raw_parts_mut(dv.data,dv.len) };
        return i32::from(self_draw(b,dv,sr,dr,p).is_some());
    }
    if sv.overlaps(dv) { return 0; }
    let src=unsafe { slice::from_raw_parts(sv.data,sv.len) };
    let dst=unsafe { slice::from_raw_parts_mut(dv.data,dv.len) };
    draw(src,sv,dst,dv,sr,dr,p);
    1
}

#[cfg(test)]
mod tests {
    use super::*;
    fn rect(l:i32,t:i32,r:i32,b:i32)->SurfaceRect { SurfaceRect{left:l,top:t,right:r,bottom:b} }
    fn p(flags:u32)->SurfaceBlit { SurfaceBlit{flags,key_low:2,key_high:3} }
    fn view(buf:&mut [u8],w:usize,h:usize,pitch:usize)->SurfaceView {
        SurfaceView{data:buf.as_mut_ptr(),len:buf.len(),width:w,height:h,pitch}
    }
    fn pixel(b:&[u8],pitch:usize,x:usize,y:usize)->u16 {
        let at=y*pitch+x*2;
        u16::from_le_bytes([b[at],b[at+1]])
    }
    fn put(b:&mut [u8],pitch:usize,x:usize,y:usize,c:u16) {
        let at=y*pitch+x*2;b[at..at+2].copy_from_slice(&c.to_le_bytes());
    }
    #[test]
    fn allocation_and_fill_preserve_padding() {
        let mut o=allocate(3,2).unwrap();
        assert_eq!((o.view.pitch,o.view.len),(8,16));
        let b=unsafe{slice::from_raw_parts_mut(o.view.data,o.view.len)};
        assert_eq!(&*b,&[0;16]);
        b[6]=0xaa;b[7]=0xbb;
        assert_eq!(unsafe{t5c_surface_fill_rgb565(&o.view,&rect(-1,0,9,1),0xabcd)},1);
        assert_eq!(&*b,&[0xcd,0xab,0xcd,0xab,0xcd,0xab,0xaa,0xbb,0,0,0,0,0,0,0,0]);
        unsafe{t5c_surface_free_rgb565(&mut o)};
        assert!(o.view.data.is_null());
        unsafe{t5c_surface_free_rgb565(&mut o)};
        assert!(allocate(0,1).is_none());
        assert!(allocate(usize::MAX,1).is_none());
    }
    #[test]
    fn clipped_copy_key_mirror_and_stretch() {
        let mut src=[0x55;12];let mut dest=[0xaa;36];
        let sv=view(&mut src,5,1,12);let dv=view(&mut dest,5,3,12);
        for x in 0..5 {put(&mut src,12,x,0,(x+1) as u16);}
        assert_eq!(unsafe{t5c_surface_blit_rgb565(&sv,&dv,&rect(0,0,5,1),&rect(-2,0,3,1),&p(0))},1);
        assert_eq!((pixel(&dest,12,0,0),pixel(&dest,12,2,0)),(3,5));
        assert_eq!(unsafe{t5c_surface_blit_rgb565(&sv,&dv,&rect(0,0,5,1),&rect(0,1,5,2),&p(MIRROR_X|SOURCE_KEY))},1);
        assert_eq!((0..5).map(|x|pixel(&dest,12,x,1)).collect::<Vec<_>>(),[5,4,0xaaaa,0xaaaa,1]);
        assert_eq!(unsafe{t5c_surface_blit_rgb565(&sv,&dv,&rect(0,0,2,1),&rect(0,2,5,3),&p(0))},1);
        assert_eq!((0..5).map(|x|pixel(&dest,12,x,2)).collect::<Vec<_>>(),[1,1,1,2,2]);
        assert_eq!(&dest[10..12],&[0xaa,0xaa]);
        assert_eq!(&dest[22..24],&[0xaa,0xaa]);
    }
    #[test]
    fn differential_opaque_stretch_zoom_clipping_and_pitch() {
        let mut src=[0x55u8;7*20];let sv=view(&mut src,9,7,20);
        for y in 0..7 {for x in 0..9 {put(&mut src,20,x,y,(1+y*9+x) as u16*977);}}
        for sx in -1..=4 {for sy in -1..=3 {for sw in 1..=5 {for sh in 1..=4 {
            for &(dx,dy,dw,dh) in &[(-3,-2,11,9),(1,2,7,5),(3,1,2,3),(0,0,13,11),(13,8,2,2)] {
                let mut dst=[0xaau8;11*30];let dv=view(&mut dst,13,11,30);
                let mut expected=dst;
                for y in 0..dh {for x in 0..dw {
                    let ix=sx+x*sw/dw;let iy=sy+y*sh/dh;
                    if (0..9).contains(&ix)&&(0..7).contains(&iy)&&
                        (0..13).contains(&(dx+x))&&(0..11).contains(&(dy+y)) {
                        put(&mut expected,30,(dx+x) as usize,(dy+y) as usize,
                            pixel(&src,20,ix as usize,iy as usize));
                    }
                }}
                let sr=rect(sx,sy,sx+sw,sy+sh);let dr=rect(dx,dy,dx+dw,dy+dh);
                assert_eq!(unsafe{t5c_surface_blit_rgb565(&sv,&dv,&sr,&dr,&p(0))},1);
                assert_eq!(dst,expected,"source {:?} destination {:?}",sr,dr);
            }
        }}}}
    }
    #[test]
    fn fullscreen_zoom_exact_reference() {
        let (w,h)=(1920usize,1024usize);
        let pitch=w*2;
        let mut src=vec![0u8;pitch*h];let mut dst=vec![0u8;pitch*h];
        for (i,p) in src.chunks_exact_mut(2).enumerate() {p.copy_from_slice(&(i as u16).wrapping_mul(4051).to_le_bytes());}
        let sv=view(&mut src,w,h,pitch);let dv=view(&mut dst,w,h,pitch);
        for &(cw,ch) in &[(1536usize,820usize),(576,308),(1824,973)] {
            let (l,t)=((w-cw)/2,(h-ch)/2);
            let sr=rect(l as i32,t as i32,(l+cw) as i32,(t+ch) as i32);
            assert_eq!(unsafe{t5c_surface_blit_rgb565(&sv,&dv,&sr,&rect(0,0,w as i32,h as i32),&p(0))},1);
            for y in 0..h {for x in 0..w {
                assert_eq!(pixel(&dst,pitch,x,y),pixel(&src,pitch,l+x*cw/w,t+y*ch/h));
            }}
        }
    }
    #[test]
    fn overlapping_copy_both_directions_and_mirrored_self_blit() {
        let mut b=[0u8;32];let v=view(&mut b,4,4,8);
        for y in 0..4 {for x in 0..4 {put(&mut b,8,x,y,(y*4+x) as u16);}}
        let saved=b;
        assert_eq!(unsafe{t5c_surface_blit_rgb565(&v,&v,&rect(0,0,3,3),&rect(1,1,4,4),&p(0))},1);
        assert_eq!(pixel(&b,8,3,3),pixel(&saved,8,2,2));
        assert_eq!(pixel(&b,8,1,1),0);
        assert_eq!(unsafe{t5c_surface_blit_rgb565(&v,&v,&rect(1,1,4,4),&rect(0,0,3,3),&p(0))},1);
        for y in 0..3 {for x in 0..3 {assert_eq!(pixel(&b,8,x,y),pixel(&saved,8,x,y));}}
        assert_eq!(unsafe{t5c_surface_blit_rgb565(&v,&v,&rect(0,0,3,1),&rect(0,0,3,1),&p(MIRROR_X))},1);
        assert_eq!((0..3).map(|x|pixel(&b,8,x,0)).collect::<Vec<_>>(),[2,1,0]);
    }
    #[test]
    fn invalid_geometry_and_partial_overlap_rejected() {
        let mut b=[0x5a;32];let v=view(&mut b,4,4,8);
        let mut bad=v;bad.pitch=7;
        assert_eq!(unsafe{t5c_surface_fill_rgb565(&bad,&rect(0,0,4,4),0)},0);
        let mut overlapping=v;overlapping.data=unsafe{v.data.add(2)};overlapping.len=30;
        overlapping.height=3;
        assert_eq!(unsafe{t5c_surface_blit_rgb565(&v,&overlapping,&rect(0,0,4,3),&rect(0,0,4,3),&p(0))},0);
        assert_eq!(b,[0x5a;32]);
    }
    #[test]
    fn differential_plain_copy_clipping() {
        let mut src=[0u8;40];let sv=view(&mut src,4,4,10);
        for y in 0..4 {for x in 0..4 {put(&mut src,10,x,y,(y*4+x+1) as u16);}}
        for sx in -2..=4 {for sy in -2..=4 {for dx in -2..=4 {for dy in -2..=4 {
            let mut b=[0xaau8;40];let dv=view(&mut b,4,4,10);
            let sr=rect(sx,sy,sx+3,sy+3);let dr=rect(dx,dy,dx+3,dy+3);
            let mut expected=b;
            for y in 0..3 {for x in 0..3 {
                if (0..4).contains(&(sx+x))&&(0..4).contains(&(sy+y))&&
                    (0..4).contains(&(dx+x))&&(0..4).contains(&(dy+y)) {
                    put(&mut expected,10,(dx+x) as usize,(dy+y) as usize,
                        pixel(&src,10,(sx+x) as usize,(sy+y) as usize));
                }
            }}
            assert_eq!(unsafe{t5c_surface_blit_rgb565(&sv,&dv,&sr,&dr,&p(0))},1);
            assert_eq!(b,expected);
        }}}}
    }
    #[test]
    fn differential_unscaled_keyed_copy_clipping_and_padding() {
        let mut src=[0x55u8;56];let sv=view(&mut src,5,4,14);
        for y in 0..4 {for x in 0..5 {put(&mut src,14,x,y,((y*5+x)*4095) as u16);}}
        for &(low,high) in &[(0,0),(4095,8190),(0,65535),(32768,65535),(65535,0),(65536,70000)] {
            let key=SurfaceBlit{flags:SOURCE_KEY,key_low:low,key_high:high};
            for sx in -2..=5 {for sy in -2..=4 {for dx in -2..=6 {for dy in -2..=5 {
                let mut b=[0xaau8;80];let dv=view(&mut b,6,5,16);
                let mut expected=b;
                for y in 0..3 {for x in 0..4 {
                    if (0..5).contains(&(sx+x))&&(0..4).contains(&(sy+y))&&
                        (0..6).contains(&(dx+x))&&(0..5).contains(&(dy+y)) {
                        let c=pixel(&src,14,(sx+x) as usize,(sy+y) as usize);
                        if u32::from(c)<low || u32::from(c)>high {
                            put(&mut expected,16,(dx+x) as usize,(dy+y) as usize,c);
                        }
                    }
                }}
                assert_eq!(unsafe{t5c_surface_blit_rgb565(&sv,&dv,&rect(sx,sy,sx+4,sy+3),&rect(dx,dy,dx+4,dy+3),&key)},1);
                assert_eq!(b,expected);
            }}}}
        }
    }

}
