//! Direct rendering of NCK runs into a borrowed RGB16 buffer, no graphics API.
use crate::indexed::{image_len, PALETTE_SIZE};
use crate::nck::{read_chunk, Run};
use std::{mem::MaybeUninit, slice};

const MIRROR: u32 = 1;
const OUTLINE: u32 = 2;
const INVISIBLE: u32 = 4;
const OVERLAP: u32 = 8;
// Capture-only flag: caller guarantees the pre-light surface is initialized.
// Not accepted by the standalone historical renderer or independent mask ABI.
const CAPTURE_ALPHA_SHADOW: u32 = 0x100;
const CAPTURE_UNDERLAY: u32 = 0x200;
const SHADOW_UNPAINTED: u8 = 128;
const SHADOW_PAINTED: u8 = 129;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct NckDrawParams {
    pub anchor_x: i32,
    pub anchor_y: i32,
    // Source coordinates in drawing order (in mirror mode from the right).
    pub clip_start: i32,
    pub clip_end: i32,
    // Absolute destination y coordinates, exclusive at the bottom.
    pub clip_top: i32,
    pub clip_bottom: i32,
    pub sprite_height: u32,
    pub flags: u32,
    pub outline_color: u32,
    pub down: [u32; 3],
    pub up: [u32; 3],
}

struct Target<'a> {
    bytes: &'a mut [MaybeUninit<u8>],
    width: usize,
    height: usize,
    pitch: usize,
    wrote: bool,
}

trait PixelTarget {
    fn width(&self) -> usize;
    fn height(&self) -> usize;
    fn valid(&self) -> bool;
    fn wrote(&self) -> bool;
    fn put(&mut self, x: i64, y: usize, color: [u8; 2]);
    fn aligned4(&self, x: i64, y: usize) -> bool;
    // Only the explicitly initialized layer path calls this.
    fn initialized_pixel(&self,_x:usize,_y:usize)->Option<u16> {None}
    fn shadow(&mut self, x: i64, y: usize) { self.put(x,y,[0,0]); }
    fn shadow_run(&mut self, first:i64, y:usize, lo:i64, hi:i64, phase:i64) {
        let i=lo+((phase-lo).rem_euclid(2));
        for i in (i..hi).step_by(2) { self.shadow(first+i,y); }
    }
    fn visible_indices(&self, first: i64, len: i64, mirror: bool) -> (i64, i64) {
        let w = self.width() as i64;
        if mirror { ((first-w+1).max(0), (first+1).min(len)) }
        else { ((-first).max(0), (w-first).min(len)) }
    }
}

impl PixelTarget for Target<'_> {
    fn width(&self)->usize { self.width }
    fn height(&self)->usize { self.height }
    fn valid(&self)->bool { image_len(self.width,self.height,self.pitch,2).map_or(false, |n|self.bytes.len()>=n) }
    fn wrote(&self)->bool { self.wrote }
    fn put(&mut self, x: i64, y: usize, color: [u8; 2]) {
        if x < 0 || x >= self.width as i64 || y >= self.height { return; }
        let offset = y * self.pitch + x as usize * 2;
        self.bytes[offset].write(color[0]);
        self.bytes[offset + 1].write(color[1]);
        self.wrote = true;
    }
    fn initialized_pixel(&self,x:usize,y:usize)->Option<u16> {
        if x>=self.width || y>=self.height {return None;}
        let at=y*self.pitch+x*2;
        Some(unsafe {u16::from_le_bytes([self.bytes[at].assume_init(),self.bytes[at+1].assume_init()])})
    }
    fn aligned4(&self, x: i64, y: usize) -> bool {
        ((self.bytes.as_ptr() as usize & 3) + (y * self.pitch & 3)
            + x.rem_euclid(2) as usize * 2) & 3 == 0
    }
}

