// Exact CPU -> GPU texture deltas. A cache belongs to one texture allocation.
// No hashes, no lossy comparison, no GPU readback.
const TILE_W:usize=128;
const TILE_H:usize=16;
const MAX_RECTS:usize=24;
const DENSE_COOLDOWN:u8=3;

pub fn enabled()->bool {
    static ENABLE:std::sync::OnceLock<bool>=std::sync::OnceLock::new();
    *ENABLE.get_or_init(||std::env::var("T5C_GPU_DELTA_UPLOAD").ok().as_deref()!=Some("0"))
}

#[derive(Clone,Copy,Debug,Default)]
pub struct UploadStats {
    pub requested:u64,pub uploaded:u64,pub writes:u64,
    pub full:u64,pub partial:u64,pub skipped:u64,
}
impl UploadStats {
    pub fn add(&mut self,other:Self) {
        self.requested+=other.requested;self.uploaded+=other.uploaded;self.writes+=other.writes;
        self.full+=other.full;self.partial+=other.partial;self.skipped+=other.skipped;
    }
    fn new(n:usize,uploaded:usize,writes:usize,full:bool)->Self {
        Self {requested:n as u64,uploaded:uploaded as u64,writes:writes as u64,
            full:full as u64,partial:(!full && writes!=0) as u64,skipped:(writes==0) as u64}
    }
}

#[derive(Clone,Copy,Debug,PartialEq,Eq)]
struct Rect {x:usize,y:usize,w:usize,h:usize}

#[derive(Default)]
pub struct TextureDelta {
    geometry:[usize;3],
    bytes:Vec<u8>,
    dense_streak:u8,cooldown:u8,
}
impl TextureDelta {
    // Includes padding only in the source stride, never in the cache or stats.
    fn update(&mut self,input:&[u8],w:usize,h:usize,bpp:usize,pitch:usize,delta:bool,
        mut write:impl FnMut(Rect,&[u8],usize))->Result<UploadStats,String> {
        let row=w.checked_mul(bpp).ok_or("texture row overflow")?;
        let n=row.checked_mul(h).ok_or("texture size overflow")?;
        if w==0 || h==0 || !matches!(bpp,1|2|4) || pitch<row || pitch%bpp!=0 || pitch>u32::MAX as usize {
            return Err("invalid delta texture geometry".into());
        }
        let needed=pitch.checked_mul(h-1).and_then(|v|v.checked_add(row)).ok_or("texture pitch overflow")?;
        if input.len()<needed {return Err("short delta texture input".into());}
        let full=Rect{x:0,y:0,w,h};
        let geometry=[w,h,bpp];
        // Consecutive dense motion: avoid comparing/copying the CPU mirror
        // for the next few stages. Re-establish it with a full upload before
        // resuming deltas, so no frame can see stale GPU bytes.
        if delta && self.geometry==geometry && self.cooldown!=0 {
            self.cooldown-=1;
            write(full,&input[..needed],pitch);
            return Ok(UploadStats::new(n,n,1,true));
        }
        let mut rects:Vec<Rect>=Vec::new();
        let same=delta && self.geometry==geometry && self.bytes.len()==n;
        let mut dense=!same;
        if same {
            // Fast contiguous equality check skips completely static data.
            if pitch==row && input[..n]==self.bytes[..] {
                self.dense_streak=0;
                return Ok(UploadStats::new(n,0,0,false));
            }
            // Merge adjacent tiles in each band and extend identical spans
            // vertically. Dense camera motion exits early to one full write.
            let mut dirty_pixels=0usize;
            'bands: for y in (0..h).step_by(TILE_H) {
                let th=TILE_H.min(h-y);
                let mut x=0;
                while x<w {
                    let tw=TILE_W.min(w-x);
                    let differs=|x:usize,tw:usize| {
                        let start=x*bpp;
                        let end=(x+tw)*bpp;
                        (y..y+th).any(|yy|input[yy*pitch+start..yy*pitch+end]!=self.bytes[yy*row+start..yy*row+end])
                    };
                    if !differs(x,tw) {x+=tw;continue;}
                    let left=x;x+=tw;
                    while x<w && differs(x,TILE_W.min(w-x)) {x+=TILE_W.min(w-x);}
                    let rw=x-left;
                    dirty_pixels+=rw*th;
                    if dirty_pixels>n/bpp/3 {
                        dense=true;break 'bands;
                    }
                    if let Some(r)=rects.iter_mut().find(|r|r.x==left && r.w==rw && r.y+r.h==y) {
                        r.h+=th;
                    } else {
                        rects.push(Rect{x:left,y,w:rw,h:th});
                        if rects.len()>MAX_RECTS {dense=true;break 'bands;}
                    }
                }
            }
        }
        if dense {
            write(full,&input[..needed],pitch);
            if delta {
                if same {self.dense_streak=self.dense_streak.saturating_add(1);}
                else {self.dense_streak=0;self.cooldown=0;}
                if self.dense_streak>=2 {
                    self.bytes.clear();self.geometry=geometry;
                    self.cooldown=DENSE_COOLDOWN;
                    self.dense_streak=0;
                    return Ok(UploadStats::new(n,n,1,true));
                }
                self.bytes.resize(n,0);
                if pitch==row {self.bytes.copy_from_slice(&input[..n]);}
                else {for y in 0..h {self.bytes[y*row..(y+1)*row].copy_from_slice(&input[y*pitch..y*pitch+row]);}}
                self.geometry=geometry;
            } else {self.bytes.clear();self.geometry=[0;3];self.dense_streak=0;self.cooldown=0;}
            return Ok(UploadStats::new(n,n,1,true));
        }
        self.dense_streak=0;
        let mut uploaded=0;
        for r in &rects {
            let start=r.y*pitch+r.x*bpp;
            let len=(r.h-1)*pitch+r.w*bpp;
            write(*r,&input[start..start+len],pitch);
            uploaded+=r.w*r.h*bpp;
            let x=r.x*bpp;let right=(r.x+r.w)*bpp;
            for y in r.y..r.y+r.h {
                self.bytes[y*row+x..y*row+right].copy_from_slice(&input[y*pitch+x..y*pitch+right]);
            }
        }
        Ok(UploadStats::new(n,uploaded,rects.len(),false))
    }

