// Offscreen parity probe for ordered, clipped RAW and NCK draws on the pre-light world
// surface. Never writes to the live CPU surface or to the presentation layer.
use crate::{native_frame::{self, NativeFramePipeline}, pixels::{self, PackedFormat},
            sprite_gpu::SpriteLayer, sprite_layer::{self, Placement}};
use std::{collections::VecDeque, sync::mpsc, time::{Duration, Instant}};

const OUTPUT: wgpu::TextureFormat = wgpu::TextureFormat::Rgba8Unorm;
const RGB565: PackedFormat = PackedFormat {bits:16, red:0xf800, green:0x07e0, blue:31};

#[repr(C)]
#[derive(Default, Debug)]
pub struct ProbeResult {
    pub mismatches: u32,
    pub cpu_changed: u32,
    pub transparent: u32,
}

pub const MAX_DRAWS:usize=8;
const MAX_FRAME_SIDE:u32=2048;
pub const MAX_SPRITE_BYTES:usize=MAX_DRAWS*512*512*2;
pub const MAX_MIXED_BYTES:usize=MAX_DRAWS*512*512*4;
#[repr(C)]
#[derive(Clone,Copy,Debug,Default)]
pub struct ProbeDraw {
    pub offset:u32,pub length:u32,pub width:u32,pub height:u32,
    pub x:u32,pub y:u32,pub keyed:u32,pub low:u32,pub high:u32,
}
#[repr(C)]
#[derive(Clone,Copy,Debug,Default)]
pub struct MixedProbeDraw {
    pub offset:u32,pub length:u32,pub width:u32,pub height:u32,pub x:u32,pub y:u32,
    pub format:u32,pub keyed:u32,pub low:u32,pub high:u32,pub flags:u32,pub shadow_writes:u32,
}
impl From<ProbeDraw> for MixedProbeDraw {
    fn from(d:ProbeDraw)->Self {Self {offset:d.offset,length:d.length,width:d.width,height:d.height,x:d.x,y:d.y,
        keyed:d.keyed,low:d.low,high:d.high,..Default::default()}}
}
pub fn frame_bytes(w:u32,h:u32)->Option<usize> {
    if w>MAX_FRAME_SIDE || h>MAX_FRAME_SIDE {return None;}
    pixels::required_bytes(w,h,(w as usize).checked_mul(2)?,16)
}

fn validate_draws(draws:&[ProbeDraw],pixel_len:usize,w:u32,h:u32)->Result<(),String> {
    if draws.is_empty() || draws.len()>MAX_DRAWS || pixel_len>MAX_SPRITE_BYTES {
        return Err("invalid world batch draw count/length".into());
    }
    let mut offset=0usize;
    for d in draws {
        if d.offset as usize!=offset || required_bytes(d.width,d.height)!=Some(d.length as usize) ||
            d.x.checked_add(d.width).map_or(true,|x|x>w) ||
            d.y.checked_add(d.height).map_or(true,|y|y>h) || d.keyed>1 {
            return Err("invalid world batch sprite geometry/offset".into());
        }
        offset=offset.checked_add(d.length as usize).ok_or("world batch byte overflow")?;
        if offset>pixel_len {return Err("truncated world batch pixels".into());}
    }
    if offset!=pixel_len {return Err("unused world batch pixels".into());}
    Ok(())
}

fn validate_mixed(draws:&[MixedProbeDraw],sprites:&[u8],w:u32,h:u32)->Result<(),String> {
    if draws.is_empty() || draws.len()>MAX_DRAWS || sprites.len()>MAX_MIXED_BYTES {
        return Err("invalid mixed world draw count/length".into());
    }
    let mut offset=0usize;
    for d in draws {
        let n=required_bytes(d.width,d.height).and_then(|n|n.checked_mul(if d.format==1 {2} else {1}));
        if d.format>1 || d.keyed>1 || (d.format==1 && (d.keyed!=0 || d.flags>15)) ||
            (d.format==0 && (d.flags!=0 || d.shadow_writes!=0)) ||
            d.offset as usize!=offset || n!=Some(d.length as usize) ||
            d.x.checked_add(d.width).map_or(true,|x|x>w) || d.y.checked_add(d.height).map_or(true,|y|y>h) {
            return Err("invalid mixed world geometry/offset/format".into());
        }
        let end=offset.checked_add(d.length as usize).ok_or("mixed world byte overflow")?;
        let input=sprites.get(offset..end).ok_or("truncated mixed world pixels")?;
        if d.format==1 && input.chunks_exact(4).any(|p|p[3]!=0 && p[3]!=255) {
            return Err("invalid NCK coverage alpha".into());
        }
        offset=end;
    }
    if offset!=sprites.len() {return Err("unused mixed world pixels".into());}
    Ok(())
}