#[repr(C)]
#[derive(Clone,Copy,Default)]
pub struct ShadowCell {base:u16,expected:u16,opacity:u8,static_opacity:u8,pad:[u8;2]}
struct ShadowLayer<'a> {cells:&'a mut [ShadowCell],width:usize,height:usize,dynamic:bool}
impl ShadowLayer<'_> {
    fn get(&mut self,x:i64,y:usize)->Option<&mut ShadowCell> {
        if x<0 || x as usize>=self.width || y>=self.height {return None;}
        self.cells.get_mut(y*self.width+x as usize)
    }
}
struct TrackedTarget<'a,'b,T> {target:&'a mut T,layer:&'a mut ShadowLayer<'b>}
impl<T:PixelTarget> PixelTarget for TrackedTarget<'_,'_,T> {
    fn width(&self)->usize {self.target.width()}
    fn height(&self)->usize {self.target.height()}
    fn valid(&self)->bool {self.target.valid()}
    fn wrote(&self)->bool {self.target.wrote()}
    fn aligned4(&self,x:i64,y:usize)->bool {self.target.aligned4(x,y)}
    fn put(&mut self,x:i64,y:usize,color:[u8;2]) {
        if let Some(c)=self.layer.get(x,y) {c.opacity=0;c.static_opacity=0;c.pad=[0;2];}
        self.target.put(x,y,color);
    }
    fn shadow_run(&mut self,first:i64,y:usize,lo:i64,hi:i64,phase:i64) {
        let dynamic=self.layer.dynamic;
        for i in lo..hi {
            let x=first+i;
            if let Some(c)=self.layer.get(x,y) {
                if let Some(before)=self.target.initialized_pixel(x as usize,y) {
                    if c.opacity==0 || c.expected!=before {
                        *c=ShadowCell{base:before,..Default::default()};
                    } else {c.pad[0]|=2;}
                    c.expected=if (i-phase).rem_euclid(2)==0 {0} else {before};
                    c.opacity=c.opacity.max(128);c.pad[0]|=1;
                    if !dynamic {c.static_opacity=c.static_opacity.max(128);}
                }
            }
        }
        // Exactly the historical CPU run, including painted/gap parity.
        self.target.shadow_run(first,y,lo,hi,phase);
    }
}
unsafe fn shadow_layer<'a>(cells:*mut ShadowCell,len:usize,w:u32,h:u32,dynamic:u32,width:usize,height:usize)->Option<ShadowLayer<'a>> {
    if cells.is_null() || cells as usize%std::mem::align_of::<ShadowCell>()!=0 ||
        w==0 || h==0 || w>2048 || h>2048 || w as usize>width || h as usize>height ||
        len!=w as usize*h as usize || dynamic>1 {return None;}
    Some(ShadowLayer {cells:unsafe {slice::from_raw_parts_mut(cells,len)},width:w as usize,height:h as usize,dynamic:dynamic!=0})
}
fn draw_tracked(data:&[u8],palette:&[u8],target:&mut impl PixelTarget,p:&NckDrawParams,layer:Option<&mut ShadowLayer<'_>>)->Option<bool> {
    match layer {
        Some(layer)=>draw(data,palette,&mut TrackedTarget{target,layer},p),
        None=>draw(data,palette,target,p)
    }
}

fn color(palette: &[u8], index: u8, params: &NckDrawParams) -> [u8; 2] {
    let i = usize::from(index) * 3;
    let r = (u32::from(palette[i]) >> params.down[0]) << params.up[0];
    let g = (u32::from(palette[i + 1]) >> params.down[1]) << params.up[1];
    let b = (u32::from(palette[i + 2]) >> params.down[2]) << params.up[2];
    (r.wrapping_add(g).wrapping_add(b) as u16).to_le_bytes()
}

fn draw_run(
    target: &mut impl PixelTarget,
    y: usize,
    x: u16,
    run: Run<'_>,
    palette: &[u8],
    p: &NckDrawParams,
) {
    let mirror = p.flags & MIRROR != 0;
    let count = run.len() as i64;
    let start = i64::from(p.clip_start);
    let end = i64::from(p.clip_end);
    let x = i64::from(x);
    let skip = (start - x).max(0);
    let advance = (x - start).max(0);
    // Keep the original NCK clipping convention: if the run starts before the
    // clip, it advances its input but not its starting destination pointer.
    let clipped_count = count.min(end - x.max(start) + skip);
    let len = clipped_count - skip;
    if len <= 0 {
        return;
    }
    let anchor = i64::from(p.anchor_x);
    let first = if mirror { anchor - advance - 1 } else { anchor + advance };
    let direction = if mirror { -1 } else { 1 };
    let (lo, hi) = target.visible_indices(first, len, mirror);
    match run {
        Run::Pixels(pixels) => {
            if p.flags & INVISIBLE == 0 {
                for i in lo..hi {
                    let c = color(palette, pixels[(skip + i) as usize], p);
                    target.put(first + direction * i, y, c);
                }
            }
            if p.flags & OUTLINE != 0 {
                let outline = (p.outline_color as u16).to_le_bytes();
                if clipped_count == count {
                    target.put(first, y, outline);
                }
                if mirror {
                    // Historic mirror outline paints one pixel past the run
                    // if its leading input wasn't clipped. Preserve inside
                    // the physical surface, never write beyond the buffer.
                    if skip == 0 {
                        target.put(first - clipped_count, y, outline);
                    }
                } else {
                    target.put(first + len - 1, y, outline);
                }
            }
        }
        Run::Shadow(_) => {
            // Mirror shadows were intentionally skipped; overlap and no-draw
            // also suppress normal shadows. A one-pixel run is always painted.
            if mirror || p.flags & (OVERLAP | INVISIBLE) != 0 {
                return;
            }
            let phase = if len > 1 && (target.aligned4(first, y) != (y % 2 == 0)) { 1 } else { 0 };
            // Intersect physical bounds *after* computing the historical phase.
            target.shadow_run(first,y,lo,hi,phase);
        }
    }
}

fn draw(
    mut data: &[u8],
    palette: &[u8],
    target: &mut impl PixelTarget,
    p: &NckDrawParams,
) -> Option<bool> {
    if palette.len() != PALETTE_SIZE || p.sprite_height == 0 || p.clip_start < 0
        || p.flags & !(MIRROR | OUTLINE | INVISIBLE | OVERLAP) != 0
        || p.down.iter().chain(p.up.iter()).any(|&v| v >= 32)
        || target.width() > i32::MAX as usize || target.height() > i32::MAX as usize
        || !target.valid()
    {
        return None;
    }
    if p.clip_end <= p.clip_start || p.clip_bottom <= p.clip_top {
        return Some(false);
    }
    let mut row = 0i64;
    loop {
        let y = i64::from(p.anchor_y) + row;
        // The legacy loop stops at the bottom clip without reading more runs.
        if row >= i64::from(p.sprite_height) || y >= i64::from(p.clip_bottom)
            || y >= target.height() as i64
        {
            return Some(target.wrote());
        }
        let (x, run, next, tail) = read_chunk(data)?;
        if y >= 0 && y >= i64::from(p.clip_top) {
            draw_run(target, y as usize, x, run, palette, p);
        }
        data = tail;
        match next {
            0 => return Some(target.wrote()),
            1 => {}
            2 => row += 1,
            _ => return None,
        }
    }
}

/// Draw packed NCK directly into a little-endian 16-bit pixel buffer.
/// Returns 2 if pixels were written, 1 for a successful no-op, 0 for invalid
/// parameters or a malformed stream (which may have drawn preceding runs).
///
/// # Safety
/// The input, palette, params, and destination memory must be valid for their
/// stated sizes; the destination may be uninitialized, must not overlap any
/// input, and is only written in the visible rectangle. No pointers retained.
#[no_mangle]
pub unsafe extern "C" fn t5c_nck_draw_rgb16(
    data: *const u8, data_len: usize,
    palette: *const u8, palette_len: usize,
    dest: *mut u8, dest_len: usize,
    width: usize, height: usize, pitch: usize,
    params: *const NckDrawParams,
) -> i32 {
    unsafe {draw_rgb16_impl(data,data_len,palette,palette_len,dest,dest_len,width,height,pitch,params,None)}
}
#[no_mangle]
pub unsafe extern "C" fn t5c_nck_draw_layer_rgb16(
    data:*const u8,data_len:usize,palette:*const u8,palette_len:usize,dest:*mut u8,dest_len:usize,
    width:usize,height:usize,pitch:usize,params:*const NckDrawParams,
    cells:*mut ShadowCell,len:usize,w:u32,h:u32,dynamic:u32)->i32 {
    let Some(mut layer)= (unsafe {shadow_layer(cells,len,w,h,dynamic,width,height)}) else {
        return unsafe {t5c_nck_draw_rgb16(data,data_len,palette,palette_len,dest,dest_len,width,height,pitch,params)};
    };
    unsafe {draw_rgb16_impl(data,data_len,palette,palette_len,dest,dest_len,width,height,pitch,params,Some(&mut layer))}
}
unsafe fn draw_rgb16_impl(data:*const u8,data_len:usize,palette:*const u8,palette_len:usize,
    dest:*mut u8,dest_len:usize,width:usize,height:usize,pitch:usize,params:*const NckDrawParams,
    layer:Option<&mut ShadowLayer<'_>>)->i32 {
    if data.is_null() || palette.is_null() || dest.is_null() || params.is_null()
        || data_len > isize::MAX as usize || dest_len > isize::MAX as usize
        || palette_len != PALETTE_SIZE
    {
        return 0;
    }
    let data = unsafe { slice::from_raw_parts(data, data_len) };
    let palette = unsafe { slice::from_raw_parts(palette, palette_len) };
    let bytes = unsafe { slice::from_raw_parts_mut(dest.cast::<MaybeUninit<u8>>(), dest_len) };
    let params = unsafe { &*params };
    let mut target = Target { bytes, width, height, pitch, wrote: false };
    match draw_tracked(data,palette,&mut target,params,layer) {
        Some(true) => 2,
        Some(false) => 1,
        None => 0,
    }
}

// A second independent destination: replay the same packed runs into an
// explicit coverage mask, never read the live surface or its CPU result.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct NckSurfaceLayout { pub width:u32,pub height:u32,pub pitch:u32,pub base_mod4:u32 }
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct NckGpuSprite { pub x:u32,pub y:u32,pub width:u32,pub height:u32,pub shadow_writes:u32 }

struct MaskTarget<'a> {
    layout:NckSurfaceLayout, min_x:u32,min_y:u32,max_x:u32,max_y:u32,
    wrote:bool,shadow_writes:u32, region:Option<(NckGpuSprite,&'a mut [u8])>, escaped:bool, full_shadows:bool,
}
impl PixelTarget for MaskTarget<'_> {
    fn width(&self)->usize {self.layout.width as usize}
    fn height(&self)->usize {self.layout.height as usize}
    fn valid(&self)->bool {true}
    fn wrote(&self)->bool {self.wrote}
    fn aligned4(&self,x:i64,y:usize)->bool {
        (self.layout.base_mod4 as usize+(y*self.layout.pitch as usize&3)+x.rem_euclid(2) as usize*2)&3==0
    }
    fn put(&mut self,x:i64,y:usize,color:[u8;2]) {
        if x<0 || x>=self.layout.width as i64 || y>=self.height() {return;}
        let (x,y)=(x as u32,y as u32);
        self.wrote=true;
        self.min_x=self.min_x.min(x); self.min_y=self.min_y.min(y);
        self.max_x=self.max_x.max(x); self.max_y=self.max_y.max(y);
        if let Some((r,bytes))=self.region.as_mut() {
            if x<r.x || y<r.y || x>=r.x+r.width || y>=r.y+r.height {self.escaped=true;return;}
            let i=(((y-r.y)*r.width+x-r.x)*4) as usize;
            let v=u32::from(u16::from_le_bytes(color));
            bytes[i..i+4].copy_from_slice(&[
                (((v>>11)*255+15)/31) as u8,
                ((((v>>5)&63)*255+31)/63) as u8,
                (((v&31)*255+15)/31) as u8,255]);
        }
    }
    fn shadow(&mut self,x:i64,y:usize) {self.shadow_writes+=1;self.put(x,y,[0,0]);}
    fn shadow_run(&mut self,first:i64,y:usize,lo:i64,hi:i64,phase:i64) {
        if self.full_shadows {
            for i in lo..hi { self.shadow_coverage(first+i,y,[0,0],(i-phase).rem_euclid(2)==0); }
        } else {
            for i in (lo+((phase-lo).rem_euclid(2))..hi).step_by(2) {self.shadow(first+i,y);}
        }
    }
}
impl<'a> MaskTarget<'a> {
    // RG = exact packed background, B = reserved ownership bookkeeping,
    // A = 128/129 distinguish unchanged/black legacy checker samples.
    fn shadow_coverage(&mut self,x:i64,y:usize,mut background:[u8;2],painted:bool) {
        if x<0 || x>=self.layout.width as i64 || y>=self.height() {return;}
        let (x,y)=(x as u32,y as u32);
        self.wrote=true;self.shadow_writes+=1;
        self.min_x=self.min_x.min(x);self.min_y=self.min_y.min(y);
        self.max_x=self.max_x.max(x);self.max_y=self.max_y.max(y);
        if let Some((r,bytes))=self.region.as_mut() {
            if x<r.x || y<r.y || x>=r.x+r.width || y>=r.y+r.height {self.escaped=true;return;}
            let i=(((y-r.y)*r.width+x-r.x)*4) as usize;
            // Repeated shadow runs within one sprite: retain the original
            // underlay when the next run sees the previous checker result.
            let prior=bytes[i+3];
            if prior==SHADOW_UNPAINTED || prior==SHADOW_PAINTED {
                let previous=[bytes[i],bytes[i+1]];
                let expected=if prior==SHADOW_PAINTED {[0,0]} else {previous};
                if background==expected {background=previous;}
            }
            // If an earlier run already painted this pixel black, the
            // final legacy expectation is still black even on a gap.
            let painted=painted || prior==SHADOW_PAINTED;
            bytes[i..i+4].copy_from_slice(&[background[0],background[1],0,
                if painted {SHADOW_PAINTED} else {SHADOW_UNPAINTED}]);
        }
    }
    fn new(layout:NckSurfaceLayout,region:Option<(NckGpuSprite,&'a mut [u8])>)->Self {
        Self {layout,min_x:u32::MAX,min_y:u32::MAX,max_x:0,max_y:0,wrote:false,shadow_writes:0,region,escaped:false,full_shadows:false}
    }
}
/// Generate a tight RGBA8 mask for RGB565 parity. Two bounded passes preserve
/// clipping, opaque black shadows and outline writes outside the nominal sprite.
/// 2 = nonempty mask, 1 = no writes, 0 = rejected (ignore output).
/// Safety: pointers must be valid, disjoint and aligned for their stated sizes.
#[no_mangle]
pub unsafe extern "C" fn t5c_nck_mask_rgba(data:*const u8,data_len:usize,palette:*const u8,palette_len:usize,
    layout:*const NckSurfaceLayout,params:*const NckDrawParams,output:*mut u8,output_len:usize,meta:*mut NckGpuSprite)->i32 {
    if data.is_null() || palette.is_null() || output.is_null() || layout.is_null() || params.is_null() || meta.is_null()
        || layout as usize%std::mem::align_of::<NckSurfaceLayout>()!=0
        || params as usize%std::mem::align_of::<NckDrawParams>()!=0
        || meta as usize%std::mem::align_of::<NckGpuSprite>()!=0
        || data_len==0 || data_len>1024*1024 || palette_len!=PALETTE_SIZE || output_len>512*512*4 {return 0;}
    let l=unsafe {*layout};let p=unsafe {&*params};
    unsafe {*meta=NckGpuSprite::default()};
    if l.width==0 || l.height==0 || l.width>8192 || l.height>8192 || l.pitch<l.width*2 || l.pitch>32768
        || l.base_mod4>3 || p.sprite_height>512 || p.down!=[3,2,3] || p.up!=[11,5,0] {return 0;}
    let data=unsafe {slice::from_raw_parts(data,data_len)};
    let palette=unsafe {slice::from_raw_parts(palette,palette_len)};
    let mut bounds=MaskTarget::new(l,None);
    match draw(data,palette,&mut bounds,p) {None=>return 0,Some(false)=>return 1,Some(true)=>{}}
    let r=NckGpuSprite {x:bounds.min_x,y:bounds.min_y,width:bounds.max_x-bounds.min_x+1,
        height:bounds.max_y-bounds.min_y+1,shadow_writes:bounds.shadow_writes};
    if r.width>512 || r.height>512 {return 0;}
    let n=(r.width*r.height*4) as usize;
    if n>output_len {return 0;}
    let bytes=unsafe {slice::from_raw_parts_mut(output,n)};
    bytes.fill(0);
    let mut mask=MaskTarget::new(l,Some((r,bytes)));
    if draw(data,palette,&mut mask,p)!=Some(true) || mask.escaped || mask.shadow_writes!=r.shadow_writes {return 0;}
    unsafe {*meta=r};2
}


// Normal/mirror capture: one run traversal writes the legacy CPU reference
// and its GPU mask together. The mask is initially bounded by clipping, then
// compacted in place to the exact written rectangle. CPU-only shadows are
// preserved; callers may simply discard a mask containing them.
struct FusedTarget<'a,'b> {
    cpu: Target<'a>,
    mask: MaskTarget<'b>,
    modern:bool,
}
impl PixelTarget for FusedTarget<'_,'_> {
    fn width(&self)->usize {self.cpu.width()}
    fn height(&self)->usize {self.cpu.height()}
    fn valid(&self)->bool {self.cpu.valid()}
    fn wrote(&self)->bool {self.cpu.wrote() || (self.modern && self.mask.wrote())}
    fn aligned4(&self,x:i64,y:usize)->bool {self.cpu.aligned4(x,y)}
    fn initialized_pixel(&self,x:usize,y:usize)->Option<u16> {self.cpu.initialized_pixel(x,y)}
    fn put(&mut self,x:i64,y:usize,color:[u8;2]) {
        self.cpu.put(x,y,color);
        self.mask.put(x,y,color);
    }
    fn shadow(&mut self,x:i64,y:usize) {
        self.cpu.shadow(x,y);
        self.mask.shadow(x,y);
    }
    fn shadow_run(&mut self,first:i64,y:usize,lo:i64,hi:i64,phase:i64) {
        if !self.modern {
            for i in (lo+((phase-lo).rem_euclid(2))..hi).step_by(2) {self.shadow(first+i,y);}
            return;
        }
        // Only the explicit initialized pre-light capture path may read.
        // lo/hi are physically clipped; y was checked by draw().
        for i in lo..hi {
            let x=first+i;
            let at=y*self.cpu.pitch+x as usize*2;
            let background=unsafe {[self.cpu.bytes[at].assume_init(),self.cpu.bytes[at+1].assume_init()]};
            let painted=(i-phase).rem_euclid(2)==0;
            self.mask.shadow_coverage(x,y,background,painted);
            if painted {self.cpu.shadow(x,y);}
        }
    }
}

fn clipped_mask_rect(p:&NckDrawParams,width:usize,height:usize)->Option<NckGpuSprite> {
    if p.flags & !MIRROR != 0 || p.sprite_height==0 || p.sprite_height>512 ||
        p.clip_start<0 || p.clip_end<=p.clip_start || p.clip_bottom<=p.clip_top ||
        p.down!=[3,2,3] || p.up!=[11,5,0] {return None;}
    let span=i64::from(p.clip_end)-i64::from(p.clip_start);
    let anchor=i64::from(p.anchor_x);
    let (left,right)=if p.flags&MIRROR!=0 {(anchor-span,anchor)} else {(anchor,anchor+span)};
    let x=left.max(0);let r=right.min(width as i64);
    let y=i64::from(p.anchor_y).max(i64::from(p.clip_top)).max(0);
    let b=(i64::from(p.anchor_y)+i64::from(p.sprite_height)).min(i64::from(p.clip_bottom)).min(height as i64);
    if r<=x || b<=y || r-x>512 || b-y>512 {return None;}
    Some(NckGpuSprite{x:x as u32,y:y as u32,width:(r-x) as u32,height:(b-y) as u32,shadow_writes:0})
}

/// 2 = drew pixels, 1 = valid no-op, 0 = malformed stream (possibly partial
/// CPU writes), -1 = unsupported capture (no CPU writes, caller draws normally).
/// On a successful CPU draw, a zero-size meta means capture is unavailable.
/// Safety: all ranges must be valid, disjoint, and aligned for typed pointers;
/// Destination may be uninitialized unless CAPTURE_ALPHA_SHADOW is set:
/// that capture-only flag requires an initialized destination, and reads only
/// the visible shadow-run pixels. The CPU checker stays byte-for-byte intact.
/// CAPTURE_UNDERLAY also requires initialized destination, and appends the
/// compact exact original RGB565 rectangle after the RGBA mask (6 bytes/pixel).
/// A visible shadow-only gap may produce capture status 2 even if CPU made no write.
/// The independent mask ABI remains opaque-only.
#[no_mangle]
pub unsafe extern "C" fn t5c_nck_draw_capture_rgb16(
    data:*const u8,data_len:usize,palette:*const u8,palette_len:usize,
    dest:*mut u8,dest_len:usize,width:usize,height:usize,pitch:usize,
    params:*const NckDrawParams,output:*mut u8,output_len:usize,meta:*mut NckGpuSprite)->i32 {
    unsafe {draw_capture_impl(data,data_len,palette,palette_len,dest,dest_len,width,height,pitch,params,output,output_len,meta,None)}
}
#[no_mangle]
pub unsafe extern "C" fn t5c_nck_draw_capture_layer_rgb16(
    data:*const u8,data_len:usize,palette:*const u8,palette_len:usize,dest:*mut u8,dest_len:usize,
    width:usize,height:usize,pitch:usize,params:*const NckDrawParams,output:*mut u8,output_len:usize,meta:*mut NckGpuSprite,
    cells:*mut ShadowCell,len:usize,w:u32,h:u32,dynamic:u32)->i32 {
    let Some(mut layer)= (unsafe {shadow_layer(cells,len,w,h,dynamic,width,height)}) else {return -1;};
    unsafe {draw_capture_impl(data,data_len,palette,palette_len,dest,dest_len,width,height,pitch,params,output,output_len,meta,Some(&mut layer))}
}
unsafe fn draw_capture_impl(data:*const u8,data_len:usize,palette:*const u8,palette_len:usize,
    dest:*mut u8,dest_len:usize,width:usize,height:usize,pitch:usize,params:*const NckDrawParams,
    output:*mut u8,output_len:usize,meta:*mut NckGpuSprite,layer:Option<&mut ShadowLayer<'_>>)->i32 {
    if data.is_null() || palette.is_null() || dest.is_null() || params.is_null() ||
        output.is_null() || meta.is_null() ||
        params as usize%std::mem::align_of::<NckDrawParams>()!=0 ||
        meta as usize%std::mem::align_of::<NckGpuSprite>()!=0 {return -1;}
    unsafe {*meta=NckGpuSprite::default()};
    if data_len==0 || data_len>1024*1024 || dest_len>isize::MAX as usize ||
        palette_len!=PALETTE_SIZE || width==0 || height==0 || width>8192 || height>8192 ||
        pitch<width*2 || pitch>32768 || output_len>512*512*6 ||
        image_len(width,height,pitch,2).map_or(true,|n|n>dest_len) {return -1;}
    let mut p=unsafe {*params};
    let modern=p.flags&CAPTURE_ALPHA_SHADOW!=0;
    let underlay=p.flags&CAPTURE_UNDERLAY!=0;
    if !underlay && output_len>512*512*4 {return -1;}
    p.flags&=!(CAPTURE_ALPHA_SHADOW|CAPTURE_UNDERLAY);
    if p.flags&!MIRROR!=0 || p.sprite_height>512 || p.down!=[3,2,3] || p.up!=[11,5,0] {return -1;}
    let data=unsafe {slice::from_raw_parts(data,data_len)};
    let palette=unsafe {slice::from_raw_parts(palette,palette_len)};
    let layout=NckSurfaceLayout{width:width as u32,height:height as u32,pitch:pitch as u32,base_mod4:(dest as usize&3) as u32};
    let rect=match clipped_mask_rect(&p,width,height) {
        Some(r)=>r,
        None if modern || underlay=>{
            // A broad clip can exceed scratch limits despite a small actual
            // sprite. Scan only the original run bounds, with no CPU reads.
            let mut bounds=MaskTarget::new(layout,None);bounds.full_shadows=modern;
            match draw(data,palette,&mut bounds,&p) {
                Some(true)=>{},Some(false)=>return 1,None=>return -1,
            }
            let r=NckGpuSprite{x:bounds.min_x,y:bounds.min_y,width:bounds.max_x-bounds.min_x+1,
                height:bounds.max_y-bounds.min_y+1,shadow_writes:0};
            if r.width>512 || r.height>512 {return -1;}
            r
        },
        None=>return -1,
    };
    let count=(rect.width*rect.height*4) as usize;
    let total=count+if underlay {count/2} else {0};
    if total>output_len {return -1;}
    // Caller guarantees complete initialized prelight pixels only with this
    // flag. Copy exact bounded original rows before any CPU sprite write.
    if underlay {
        for y in 0..rect.height as usize {
            let from=(rect.y as usize+y)*pitch+rect.x as usize*2;
            let to=count+y*rect.width as usize*2;
            unsafe {std::ptr::copy_nonoverlapping(dest.add(from),output.add(to),rect.width as usize*2);}
        }
    }
    let bytes=unsafe {slice::from_raw_parts_mut(dest.cast::<MaybeUninit<u8>>(),dest_len)};
    let mask_bytes=unsafe {slice::from_raw_parts_mut(output,count)};
    mask_bytes.fill(0);
    let mut target=FusedTarget{cpu:Target{bytes,width,height,pitch,wrote:false},
        mask:MaskTarget::new(layout,Some((rect,mask_bytes))),modern};
    match draw_tracked(data,palette,&mut target,&p,layer) {
        None=>return 0,
        Some(false)=>return 1,
        Some(true)=>{}
    }
    let mask=&mut target.mask;
    // Even if a future clipping change escapes the conservative rectangle,
    // the historical CPU result is already available. Never publish that mask.
    if mask.escaped || !mask.wrote {return 2;}
    let r=NckGpuSprite{x:mask.min_x,y:mask.min_y,width:mask.max_x-mask.min_x+1,
        height:mask.max_y-mask.min_y+1,shadow_writes:mask.shadow_writes};
    if let Some((_,bytes))=mask.region.as_mut() {
        let row=(r.width*4) as usize;
        for yy in 0..r.height {
            let from=(((r.y-rect.y+yy)*rect.width+r.x-rect.x)*4) as usize;
            bytes.copy_within(from..from+row,yy as usize*row);
        }
        unsafe {*meta=r};
    }
    if underlay {
        // The mask borrow ended above; compact the original matching RGB565
        // rectangle into the tail immediately after the compact RGBA mask.
        let out=unsafe {slice::from_raw_parts_mut(output,total)};
        let base=(r.width*r.height*4) as usize;
        let row=(r.width*2) as usize;
        for yy in 0..r.height {
            let from=count+(((r.y-rect.y+yy)*rect.width+r.x-rect.x)*2) as usize;
            out.copy_within(from..from+row,base+yy as usize*row);
        }
    }
    2
}

#[cfg(test)]
mod tests {
    use super::*;