    pub fn upload(&mut self,queue:&wgpu::Queue,texture:&wgpu::Texture,input:&[u8],bpp:usize,pitch:usize)->Result<UploadStats,String> {
        self.update(input,texture.width() as usize,texture.height() as usize,bpp,pitch,enabled(),|r,data,stride| {
            queue.write_texture(wgpu::ImageCopyTexture {texture,mip_level:0,
                origin:wgpu::Origin3d{x:r.x as u32,y:r.y as u32,z:0},aspect:wgpu::TextureAspect::All},
                data,wgpu::ImageDataLayout {offset:0,bytes_per_row:Some(stride as u32),rows_per_image:Some(r.h as u32)},
                wgpu::Extent3d {width:r.w as u32,height:r.h as u32,depth_or_array_layers:1});
        })
    }
}

// For ordered draw records and packed sprite masks. Must compare lengths too:
// a later longer payload may need to replace data outside the previous prefix.
#[derive(Default)]
pub struct BufferDelta(Vec<u8>);
impl BufferDelta {
    pub fn upload(&mut self,queue:&wgpu::Queue,buffer:&wgpu::Buffer,input:&[u8])->UploadStats {
        if enabled() && self.0.as_slice()==input {return UploadStats::new(input.len(),0,0,false);}
        queue.write_buffer(buffer,0,input);
        if enabled() {self.0.clear();self.0.extend_from_slice(input);}
        UploadStats::new(input.len(),input.len(),1,true)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    fn stage(cache:&mut TextureDelta,gpu:&mut Vec<u8>,input:&[u8],w:usize,h:usize,bpp:usize,pitch:usize,enabled:bool)->UploadStats {
        gpu.resize(w*h*bpp,0);
        let stats=cache.update(input,w,h,bpp,pitch,enabled,|r,data,stride| {
            for y in 0..r.h {
                let dst=((r.y+y)*w+r.x)*bpp;
                let src=y*stride;
                gpu[dst..dst+r.w*bpp].copy_from_slice(&data[src..src+r.w*bpp]);
            }
        }).unwrap();
        for y in 0..h {assert_eq!(&gpu[y*w*bpp..(y+1)*w*bpp],&input[y*pitch..y*pitch+w*bpp]);}
        stats
    }
    #[test]
    fn exact_skip_sparse_clear_dense_resize_and_disabled() {
        let (w,h,bpp,pitch)=(512,128,2,1024);
        let mut c=TextureDelta::default();let mut gpu=Vec::new();let mut input=vec![0;pitch*h];
        assert_eq!(stage(&mut c,&mut gpu,&input,w,h,bpp,pitch,true).full,1);
        assert_eq!(stage(&mut c,&mut gpu,&input,w,h,bpp,pitch,true).skipped,1);
        input[17*pitch+2*255]=123;
        let s=stage(&mut c,&mut gpu,&input,w,h,bpp,pitch,true);
        assert_eq!(s.partial,1);assert_eq!(s.uploaded,128*16*2);
        input[17*pitch+2*255]=0;
        assert_eq!(stage(&mut c,&mut gpu,&input,w,h,bpp,pitch,true).partial,1);
        input.fill(77);
        assert_eq!(stage(&mut c,&mut gpu,&input,w,h,bpp,pitch,true).full,1);
        assert_eq!(stage(&mut c,&mut gpu,&input,256,h,bpp,pitch,true).full,1);
        assert_eq!(stage(&mut c,&mut gpu,&input,256,h,bpp,pitch,false).full,1);
        assert_eq!(stage(&mut c,&mut gpu,&input,256,h,bpp,pitch,true).full,1);
    }
    #[test]
    fn padded_odd_edges_merge_and_invalid_data() {
        let (w,h,bpp,pitch)=(517,81,1,528);
        let mut c=TextureDelta::default();let mut gpu=Vec::new();let mut input=vec![0;pitch*h];
        stage(&mut c,&mut gpu,&input,w,h,bpp,pitch,true);
        input[80*pitch+516]=4;
        input[16*pitch+129]=8;input[32*pitch+129]=9;
        let s=stage(&mut c,&mut gpu,&input,w,h,bpp,pitch,true);
        assert_eq!(s.writes,2);assert_eq!(s.uploaded,128*32+5);
        input[517]=99; // source padding is not a GPU pixel
        assert_eq!(stage(&mut c,&mut gpu,&input,w,h,bpp,pitch,true).skipped,1);
        assert!(c.update(&input[..3],w,h,bpp,pitch,true,|_,_,_|panic!()).is_err());
    }
    #[test]
    fn repeat_dense_motion_recaptures_before_skip() {
        let w=256;let h=64;let mut c=TextureDelta::default();let mut gpu=Vec::new();
        let mut input=vec![0;w*h];
        stage(&mut c,&mut gpu,&input,w,h,1,w,true);
        input.fill(1);stage(&mut c,&mut gpu,&input,w,h,1,w,true);
        input.fill(2);stage(&mut c,&mut gpu,&input,w,h,1,w,true);
        assert_eq!(c.cooldown,DENSE_COOLDOWN);
        for i in 0..DENSE_COOLDOWN {
            input.fill(3+i);
            assert_eq!(stage(&mut c,&mut gpu,&input,w,h,1,w,true).full,1);
        }
        assert_eq!(stage(&mut c,&mut gpu,&input,w,h,1,w,true).full,1);
        assert_eq!(stage(&mut c,&mut gpu,&input,w,h,1,w,true).skipped,1);
    }
    #[test]
    fn headless_exact_partial_texture_upload() {
        let instance=wgpu::Instance::new(wgpu::InstanceDescriptor {backends:wgpu::Backends::DX12|wgpu::Backends::VULKAN,
            dx12_shader_compiler:wgpu::Dx12Compiler::Fxc,..Default::default()});
        let Some(adapter)=pollster::block_on(instance.request_adapter(&wgpu::RequestAdapterOptions::default())) else {
            eprintln!("delta upload GPU test skipped: no adapter");return;
        };
        let (device,queue)=pollster::block_on(adapter.request_device(&wgpu::DeviceDescriptor {label:Some("delta upload test"),
            required_features:wgpu::Features::empty(),required_limits:wgpu::Limits::downlevel_defaults()},None)).unwrap();
        let w=517u32;let h=81u32;let pitch=528usize;let row=768u32;
        let size=wgpu::Extent3d {width:w,height:h,depth_or_array_layers:1};
        let texture=device.create_texture(&wgpu::TextureDescriptor {label:Some("delta test R8"),
            size,mip_level_count:1,sample_count:1,dimension:wgpu::TextureDimension::D2,format:wgpu::TextureFormat::R8Uint,
            usage:wgpu::TextureUsages::COPY_DST|wgpu::TextureUsages::COPY_SRC,view_formats:&[]});
        let mut c=TextureDelta::default();let mut pixels=vec![0u8;pitch*h as usize];
        c.upload(&queue,&texture,&pixels,1,pitch).unwrap();
        pixels[16*pitch+129]=8;pixels[32*pitch+129]=9;pixels[80*pitch+516]=4;
        let stats=c.upload(&queue,&texture,&pixels,1,pitch).unwrap();
        if enabled() {assert_eq!(stats.writes,2);assert_eq!(stats.partial,1);}
        pixels[16*pitch+129]=0;
        c.upload(&queue,&texture,&pixels,1,pitch).unwrap();
        let b=device.create_buffer(&wgpu::BufferDescriptor {label:Some("delta readback TEST ONLY"),size:u64::from(row)*u64::from(h),
            usage:wgpu::BufferUsages::COPY_DST|wgpu::BufferUsages::MAP_READ,mapped_at_creation:false});
        let mut enc=device.create_command_encoder(&Default::default());
        enc.copy_texture_to_buffer(wgpu::ImageCopyTexture {texture:&texture,mip_level:0,origin:wgpu::Origin3d::ZERO,aspect:wgpu::TextureAspect::All},
            wgpu::ImageCopyBuffer{buffer:&b,layout:wgpu::ImageDataLayout{offset:0,bytes_per_row:Some(row),rows_per_image:Some(h)}},size);
        queue.submit(Some(enc.finish()));
        let slice=b.slice(..);let (tx,rx)=std::sync::mpsc::channel();
        slice.map_async(wgpu::MapMode::Read,move |r|{let _=tx.send(r);});
        device.poll(wgpu::Maintain::Wait);rx.recv().unwrap().unwrap();
        let data=slice.get_mapped_range();
        for y in 0..h as usize {
            assert_eq!(&data[y*row as usize..y*row as usize+w as usize],&pixels[y*pitch..y*pitch+w as usize]);
        }
        drop(data);b.unmap();
    }

}