// A guard, not a fallback compositor: validate only, and pack the ACTUAL
// GPU channels. All source colors must be exact historical RGB565 expansions.
// Opaque black is a real write, while alpha=0 must preserve the prior pixel.
fn checked_nck_patch(before:&[u8],mask:&[u8],rgba:&[u8])->Result<Vec<u8>,String> {
    if before.len()%2!=0 || before.len().checked_mul(2)!=Some(mask.len()) || rgba.len()!=mask.len() {
        return Err("invalid live GPU patch verification lengths".into());
    }
    let mut result=Vec::with_capacity(before.len());
    fn expand(v:u16)->[u8;4] {
        let v=u32::from(v);
        [(((v>>11)*255+15)/31) as u8,((((v>>5)&63)*255+31)/63) as u8,(((v&31)*255+15)/31) as u8,255]
    }
    for (i,((old,m),actual)) in before.chunks_exact(2).zip(mask.chunks_exact(4)).zip(rgba.chunks_exact(4)).enumerate() {
        let v=((u16::from(actual[0])>>3)<<11)|((u16::from(actual[1])>>2)<<5)|(u16::from(actual[2])>>3);
        let expected=match m[3] {0=>expand(u16::from_le_bytes([old[0],old[1]])),255=>[m[0],m[1],m[2],255],
            _=>return Err("invalid live NCK coverage".into())};
        if actual!=expected || actual!=expand(v) {
            return Err(format!("live NCK GPU pixel {i} mismatch: actual={actual:?} expected={expected:?}"));
        }
        result.extend_from_slice(&v.to_le_bytes());
    }
    Ok(result)
}

// A readback owns its staging buffer until the map callback completes.
struct PendingReadback {
    buffer: wgpu::Buffer,
    rx: mpsc::Receiver<Result<(), wgpu::BufferAsyncError>>,
    row: u32,
    w: u32,
    h: u32,
    submitted: Instant,
}
impl PendingReadback {
    // One non-waiting poll. Only the diagnostic path calls this repeatedly.
    fn try_read(&self, device: &wgpu::Device) -> Result<Option<Vec<u8>>, String> {
        device.poll(wgpu::Maintain::Poll);
        match self.rx.try_recv() {
            Ok(Ok(())) => {},
            Ok(Err(e)) => return Err(format!("world probe readback: {e}")),
            Err(mpsc::TryRecvError::Disconnected) => return Err("world probe readback disconnected".into()),
            Err(mpsc::TryRecvError::Empty) => return Ok(None),
        }
        let data=self.buffer.slice(..).get_mapped_range();
        let mut rgba=Vec::with_capacity(self.w as usize*self.h as usize*4);
        for y in 0..self.h as usize {
            let from=y*self.row as usize;
            rgba.extend_from_slice(&data[from..from+self.w as usize*4]);
        }
        drop(data);
        self.buffer.unmap();
        Ok(Some(rgba))
    }
}