    fn params() -> NckDrawParams {
        NckDrawParams { anchor_x: 1, anchor_y: 0, clip_start: 0, clip_end: 7,
            clip_top: 0, clip_bottom: 2, sprite_height: 2, flags: 0,
            outline_color: 0x1234, down: [3, 2, 3], up: [11, 5, 0] }
    }

    fn palette() -> [u8; PALETTE_SIZE] {
        let mut p = [0; PALETTE_SIZE];
        for (i, c) in p.chunks_exact_mut(3).enumerate() {
            c.copy_from_slice(&[i as u8, (255 - i) as u8, (i * 13) as u8]);
        }
        p
    }

    fn abi(data: &[u8], palette: &[u8], dest: &mut [u8],
        w: usize, h: usize, pitch: usize, p: &NckDrawParams) -> i32 {
        unsafe { t5c_nck_draw_rgb16(data.as_ptr(), data.len(), palette.as_ptr(),
            palette.len(), dest.as_mut_ptr(), dest.len(), w, h, pitch, p) }
    }

    // Standalone reference matching the original inner loops: same advance,
    // adjusted skip, old clipping expression and outline pointer convention.
    // Clamp actual writes to physical bounds as the new adapter does.
    fn reference(data: &[u8], palette: &[u8], dest: &mut [u8], base: usize,
        w: usize, h: usize, pitch: usize, p: &NckDrawParams) {
        let mut i = 0;
        let mut y = i64::from(p.anchor_y);
        let mut rows = 0;
        let mirror = p.flags & MIRROR != 0;
        let mut put = |x: i64, y: i64, color: u16| {
            if x >= 0 && x < w as i64 && y >= 0 && y < h as i64 {
                let offset = y as usize * pitch + x as usize * 2;
                dest[offset..offset+2].copy_from_slice(&color.to_le_bytes());
            }
        };
        while rows < p.sprite_height && y < i64::from(p.clip_bottom) && y < h as i64 {
            let adv = i64::from(u16::from_le_bytes([data[i], data[i+1]]));
            let original = i64::from(data[i+2])*4 + i64::from(data[i+3]);
            let shadow = data[i+4] == 1;
            i += 5;
            let mut adv = adv;
            let mut skip = i64::from(p.clip_start);
            if skip != 0 {
                if adv > skip { adv -= skip; skip = 0; }
                else { skip -= adv; adv = 0; }
            }
            if y >= 0 && y >= i64::from(p.clip_top)
                && adv < i64::from(p.clip_end) - i64::from(p.clip_start) {
                let n = original.min(i64::from(p.clip_end)
                    - (i64::from(p.clip_start) - skip) - adv);
                let mut x = if mirror { i64::from(p.anchor_x) - adv - 1 }
                    else { i64::from(p.anchor_x) + adv };
                if n > skip {
                    if shadow {
                        if !mirror && p.flags & (OVERLAP | INVISIBLE) == 0 {
                            let mut count = n - skip;
                            let ptr_mod = (base as i64 + y * pitch as i64 + x * 2).rem_euclid(4);
                            if count > 1 && ((y % 2 == 0 && ptr_mod != 0) || (y % 2 != 0 && ptr_mod == 0)) {
                                x += 1;
                                count -= 1;
                            }
                            while count > 0 { put(x,y,0); x += 2; count -= 2; }
                        }
                    } else {
                        let step = if mirror { -1 } else { 1 };
                        if p.flags & INVISIBLE == 0 {
                            for j in 0..n-skip {
                                let pi = usize::from(data[i + (skip+j) as usize])*3;
                                let mut c = 0u32;
                                for k in 0..3 {
                                    c = c.wrapping_add((u32::from(palette[pi+k]) >> p.down[k]) << p.up[k]);
                                }
                                put(x+j*step, y, c as u16);
                            }
                        }
                        if p.flags & OUTLINE != 0 {
                            if n == original { put(x,y,p.outline_color as u16); }
                            if mirror {
                                if skip == 0 { put(x-n,y,p.outline_color as u16); }
                            } else { put(x+n-skip-1,y,p.outline_color as u16); }
                        }
                    }
                }
            }
            if !shadow { i += original as usize; }
            let next = data[i];
            i += 1;
            if next == 0 { break; }
            if next == 2 { y += 1; rows += 1; }
        }
    }