// Exact content keys: no resource pointer, digest collision, position or age
// can cause a stale result to be applied to a different world background.
#[derive(Debug)]
struct PatchKey { w:u32, h:u32, before:Vec<u8>, mask:Vec<u8> }
impl PatchKey {
    fn new(w:u32,h:u32,before:&[u8],mask:&[u8])->Self {
        Self {w,h,before:before.to_vec(),mask:mask.to_vec()}
    }
    fn matches(&self,w:u32,h:u32,before:&[u8],mask:&[u8])->bool {
        self.w==w && self.h==h && self.before.as_slice()==before && self.mask.as_slice()==mask
    }
}
struct PendingPatch { key:PatchKey, readback:PendingReadback }
struct CachedPatch { key:PatchKey, pixels:Vec<u8> }
// At most 16 entries and 8 MiB of owned input/output bytes.
const PATCH_CACHE_COUNT:usize=16;
const PATCH_CACHE_BYTES:usize=8*1024*1024;
#[derive(Default)]
struct PatchCache { entries:VecDeque<CachedPatch>, bytes:usize }
impl PatchCache {
    fn size(entry:&CachedPatch)->usize {
        entry.key.before.len()+entry.key.mask.len()+entry.pixels.len()
    }
    fn insert(&mut self,entry:CachedPatch) {
        let n=Self::size(&entry);
        if n>PATCH_CACHE_BYTES { return; }
        while self.entries.len()>=PATCH_CACHE_COUNT || self.bytes+n>PATCH_CACHE_BYTES {
            if let Some(old)=self.entries.pop_back() { self.bytes-=Self::size(&old); } else { break; }
        }
        self.bytes+=n;
        self.entries.push_front(entry);
    }
    fn copy_hit(&mut self,w:u32,h:u32,before:&[u8],mask:&[u8],out:&mut [u8])->bool {
        let Some(i)=self.entries.iter().position(|v|v.key.matches(w,h,before,mask)) else { return false; };
        let entry=self.entries.remove(i).expect("cache position");
        out.copy_from_slice(&entry.pixels);
        self.entries.push_front(entry);
        true
    }
}

pub struct WorldProbe {
    base: NativeFramePipeline,
    layer: SpriteLayer,
    live_pending: Option<PendingPatch>,
    live_cache: PatchCache,
}

pub fn required_bytes(w:u32,h:u32) -> Option<usize> {
    sprite_layer::required_bytes(w,h,(w as usize).checked_mul(2)?)
}

impl WorldProbe {
    pub fn new(device:&wgpu::Device) -> Result<Self,String> {
        Ok(Self {
            base:NativeFramePipeline::new(device,OUTPUT)?,
            layer:SpriteLayer::new(device,OUTPUT,true)?,
            live_pending:None, live_cache:PatchCache::default(),
        })
    }

    pub fn compare(&mut self, device:&wgpu::Device, queue:&wgpu::Queue,
                   before:&[u8], sprite:&[u8], after:&[u8], w:u32,h:u32,
                   key:Option<(u32,u32)>) -> Result<ProbeResult,String> {
        let bytes=required_bytes(w,h).ok_or("invalid world probe dimensions")?;
        if sprite.len()!=bytes {return Err("invalid world probe sprite length".into());}
        let (keyed,low,high)=key.map_or((0,0,0),|(low,high)|(1,low,high));
        let draw=ProbeDraw {offset:0,length:bytes as u32,width:w,height:h,x:0,y:0,keyed,low,high};
        self.compare_batch(device,queue,before,after,sprite,&[draw],w,h)
    }

    pub fn compare_batch(&mut self, device:&wgpu::Device,queue:&wgpu::Queue,
                         before:&[u8],after:&[u8],sprites:&[u8],draws:&[ProbeDraw],
                         w:u32,h:u32)->Result<ProbeResult,String> {
        validate_draws(draws,sprites.len(),w,h)?;
        let mixed:Vec<_>=draws.iter().copied().map(MixedProbeDraw::from).collect();
        self.compare_mixed(device,queue,before,after,sprites,&mixed,w,h)
    }

    // Comparing and publishing a patch share the same GPU shader submission.
    // Submission never waits for the map callback.
    fn submit_mixed(&mut self, device:&wgpu::Device,queue:&wgpu::Queue,
                    before:&[u8],sprites:&[u8],draws:&[MixedProbeDraw],
                    w:u32,h:u32)->Result<PendingReadback,String> {
        let bytes=frame_bytes(w,h).ok_or("invalid world batch dimensions")?;
        if before.len()!=bytes || w>device.limits().max_texture_dimension_2d ||
            h>device.limits().max_texture_dimension_2d {
            return Err("invalid world batch frame lengths or texture limits".into());
        }
        validate_mixed(draws,sprites,w,h)?;
        let size=wgpu::Extent3d {width:w,height:h,depth_or_array_layers:1};
        let base=device.create_texture(&wgpu::TextureDescriptor {
            label:Some("T5C world pre-light snapshot RGB565"),size,mip_level_count:1,sample_count:1,
            dimension:wgpu::TextureDimension::D2,format:native_frame::FORMAT,
            usage:wgpu::TextureUsages::TEXTURE_BINDING|wgpu::TextureUsages::COPY_DST,view_formats:&[],
        });
        native_frame::upload(queue,&base,before,w,h,w as usize*2)?;
        let base_view=base.create_view(&Default::default());
        let base_bind=device.create_bind_group(&wgpu::BindGroupDescriptor {
            label:Some("T5C world pre-light base binding"),layout:&self.base.bind_layout,
            entries:&[wgpu::BindGroupEntry {binding:0,resource:wgpu::BindingResource::TextureView(&base_view)}],
        });
        let target=device.create_texture(&wgpu::TextureDescriptor {
            label:Some("T5C world intermediate RGBA8"),size,mip_level_count:1,sample_count:1,
            dimension:wgpu::TextureDimension::D2,format:OUTPUT,
            usage:wgpu::TextureUsages::RENDER_ATTACHMENT|wgpu::TextureUsages::TEXTURE_BINDING|wgpu::TextureUsages::COPY_SRC,
            view_formats:&[],
        });
        let view=target.create_view(&Default::default());
        let row=(w*4+255)&!255;
        let buffer=device.create_buffer(&wgpu::BufferDescriptor {
            label:Some("T5C world parity readback"),size:u64::from(row)*u64::from(h),
            usage:wgpu::BufferUsages::COPY_DST|wgpu::BufferUsages::MAP_READ,mapped_at_creation:false,
        });
        self.layer.reset();
        for d in draws {
            let placement=Placement::new([w,h],[d.width,d.height],[d.x as i32,d.y as i32],
                [0,0,w as i32,h as i32]).ok_or("world batch placement")?;
            let start=d.offset as usize;
            let input=&sprites[start..start+d.length as usize];
            let key=if d.keyed==1 {Some((d.low,d.high))} else {None};
            if d.format==1 {
                self.layer.append_rgba(device,queue,input,[d.width,d.height],d.width as usize*4,placement,false)?;
            } else {
                self.layer.append(device,queue,input,[d.width,d.height],d.width as usize*2,key,placement,false)?;
            }
        }
        let nck=draws.iter().filter(|d|d.format==1).count();
        let count=self.layer.take();
        let mut encoder=device.create_command_encoder(&wgpu::CommandEncoderDescriptor {label:Some("T5C world offscreen probe")});
        {
            let attachments=[Some(wgpu::RenderPassColorAttachment {
                view:&view,resolve_target:None,
                ops:wgpu::Operations {load:wgpu::LoadOp::Clear(wgpu::Color::BLACK),store:wgpu::StoreOp::Store},
            })];
            let mut pass=encoder.begin_render_pass(&wgpu::RenderPassDescriptor {
                label:Some("T5C world base + ordered RAW and NCK sprites"),color_attachments:&attachments,
                depth_stencil_attachment:None,timestamp_writes:None,occlusion_query_set:None,
            });
            pass.set_pipeline(&self.base.pipeline);
            pass.set_bind_group(0,&base_bind,&[]);
            pass.draw(0..3,0..1);
            // Do not mistake the CPU-expanded fallback layer for native GPU parity.
            if count!=draws.len() || self.layer.draw(&mut pass,count,[w,h]) != (count,0,nck,count-nck) {
                return Err("native mixed world sprite unavailable".into());
            }
        }
        encoder.copy_texture_to_buffer(
            wgpu::ImageCopyTexture {texture:&target,mip_level:0,origin:wgpu::Origin3d::ZERO,aspect:wgpu::TextureAspect::All},
            wgpu::ImageCopyBuffer {buffer:&buffer,layout:wgpu::ImageDataLayout {offset:0,bytes_per_row:Some(row),rows_per_image:Some(h)}},size);
        queue.submit(Some(encoder.finish()));
        let slice=buffer.slice(..);
        let (tx,rx)=mpsc::channel();
        slice.map_async(wgpu::MapMode::Read,move |r|{let _=tx.send(r);});
        Ok(PendingReadback {buffer,rx,row,w,h,submitted:Instant::now()})
    }