    #[test]
    fn compares_normal_mirror_clipped_and_effects_to_legacy() {
        let data = [
            0,0,0,2,0,10,20,1,
            2,0,0,3,1,1,
            5,0,0,1,1,1,
            6,0,0,2,0,40,50,2,
            1,0,1,2,0,60,70,80,90,100,110,1,
            7,0,0,1,1,0,
        ];
        let pal = palette();
        // Compare for both byte alignments/pitches, clipped source runs,
        // shadow parity, invisible outlines, left/right overflow and RGB555.
        for pitch in [20, 22] {
            for offset in 0..=2 {
                for x in -2..=10 {
                    for y in -1..=1 {
                        for start in 0..=3 {
                            for end in [4, 7, 9] {
                                for flags in 0..16 {
                                    let mut p = params();
                                    p.anchor_x=x; p.anchor_y=y; p.clip_start=start; p.clip_end=end;
                                    p.flags=flags;
                                    if flags % 3 == 0 { p.down=[3,3,3]; p.up=[10,5,0]; }
                                    let mut actual = vec![0x5a; pitch * 3 + 4];
                                    let mut expected = actual.clone();
                                    let base = actual[offset..].as_ptr() as usize & 3;
                                    reference(&data,&pal,&mut expected[offset..],base,9,3,pitch,&p);
                                    assert_ne!(abi(&data,&pal,&mut actual[offset..],9,3,pitch,&p),0);
                                    assert_eq!(actual,expected,"x={x} y={y} start={start} end={end} flags={flags}");
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    #[test]
    fn single_shadow_mirror_and_padding() {
        let data = [1,0,0,1,1,0];
        let pal=palette();
        let mut p=params();
        let mut dst=[0x5a;20];
        assert_eq!(abi(&data,&pal,&mut dst,4,2,10,&p),2);
        assert_eq!(dst[4..6],[0,0]);
        assert_eq!(dst[8..10],[0x5a;2]);
        p.flags=MIRROR;
        assert_eq!(abi(&data,&pal,&mut dst,4,2,10,&p),1);
    }

    #[test]
    fn invalid_source_and_geometry_are_bounded() {
        let pal=palette();
        let p=params();
        let data=[0,0,0,2,0,10,20,0];
        let mut dst=[0x5a;20];
        for len in 0..data.len() {
            assert_eq!(abi(&data[..len],&pal,&mut dst,4,2,10,&p),0);
            assert_eq!(dst,[0x5a;20]);
        }
        assert_eq!(abi(&data,&pal,&mut dst,4,2,7,&p),0);
        assert_eq!(abi(&data,&pal,&mut dst[..12],4,2,10,&p),0);
        assert_eq!(dst,[0x5a;20]);
    }
    #[test]
    fn rgba_mask_matches_cpu_runs_and_preserves_transparent_holes() {
        let data=[0,0,0,2,0,0,20,1, 2,0,0,3,1,1, 6,0,0,2,0,40,50,2,
                  1,0,1,2,0,60,70,80,90,100,110,1, 7,0,0,1,1,0];
        let mut pal=palette();pal[..3].fill(0);
        let mut mask=vec![0;512*512*4];
        assert_eq!(std::mem::size_of::<NckSurfaceLayout>(),16);
        assert_eq!(std::mem::size_of::<NckGpuSprite>(),20);
        for pitch in [20,22] { for offset in [0,2] { for flags in 0..16 {
            for x in [-2,1,8,10] { for start in [0,2] {
                let mut p=params();p.flags=flags;p.anchor_x=x;p.clip_start=start;
                let mut actual=vec![0x5a;pitch*3+4];let mut expected=actual.clone();
                let l=NckSurfaceLayout {width:9,height:3,pitch:pitch as u32,base_mod4:(actual[offset..].as_ptr() as usize&3) as u32};
                let mut r=NckGpuSprite::default();
                let cpu=abi(&data,&pal,&mut actual[offset..],9,3,pitch,&p);
                let gpu=unsafe {t5c_nck_mask_rgba(data.as_ptr(),data.len(),pal.as_ptr(),pal.len(),&l,&p,mask.as_mut_ptr(),mask.len(),&mut r)};
                assert_eq!(cpu,gpu);
                for yy in 0..r.height {for xx in 0..r.width {
                    let i=((yy*r.width+xx)*4) as usize;
                    if mask[i+3]==0 {continue;} assert_eq!(mask[i+3],255);
                    let v=((u16::from(mask[i])>>3)<<11)|((u16::from(mask[i+1])>>2)<<5)|(u16::from(mask[i+2])>>3);
                    let j=offset+(r.y+yy) as usize*pitch+(r.x+xx) as usize*2;
                    expected[j..j+2].copy_from_slice(&v.to_le_bytes());
                }}
                assert_eq!(actual,expected,"flags={flags} x={x} clip={start} pitch={pitch} offset={offset}");
            }}
        }}}
    }


    #[test]
    fn fused_nck_matches_old_cpu_and_tight_mask_byte_for_byte() {
        let data=[0,0,0,2,0,0,20,1, 2,0,0,3,1,1, 6,0,0,2,0,40,50,2,
                  1,0,1,2,0,60,70,80,90,100,110,1, 7,0,0,1,1,0];
        let mut pal=palette();pal[..3].fill(0);
        let mut old_mask=vec![0xcc;512*512*4];
        let mut new_mask=vec![0xdd;512*512*4];
        let mut compared=0;
        for pitch in [20,22] {for offset in [0,2] {for flags in [0,MIRROR] {
            for x in -2..=11 {for y in -1..=2 {for start in [0,2,5] {for end in [4,8,11] {
                let mut p=params();p.flags=flags;p.anchor_x=x;p.anchor_y=y;p.clip_start=start;p.clip_end=end;p.clip_bottom=3;
                let mut old=vec![0x5a;pitch*3+4];let mut new=old.clone();
                let l=NckSurfaceLayout{width:9,height:3,pitch:pitch as u32,base_mod4:(old[offset..].as_ptr() as usize&3) as u32};
                assert_eq!(l.base_mod4,(new[offset..].as_ptr() as usize&3) as u32);
                let mut a=NckGpuSprite::default();let mut b=NckGpuSprite::default();
                let cpu=abi(&data,&pal,&mut old[offset..],9,3,pitch,&p);
                let legacy=unsafe {t5c_nck_mask_rgba(data.as_ptr(),data.len(),pal.as_ptr(),pal.len(),&l,&p,old_mask.as_mut_ptr(),old_mask.len(),&mut a)};
                let fused=unsafe {t5c_nck_draw_capture_rgb16(data.as_ptr(),data.len(),pal.as_ptr(),pal.len(),new[offset..].as_mut_ptr(),new.len()-offset,9,3,pitch,&p,new_mask.as_mut_ptr(),new_mask.len(),&mut b)};
                if fused==-1 {assert!(new.iter().all(|&v|v==0x5a));continue;}
                compared+=1;
                assert_eq!(cpu,fused);
                assert_eq!(legacy,fused);
                assert_eq!(old,new,"flags={flags} x={x} y={y} start={start} end={end}");
                assert_eq!((a.x,a.y,a.width,a.height,a.shadow_writes),(b.x,b.y,b.width,b.height,b.shadow_writes));
                let n=(a.width*a.height*4) as usize;
                assert_eq!(&old_mask[..n],&new_mask[..n]);
            }}}}
        }}}
        assert!(compared>500);
    }
    #[test]
    fn fused_rejection_never_draws_and_malformed_stream_matches_cpu() {
        let data=[0,0,0,2,0,8,20,1, 2,0,0]; // valid first run then truncated
        let pal=palette();let mut p=params();
        let mut old=vec![0x5a;40];let mut new=old.clone();
        let mut output=[0u8;512];let mut meta=NckGpuSprite::default();
        for flags in [OUTLINE,INVISIBLE,OVERLAP] {
            p.flags=flags;
            assert_eq!(unsafe {t5c_nck_draw_capture_rgb16(data.as_ptr(),data.len(),pal.as_ptr(),pal.len(),new.as_mut_ptr(),new.len(),7,2,20,&p,output.as_mut_ptr(),output.len(),&mut meta)},-1);
            assert_eq!(old,new);
        }
        p.flags=0;
        assert_eq!(unsafe {t5c_nck_draw_capture_rgb16(data.as_ptr(),data.len(),pal.as_ptr(),pal.len(),new.as_mut_ptr(),new.len(),7,2,20,&p,output.as_mut_ptr(),1,&mut meta)},-1);
        assert_eq!(old,new);
        let cpu=abi(&data,&pal,&mut old,7,2,20,&p);
        assert_eq!(cpu,0);
        assert_eq!(unsafe {t5c_nck_draw_capture_rgb16(data.as_ptr(),data.len(),pal.as_ptr(),pal.len(),new.as_mut_ptr(),new.len(),7,2,20,&p,output.as_mut_ptr(),output.len(),&mut meta)},cpu);
        assert_eq!(old,new);
        assert_eq!(meta.width,0);
    }


    #[test]
    fn common_shadow_tracker_preserves_checker_and_unions_soft_shadow() {
        let data=[0,0,0,4,1,0];
        let mut pal=palette();pal[..3].fill(0);
        let mut p=params();p.anchor_x=0;p.anchor_y=0;p.clip_end=4;p.clip_bottom=1;p.sprite_height=1;
        let mut pixels=[0xef,0x7b,0xff,0xff,0xff,0xff,0xff,0xff];
        let mut expected=pixels;
        assert_eq!(abi(&data,&pal,&mut expected,4,1,8,&p),2);
        let mut cells=[ShadowCell::default();4];
        cells[0]=ShadowCell {base:65535,expected:0x7bef,opacity:160,static_opacity:160,pad:[0;2]};
        assert_eq!(unsafe {t5c_nck_draw_layer_rgb16(data.as_ptr(),data.len(),pal.as_ptr(),pal.len(),
            pixels.as_mut_ptr(),pixels.len(),4,1,8,&p,cells.as_mut_ptr(),4,4,1,1)},2);
        assert_eq!(pixels,expected);
        assert_eq!(cells[0].base,65535);assert_eq!(cells[0].opacity,160);assert_eq!(cells[0].static_opacity,160);
        assert_eq!(cells[1].opacity,128);assert_eq!(cells[1].static_opacity,0);
        for (c,b) in cells.iter().zip(pixels.chunks_exact(2)) {assert_eq!(c.expected,u16::from_le_bytes([b[0],b[1]]));}
        let opaque=[0,0,0,1,0,0,0];
        assert_eq!(unsafe {t5c_nck_draw_layer_rgb16(opaque.as_ptr(),opaque.len(),pal.as_ptr(),pal.len(),
            pixels.as_mut_ptr(),pixels.len(),4,1,8,&p,cells.as_mut_ptr(),4,4,1,0)},2);
        assert_eq!(cells[0].opacity,0,"later true black pixel must occlude a shadow");
    }
    #[test]
    fn alpha_shadow_full_run_keeps_cpu_checker_and_exact_underlay() {
        // Four shadow pixels, a true black opaque write, and a second shadow
        // row. Include the broad-clip fallback, clipping and pitched surfaces.
        let data=[0,0,0,4,1,1, 4,0,0,1,0,0,2, 0,0,0,4,1,0];
        let mut pal=palette();pal[..3].fill(0);
        let mut mask=vec![0;512*512*4];
        for width in [9usize,640] {for offset in [0,2] {for x in [-2,1,7] {
            let pitch=width*2+2;
            let mut p=params();p.anchor_x=x;p.clip_end=width as i32;
            let mut dst=vec![0;pitch*2+4];
            for i in 0..pitch {dst[i*2..i*2+2].copy_from_slice(&((i as u16).wrapping_mul(17)|0x4000).to_le_bytes());}
            let original=dst.clone();
            let legacy=abi(&data,&pal,&mut dst[offset..],width,2,pitch,&p);
            let expected=dst.clone();dst.copy_from_slice(&original);
            let mut meta=NckGpuSprite::default();
            p.flags=CAPTURE_ALPHA_SHADOW;
            let status=unsafe {t5c_nck_draw_capture_rgb16(data.as_ptr(),data.len(),pal.as_ptr(),pal.len(),
                dst[offset..].as_mut_ptr(),dst.len()-offset,width,2,pitch,&p,mask.as_mut_ptr(),mask.len(),&mut meta)};
            assert_eq!(legacy,2);assert_eq!(status,2);
            assert_eq!(dst,expected,"CPU fallback parity width={width}, x={x}, offset={offset}");
            let mut covered=0;let mut opaque=0;
            for y in 0..meta.height {for x in 0..meta.width {
                let i=((y*meta.width+x)*4) as usize;
                let at=offset+(meta.y+y) as usize*pitch+(meta.x+x) as usize*2;
                match mask[i+3] {
                    SHADOW_UNPAINTED | SHADOW_PAINTED=>{
                        covered+=1;
                        assert_eq!(&mask[i..i+2],&original[at..at+2]);
                        if mask[i+3]==SHADOW_PAINTED {assert_eq!(&dst[at..at+2],&[0,0]);}
                        else {assert_eq!(&dst[at..at+2],&original[at..at+2]);}
                    },
                    255=>{opaque+=1;assert_eq!(&mask[i..i+3],&[0,0,0]);},
                    0=>{},
                    other=>panic!("unexpected coverage {other}"),
                }
            }}
            assert_eq!(covered,meta.shadow_writes);
            assert!(covered>=4);assert!(opaque<=1);
        }}}
    }
    #[test]
    fn fused_layer_underlay_preserves_exact_original_pitched_rectangle() {
        // Four shadow pixels, a true black opaque write, and a second shadow
        // row. Include the broad-clip fallback, clipping and pitched surfaces.
        let data=[0,0,0,4,1,1, 4,0,0,1,0,0,2, 0,0,0,4,1,0];
        let mut pal=palette();pal[..3].fill(0);
        let mut mask=vec![0;512*512*6];
        for width in [9usize,640] {for offset in [0,2] {for x in [-2,1,7] {
            let pitch=width*2+2;
            let mut p=params();p.anchor_x=x;p.clip_end=width as i32;
            let mut dst=vec![0;pitch*2+4];
            for i in 0..pitch {dst[i*2..i*2+2].copy_from_slice(&((i as u16).wrapping_mul(17)|0x4000).to_le_bytes());}
            let original=dst.clone();
            let legacy=abi(&data,&pal,&mut dst[offset..],width,2,pitch,&p);
            let expected=dst.clone();dst.copy_from_slice(&original);
            let mut meta=NckGpuSprite::default();
            p.flags=CAPTURE_ALPHA_SHADOW|CAPTURE_UNDERLAY;
            let status=unsafe {t5c_nck_draw_capture_rgb16(data.as_ptr(),data.len(),pal.as_ptr(),pal.len(),
                dst[offset..].as_mut_ptr(),dst.len()-offset,width,2,pitch,&p,mask.as_mut_ptr(),mask.len(),&mut meta)};
            assert_eq!(legacy,2);assert_eq!(status,2);
            assert_eq!(dst,expected,"CPU fallback parity width={width}, x={x}, offset={offset}");
            let mut covered=0;let mut opaque=0;
            for y in 0..meta.height {for x in 0..meta.width {
                let i=((y*meta.width+x)*4) as usize;
                let at=offset+(meta.y+y) as usize*pitch+(meta.x+x) as usize*2;
                let under=(meta.width*meta.height*4) as usize+((y*meta.width+x)*2) as usize;
                assert_eq!(&mask[under..under+2],&original[at..at+2],"compacted underlay");

                match mask[i+3] {
                    SHADOW_UNPAINTED | SHADOW_PAINTED=>{
                        covered+=1;
                        assert_eq!(&mask[i..i+2],&original[at..at+2]);
                        if mask[i+3]==SHADOW_PAINTED {assert_eq!(&dst[at..at+2],&[0,0]);}
                        else {assert_eq!(&dst[at..at+2],&original[at..at+2]);}
                    },
                    255=>{opaque+=1;assert_eq!(&mask[i..i+3],&[0,0,0]);},
                    0=>{},
                    other=>panic!("unexpected coverage {other}"),
                }
            }}
            assert_eq!(covered,meta.shadow_writes);
            assert!(covered>=4);assert!(opaque<=1);
        }}}
    }
}