    // Only the explicit diagnostic and legacy ABI retain synchronous readback.
    fn render_mixed(&mut self,device:&wgpu::Device,queue:&wgpu::Queue,before:&[u8],
                    sprites:&[u8],draws:&[MixedProbeDraw],w:u32,h:u32,timeout_ms:u64)->Result<Vec<u8>,String> {
        let pending=self.submit_mixed(device,queue,before,sprites,draws,w,h)?;
        let timeout=Duration::from_millis(if cfg!(test) {5000} else {timeout_ms});
        loop {
            if let Some(rgba)=pending.try_read(device)? { return Ok(rgba); }
            if pending.submitted.elapsed()>=timeout { return Err("world probe readback timed out".into()); }
            std::thread::sleep(Duration::from_millis(1));
        }
    }

    /// One in-flight live patch and a bounded exact-content cache. If this
    /// draw has no completed matching GPU result, the caller draws on CPU
    /// immediately. No sleeping, repeated polling or waiting on this path.
    /// 1 = verified GPU bytes in output; 2 = pending/cache miss (unchanged output).
    pub fn try_nck_patch(&mut self,device:&wgpu::Device,queue:&wgpu::Queue,
                         before:&[u8],mask:&[u8],w:u32,h:u32,out:&mut [u8])->Result<i32,String> {
        let n=required_bytes(w,h).ok_or("invalid live world patch dimensions")?;
        if before.len()!=n || mask.len()!=n*2 || out.len()!=n {
            return Err("invalid live world patch lengths".into());
        }
        if let Some(pending)=self.live_pending.take() {
            match pending.readback.try_read(device)? {
                Some(rgba)=>{
                    let pixels=checked_nck_patch(&pending.key.before,&pending.key.mask,&rgba)?;
                    self.live_cache.insert(CachedPatch {key:pending.key,pixels});
                },
                None=>{
                    // Do not enqueue more work behind a stalled GPU. Time
                    // is checked across frames, not spent waiting in one.
                    if pending.readback.submitted.elapsed()>=Duration::from_secs(2) {
                        return Err("async live NCK readback stalled for 2 s; CPU fallback".into());
                    }
                    self.live_pending=Some(pending);
                }
            }
        }
        if self.live_cache.copy_hit(w,h,before,mask,out) { return Ok(1); }
        if self.live_pending.is_none() {
            let draw=MixedProbeDraw {length:mask.len() as u32,width:w,height:h,format:1,..Default::default()};
            let readback=self.submit_mixed(device,queue,before,mask,&[draw],w,h)?;
            self.live_pending=Some(PendingPatch {key:PatchKey::new(w,h,before,mask),readback});
        }
        Ok(2)
    }

    /// Compose one bounded NCK patch. The returned bytes come exclusively
    /// from GPU readback, not a software draw. Strict coverage and color
    /// verification gates publication during this first live migration.
    pub fn compose_nck_patch(&mut self,device:&wgpu::Device,queue:&wgpu::Queue,
                             before:&[u8],mask:&[u8],w:u32,h:u32)->Result<Vec<u8>,String> {
        let n=required_bytes(w,h).ok_or("invalid live world patch dimensions")?;
        if before.len()!=n || mask.len()!=n*2 {return Err("invalid live world patch lengths".into());}
        let draw=MixedProbeDraw {length:mask.len() as u32,width:w,height:h,format:1,..Default::default()};
        let rgba=self.render_mixed(device,queue,before,mask,&[draw],w,h,40)?;
        checked_nck_patch(before,mask,&rgba)
    }

    pub fn compare_mixed(&mut self, device:&wgpu::Device,queue:&wgpu::Queue,
                         before:&[u8],after:&[u8],sprites:&[u8],draws:&[MixedProbeDraw],
                         w:u32,h:u32)->Result<ProbeResult,String> {
        let bytes=frame_bytes(w,h).ok_or("invalid world batch dimensions")?;
        if after.len()!=bytes {return Err("invalid world reference length".into());}
        let rgba=self.render_mixed(device,queue,before,sprites,draws,w,h,250)?;
        let mut reference=Vec::new();
        pixels::convert(after,w,h,w as usize*2,RGB565,&mut reference)?;
        let mut result=ProbeResult::default();
        for (i,(a,b)) in rgba.chunks_exact(4).zip(reference.chunks_exact(4)).enumerate() {
            if a!=b {
                if cfg!(test) && result.mismatches<4 { eprintln!("world pixel ({},{}) actual={a:?} expected={b:?}",i%w as usize,i/w as usize); }
                result.mismatches+=1;
            }
        }
        result.cpu_changed=before.chunks_exact(2).zip(after.chunks_exact(2)).filter(|(a,b)|a!=b).count() as u32;
        for d in draws.iter().filter(|d|d.keyed==1) {
            let start=d.offset as usize;
            result.transparent+=sprites[start..start+d.length as usize].chunks_exact(2).filter(|v| {
                let v=u32::from(u16::from_le_bytes([v[0],v[1]]));
                v>=d.low && v<=d.high
            }).count() as u32;
        }
        for d in draws.iter().filter(|d|d.format==1) {
            let start=d.offset as usize;
            result.transparent+=sprites[start..start+d.length as usize].chunks_exact(4).filter(|v|v[3]==0).count() as u32;
        }
        Ok(result)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn live_nck_patch_guard_is_exact_and_transactional() {
        let before=[0x1f,0x00,0x00,0xf8];
        let mask=[0,0,0,0,0,0,0,255];
        let rgba=[0,0,255,255,0,0,0,255];
        assert_eq!(checked_nck_patch(&before,&mask,&rgba).unwrap(),[0x1f,0,0,0]);
        let mut wrong=rgba;wrong[4]=255;
        assert!(checked_nck_patch(&before,&mask,&wrong).is_err());
        let mut wrong=rgba;wrong[2]=254;
        assert!(checked_nck_patch(&before,&mask,&wrong).is_err());
        assert!(checked_nck_patch(&before,&mask,&rgba[..4]).is_err());
        // Every possible RGB565 value must survive the GPU-return packing.
        let mut packed=Vec::new(); for v in 0..=u16::MAX {packed.extend_from_slice(&v.to_le_bytes());}
        let mut colors=Vec::new(); pixels::convert(&packed,256,256,512,RGB565,&mut colors).unwrap();
        assert_eq!(checked_nck_patch(&packed,&vec![0;colors.len()],&colors).unwrap(),packed);
    }

    #[test]
    fn async_patch_cache_matches_exact_bytes_and_is_bounded() {
        let mut cache=PatchCache::default();
        let before=[1,2,3,4]; let mask=[0,0,0,0,255,0,0,255]; let mut out=[99;4];
        cache.insert(CachedPatch {key:PatchKey::new(2,1,&before,&mask),pixels:vec![1,2,0,248]});
        assert!(!cache.copy_hit(1,2,&before,&mask,&mut out));
        assert!(!cache.copy_hit(2,1,&[1,2,3,5],&mask,&mut out));
        let mut changed=mask; changed[7]=0;
        assert!(!cache.copy_hit(2,1,&before,&changed,&mut out));
        assert_eq!(out,[99;4]);
        assert!(cache.copy_hit(2,1,&before,&mask,&mut out));
        assert_eq!(out,[1,2,0,248]);
        for i in 0..20u8 {
            cache.insert(CachedPatch {key:PatchKey::new(2,1,&[i,0,0,0],&mask),pixels:vec![0;4]});
        }
        assert_eq!(cache.entries.len(),PATCH_CACHE_COUNT);
        assert!(cache.bytes<=PATCH_CACHE_BYTES);
        assert!(!cache.copy_hit(2,1,&before,&mask,&mut out));
        for i in 0..8u8 {
            let b=vec![i;512*512*2]; let m=vec![0;512*512*4];
            cache.insert(CachedPatch {key:PatchKey::new(512,512,&b,&m),pixels:b.clone()});
        }
        assert_eq!(cache.entries.len(),4);
        assert_eq!(cache.bytes,PATCH_CACHE_BYTES);
    }

    #[test]
    fn bounded_probe_dimensions() {
        assert_eq!(required_bytes(3,2),Some(12));
        assert_eq!(required_bytes(0,2),None);
        assert_eq!(required_bytes(513,2),None);
    }

    #[test]
    fn bounded_batch_abi_and_offsets() {
        assert_eq!(std::mem::size_of::<ProbeDraw>(),36);
        assert_eq!(frame_bytes(2048,2048),Some(8*1024*1024));
        assert_eq!(frame_bytes(2049,1),None);
        let d=ProbeDraw {width:2,height:1,length:4,..Default::default()};
        assert!(validate_draws(&[d,ProbeDraw {offset:4,x:1,..d}],8,4,2).is_ok());
        assert!(validate_draws(&[d,ProbeDraw {offset:0,..d}],8,4,2).is_err());
        assert!(validate_draws(&[ProbeDraw {x:u32::MAX,..d}],4,4,2).is_err());
        assert!(validate_draws(&[d],3,4,2).is_err());
        assert!(validate_draws(&[d],5,4,2).is_err());
        assert!(validate_draws(&[d;9],36,4,2).is_err());
    }

    #[test]
    fn headless_world_intermediate_matches_reference_and_reports_mismatch() {
        let instance=wgpu::Instance::new(wgpu::InstanceDescriptor {
            backends:wgpu::Backends::DX12|wgpu::Backends::VULKAN,
            dx12_shader_compiler:wgpu::Dx12Compiler::Fxc,..Default::default()
        });
        let Some(adapter)=pollster::block_on(instance.request_adapter(&wgpu::RequestAdapterOptions::default())) else {
            eprintln!("World probe GPU test skipped: no headless adapter");
            return;
        };
        let (device,queue)=pollster::block_on(adapter.request_device(&wgpu::DeviceDescriptor {
            label:Some("T5C world parity test"),required_features:wgpu::Features::empty(),
            required_limits:wgpu::Limits::downlevel_defaults(),
        },None)).unwrap();
        let mut probe=WorldProbe::new(&device).unwrap();
        let before=[0x1f,0x00,0x1f,0x00,0x1f,0x00,0xe0,0x07,0xe0,0x07,0xe0,0x07];
        let sprite=[0x00,0xf8,0xff,0xff,0xe0,0x07,0xff,0xff,0x00,0xf8,0xe0,0x07];
        let expected=[0x00,0xf8,0x1f,0x00,0xe0,0x07,0xe0,0x07,0x00,0xf8,0xe0,0x07];
        let r=probe.compare(&device,&queue,&before,&sprite,&expected,3,2,Some((65535,65535))).unwrap();
        assert_eq!((r.mismatches,r.cpu_changed,r.transparent),(0,3,2));
        let r=probe.compare(&device,&queue,&before,&sprite,&sprite,3,2,None).unwrap();
        assert_eq!((r.mismatches,r.transparent),(0,0));
        let r=probe.compare(&device,&queue,&before,&sprite,&before,3,2,Some((65535,65535))).unwrap();
        assert_eq!(r.mismatches,3);
        assert!(probe.compare(&device,&queue,&before,&sprite,&expected[..10],3,2,None).is_err());
        // Two overlapping real native-packed draws, one keyed. The pixels
        // outside both commands must also remain identical. Reverse their
        // order and confirm the same reference detects the regression.
        let blue=[0x1f,0x00];
        let base=blue.repeat(8);
        let red=[0x00,0xf8];
        let green=[0xe0,0x07];
        let first=[red,red].concat();
        let second=[green,[0xff,0xff]].concat();
        let a=ProbeDraw {offset:0,length:4,width:2,height:1,x:0,y:1,keyed:0,low:0,high:0};
        let b=ProbeDraw {offset:4,length:4,width:2,height:1,x:1,y:1,keyed:1,low:65535,high:65535};
        let mut final_frame=base.clone();
        final_frame[8..10].copy_from_slice(&red);
        final_frame[10..12].copy_from_slice(&green);
        let sprites=[first.as_slice(),second.as_slice()].concat();
        let r=probe.compare_batch(&device,&queue,&base,&final_frame,&sprites,&[a,b],4,2).unwrap();
        assert_eq!((r.mismatches,r.cpu_changed,r.transparent),(0,2,1));
        let reverse=[second.as_slice(),first.as_slice()].concat();
        let r=probe.compare_batch(&device,&queue,&base,&final_frame,&reverse,
            &[ProbeDraw {offset:0,..b},ProbeDraw {offset:4,..a}],4,2).unwrap();
        assert_eq!(r.mismatches,1);
        // A transparent NCK hole must preserve the previous RAW write;
        // opaque black shadow overwrites the other RAW pixel. Reverse order
        // and ensure the black shadow is no longer present.
        let raw=MixedProbeDraw::from(a);
        let nck=MixedProbeDraw {offset:4,length:8,width:2,height:1,x:0,y:1,format:1,shadow_writes:1,..Default::default()};
        let rgba=[0,0,0,0,0,0,0,255];
        let mixed=[first.as_slice(),rgba.as_slice()].concat();
        let mut final_mixed=base.clone();
        final_mixed[8..10].copy_from_slice(&red);
        final_mixed[10..12].copy_from_slice(&[0,0]);
        let r=probe.compare_mixed(&device,&queue,&base,&final_mixed,&mixed,&[raw,nck],4,2).unwrap();
        assert_eq!((r.mismatches,r.cpu_changed,r.transparent),(0,2,1));
        let reverse_mixed=[rgba.as_slice(),first.as_slice()].concat();
        let r=probe.compare_mixed(&device,&queue,&base,&final_mixed,&reverse_mixed,
            &[MixedProbeDraw {offset:0,..nck},MixedProbeDraw {offset:8,..raw}],4,2).unwrap();
        assert_eq!(r.mismatches,1);
        assert_eq!(std::mem::size_of::<MixedProbeDraw>(),48);
        let mut invalid=mixed.clone();invalid[7]=128;
        assert!(probe.compare_mixed(&device,&queue,&base,&final_mixed,&invalid,&[raw,nck],4,2).is_err());
        let live_before=[0x1f,0x00,0x00,0xf8,0xe0,0x07,0xff,0xff];
        let live_mask=[0,0,0,0,0,0,0,255,255,0,0,255,0,0,0,0];
        let live=probe.compose_nck_patch(&device,&queue,&live_before,&live_mask,2,2).unwrap();
        assert_eq!(live,[0x1f,0,0,0,0,0xf8,0xff,0xff]);
        assert!(probe.compose_nck_patch(&device,&queue,&live_before,&live_mask[..12],2,2).is_err());
        // A live request must return pending, never wait on the first frame.
        // Subsequent calls may publish only the verified matching GPU output.
        let mut async_out=[99;8];
        assert_eq!(probe.try_nck_patch(&device,&queue,&live_before,&live_mask,2,2,&mut async_out).unwrap(),2);
        assert_eq!(async_out,[99;8]);
        // A different background must not consume the earlier result.
        let changed=[0xff,0xff,0,0xf8,0xe0,0x07,0xff,0xff];
        assert_eq!(probe.try_nck_patch(&device,&queue,&changed,&live_mask,2,2,&mut async_out).unwrap(),2);
        assert_eq!(async_out,[99;8]);
        let deadline=Instant::now()+Duration::from_secs(5);
        loop {
            if probe.try_nck_patch(&device,&queue,&live_before,&live_mask,2,2,&mut async_out).unwrap()==1 {break;}
            assert!(Instant::now()<deadline,"asynchronous GPU patch not completed");
            std::thread::sleep(Duration::from_millis(1));
        }
        assert_eq!(&async_out[..],live.as_slice());
        loop {
            if probe.try_nck_patch(&device,&queue,&changed,&live_mask,2,2,&mut async_out).unwrap()==1 {break;}
            assert!(Instant::now()<deadline,"changed GPU patch not completed");
            std::thread::sleep(Duration::from_millis(1));
        }
        assert_eq!(async_out,[0xff,0xff,0,0,0,0xf8,0xff,0xff]);
        eprintln!("Asynchronous NCK GPU patch and exact-background cache passed ({:?})",adapter.get_info().backend);
        eprintln!("Authoritative NCK GPU patch bytes, opaque black, transparent preservation and RGB565 round-trip passed ({:?})",adapter.get_info().backend);
        eprintln!("Mixed RAW/NCK native GPU parity, transparent hole and opaque black shadow passed ({:?})",adapter.get_info().backend);
        eprintln!("Ordered native world batch parity and reversed-order negative control passed ({:?})",adapter.get_info().backend);
        eprintln!("World intermediate GPU parity and negative control passed ({:?})",adapter.get_info().backend);
    }
}
