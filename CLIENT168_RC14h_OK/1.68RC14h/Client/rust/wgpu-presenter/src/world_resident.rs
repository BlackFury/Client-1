// True GPU-resident world lighting and final composition. No runtime
// readback. CPU reference retained only until all post-light draws migrate.
use crate::native_frame;
use crate::delta_upload::{self,TextureDelta,BufferDelta,UploadStats};
use std::cell::Cell;

const LIT_FORMAT:wgpu::TextureFormat=wgpu::TextureFormat::Rgba8Unorm;
const MAX_SIDE:u32=2048;
pub const MAX_LEGACY_SPRITES:usize=16;
pub const MAX_LEGACY_BYTES:usize=4*1024*1024;
pub const MAX_DYNAMIC_SPRITES:usize=32;
// Full existing certified terrain cache, independent of the 32 dynamic slots.
// Keep the shader GeoLight actor tag array (264 vec4) and HD table (8448
// words) in sync with this capacity. Storage/texture byte quotas unchanged.
pub const MAX_TERRAIN_SPRITES:usize=1024;
pub const MAX_SPRITES:usize=MAX_DYNAMIC_SPRITES+MAX_TERRAIN_SPRITES;
const HD_HEADER:usize=MAX_SPRITES*32;
const _: () = assert!(MAX_SPRITES < 16383 && MAX_SPRITES % 4 == 0);
const _: () = assert!(HD_HEADER/4 == 8448);
const _: () = assert!(16+MAX_SPRITES*4+32 <= 16*1024);
const HD_BYTES:usize=32*1024*1024+HD_HEADER;
const MAX_HD_ENTRIES:usize=16384;
const SHADOW_FLAG_AT:usize=16+MAX_SPRITES*4;
const CROP_AT:usize=SHADOW_FLAG_AT+16;
pub(crate) const LIGHT_PARAM_BYTES:usize=CROP_AT+16;
pub const MAX_SPRITE_BYTES:usize=5*1024*1024+16*1024*1024;
pub const NCK:u32=0;
pub const RAW:u32=1;
pub const HD_RAW:u32=2;
pub const TERRAIN:u32=3;
const CPU_CONFLICT:u16=65535;
const CLEAN_LAYER:u16=16384;
const DRAW_MASK:u16=16383;
#[repr(C)]
#[derive(Clone,Copy,Debug)]
pub struct LegacySpriteDraw {pub offset_words:u32,pub x:u32,pub y:u32,pub width:u32,pub height:u32}
#[repr(C)]
#[derive(Clone,Copy,Debug,Default)]
pub struct SpriteDraw {
    pub offset_words:u32,pub x:u32,pub y:u32,pub width:u32,pub height:u32,
    pub format:u32,pub keyed:u32,pub low:u32,pub high:u32,
}
impl From<LegacySpriteDraw> for SpriteDraw {
    fn from(d:LegacySpriteDraw)->Self {
        Self {offset_words:d.offset_words,x:d.x,y:d.y,width:d.width,height:d.height,..Default::default()}
    }
}
#[derive(Clone,Copy,Default,Debug,PartialEq,Eq)]
pub struct SpriteStats {
    pub nck_draws:u32,pub raw_draws:u32,pub nck_pixels:u32,pub raw_pixels:u32,
}
#[derive(Clone,Copy)]
pub struct SpriteInput<'a> {
    pub owners:&'a [u16],pub draws:&'a [SpriteDraw],pub pixels:&'a [u8],pub owned:u32,
}
impl SpriteInput<'_> {
    fn stats(&self,dims:[u32;2])->Option<SpriteStats> {
        if self.draws.is_empty() || self.draws.len()>MAX_SPRITES || self.pixels.is_empty() ||
            self.pixels.len()>MAX_SPRITE_BYTES || self.pixels.len()%4!=0 ||
            self.owners.len()!=dims[0] as usize*dims[1] as usize || self.owned==0 ||
            self.owned as usize>self.owners.len() {return None;}
        let terrain=self.draws.iter().take_while(|d|d.format==TERRAIN).count();
        if terrain>MAX_TERRAIN_SPRITES || self.draws.len()-terrain>MAX_DYNAMIC_SPRITES || self.draws[terrain..].iter().any(|d|d.format==TERRAIN) {return None;}
        if self.draws.iter().any(|d| {
            let count=u64::from(d.width)*u64::from(d.height);
            let words=if d.format==RAW {(count+1)/2} else if d.format==HD_RAW {count*2} else {count};
            d.width==0 || d.height==0 || d.width>512 || d.height>512 ||
            d.x>dims[0] || d.width>dims[0]-d.x || d.y>dims[1] || d.height>dims[1]-d.y ||
            d.format>TERRAIN || d.keyed>1 ||
            (d.format!=RAW && (d.keyed!=0 || d.low!=0 || d.high!=0)) ||
            (d.keyed==0 && (d.low!=0 || d.high!=0)) || (d.keyed!=0 && d.low>d.high) ||
            (u64::from(d.offset_words)+words)*4>self.pixels.len() as u64
        }) {return None;}
        // One pass over ownership: zero and explicit CPU conflicts are never
        // holes. Count actual visible GPU pixels separately by sprite format.
        let mut counts=[0u32;MAX_SPRITES+1];
        // The vast majority of a large terrain viewport has no sprite
        // owner. Skip whole zero/clean-backdrop words, but validate and
        // count every nontrivial byte exactly as before (including tails).
        let mut count_byte=|encoded:u16|->Option<()> {
            if encoded==CPU_CONFLICT {return Some(());}
            if encoded&32768!=0 && (encoded&CLEAN_LAYER!=0 || encoded&DRAW_MASK<2) {return None;}
            let id=encoded&DRAW_MASK;
            if id!=0 {
                if id as usize>self.draws.len() {return None;}
                counts[id as usize]+=1;
            }
            Some(())
        };
        let mut chunks=self.owners.chunks_exact(4);
        for chunk in &mut chunks {
            if chunk==[0;4] || chunk==[CLEAN_LAYER;4] {continue;}
            for &encoded in chunk {count_byte(encoded)?;}
        }
        for &encoded in chunks.remainder() {count_byte(encoded)?;}
        let mut stats=SpriteStats::default();
        for (i,d) in self.draws.iter().enumerate() {
            let count=counts[i+1];
            if count==0 {continue;}
            if d.format==RAW || d.format==HD_RAW {stats.raw_draws+=1;stats.raw_pixels+=count;}
            else {stats.nck_draws+=1;stats.nck_pixels+=count;}
        }
        if stats.raw_pixels+stats.nck_pixels==self.owned {Some(stats)} else {None}
    }
}
#[derive(Clone,Copy,Debug)]
pub struct LightDesc {pub width:u32,pub height:u32,pub mode:u32,pub mask:u32,pub step:u32}
impl LightDesc {
    pub fn lengths(self)->Option<(usize,usize)> {
        if self.width<2 || self.height<2 || self.width>MAX_SIDE || self.height>MAX_SIDE ||
            self.width%2!=0 || self.height%2!=0 || self.mode>1 || self.mask>65535 || self.step>5 ||
            (self.mode==0 && (self.mask!=0 || self.step!=0)) {return None;}
        let pixels=self.width as usize*self.height as usize;
        Some((pixels*2,if self.mode==0 {pixels/2} else {2}))
    }
    fn light_size(self)->[u32;2] {if self.mode==0 {[self.width/2,self.height/2]} else {[1,1]}}
}

// Borrow the original ordered draw records, masks and exact ownership without
// a second upload. They remain resident across the retained refresh interval.
#[derive(Clone,Copy)]
pub(crate) struct ActorGeometry<'a> {
    pub owners:&'a wgpu::Texture,pub light:&'a wgpu::Texture,pub source:&'a wgpu::Texture,pub shadow:&'a wgpu::Texture,
    pub draws:&'a wgpu::Buffer,pub pixels:&'a wgpu::Buffer,pub params:&'a wgpu::Buffer,pub hd:&'a wgpu::Buffer,
}
struct Targets {
    dims:[u32;2], light_dims:[u32;2],
    source:wgpu::Texture, light:wgpu::Texture, reference:wgpu::Texture, owners:wgpu::Texture,shadow:wgpu::Texture,
    _lit:wgpu::Texture, lit_view:wgpu::TextureView, light_bind:wgpu::BindGroup,
    source_delta:TextureDelta,light_delta:TextureDelta,reference_delta:TextureDelta,owners_delta:TextureDelta,shadow_delta:TextureDelta,
}
// GPU byte ranges are reused only between distinct world stages. The
// active draw headers (including retained cursor/motion presents) pin every
// range referenced during that stage, so eviction cannot corrupt a draw.
type HdKey=(bool,usize,u32,u32);
struct HdEntry { offset:usize, len:usize, touched:u64 }
#[derive(Default)]
struct HdCache {
    entries:std::collections::HashMap<HdKey,HdEntry>,
    frame:u64,
}
impl HdCache {
    fn begin(&mut self) {
        self.frame=self.frame.saturating_add(1);
    }
    fn gap(&self,len:usize,capacity:usize)->Option<usize> {
        let mut ranges:Vec<_>=self.entries.values().map(|e|(e.offset,e.len)).collect();
        ranges.sort_unstable();
        let mut next=HD_HEADER;
        for (start,n) in ranges {
            if len<=start-next {return Some(next);}
            next=start+n;
        }
        if next<=capacity && len<=capacity-next {Some(next)} else {None}
    }
    // Return byte offset and whether a physical upload is needed.
    fn stage(&mut self,key:HdKey,len:usize,capacity:usize)->Option<(usize,bool)> {
        if len==0 || len%4!=0 || capacity<HD_HEADER || len>capacity-HD_HEADER {return None;}
        if let Some(e)=self.entries.get_mut(&key) {
            if e.len!=len {return None;}
            e.touched=self.frame;return Some((e.offset,false));
        }
        loop {
            if self.entries.len()<MAX_HD_ENTRIES {
                if let Some(offset)=self.gap(len,capacity) {
                    self.entries.insert(key,HdEntry {offset,len,touched:self.frame});
                    return Some((offset,true));
                }
            }
            // Never replace a live range even if a different asset happens
            // to have the same size, address or an overlapping crop.
            let victim=self.entries.iter().filter(|(_,e)|e.touched!=self.frame)
                .min_by_key(|(_,e)|(e.touched,e.offset)).map(|(k,_)|*k)?;
            self.entries.remove(&victim);
        }
    }
}
// Headers change independently of the cached artwork. Build the complete
// frame table in CPU memory, then send it in a single queue write before
// submitting the render commands. The zeroed entries explicitly invalidate
// disappeared/rejected draws. Equal tables are retained byte-for-byte.
struct HdHeaders {
    current:[u8;HD_HEADER],
    last:Cell<Option<[u8;HD_HEADER]>>,
    writes:Cell<u64>,
    reused:Cell<u64>,
}
impl Default for HdHeaders {
    fn default()->Self {Self {current:[0;HD_HEADER],last:Cell::new(None),writes:Cell::new(0),reused:Cell::new(0)}}
}
impl HdHeaders {
    fn begin(&mut self) {self.current.fill(0);}
    fn set(&mut self,index:usize,fields:[u32;8]) {
        for (f,v) in self.current[index*32..index*32+32].chunks_exact_mut(4).zip(fields) {
            f.copy_from_slice(&v.to_le_bytes());
        }
    }
    fn flush(&self,queue:&wgpu::Queue,hd:&wgpu::Buffer) {
        if self.last.get()==Some(self.current) {
            self.reused.set(self.reused.get().saturating_add(1));
        } else {
            queue.write_buffer(hd,0,&self.current);
            self.last.set(Some(self.current));
            self.writes.set(self.writes.get().saturating_add(1));
        }
    }
}
pub struct ResidentWorld {
    light_pipeline:wgpu::RenderPipeline, light_layout:wgpu::BindGroupLayout,
    compose_pipeline:wgpu::RenderPipeline, compose_layout:wgpu::BindGroupLayout,
    params:wgpu::Buffer, sprite_draws:wgpu::Buffer, sprite_pixels:wgpu::Buffer,
    hd:wgpu::Buffer,hd_cache:HdCache,hd_headers:HdHeaders,hd_asset_uploads:u64,hd_asset_bytes:u64,actor_hd_active:bool,terrain_staged:[bool;MAX_TERRAIN_SPRITES],
    current_draws:Vec<SpriteDraw>,
    draws_delta:BufferDelta,pixels_delta:BufferDelta,upload_stats:UploadStats,
    light_dirty:Cell<bool>,light_params:Cell<[u8;CROP_AT]>,last_light_params:Cell<Option<[u8;CROP_AT]>>,light_reused:Cell<u64>,
    targets:Option<Targets>, compose_bind:Option<wgpu::BindGroup>, target_epoch:u64, draw_count:usize,
}
fn texture_entry(binding:u32,sample_type:wgpu::TextureSampleType)->wgpu::BindGroupLayoutEntry {
    wgpu::BindGroupLayoutEntry {binding,visibility:wgpu::ShaderStages::FRAGMENT,
        ty:wgpu::BindingType::Texture {sample_type,view_dimension:wgpu::TextureViewDimension::D2,multisampled:false},count:None}
}
pub(crate) fn storage_entry(binding:u32)->wgpu::BindGroupLayoutEntry {
    wgpu::BindGroupLayoutEntry {binding,visibility:wgpu::ShaderStages::FRAGMENT,
        ty:wgpu::BindingType::Buffer {ty:wgpu::BufferBindingType::Storage {read_only:true},
            has_dynamic_offset:false,min_binding_size:None},count:None}
}
pub(crate) fn pipeline(device:&wgpu::Device,name:&str,layout:&wgpu::BindGroupLayout,shader:&str,
    output:wgpu::TextureFormat,entry:&str)->wgpu::RenderPipeline {
    let pipe_layout=device.create_pipeline_layout(&wgpu::PipelineLayoutDescriptor {
        label:Some(name),bind_group_layouts:&[layout],push_constant_ranges:&[]});
    let sm=device.create_shader_module(wgpu::ShaderModuleDescriptor {label:Some(name),source:wgpu::ShaderSource::Wgsl(shader.into())});
    device.create_render_pipeline(&wgpu::RenderPipelineDescriptor {
        label:Some(name),layout:Some(&pipe_layout),
        vertex:wgpu::VertexState {module:&sm,entry_point:"vs_main",buffers:&[]},
        fragment:Some(wgpu::FragmentState {module:&sm,entry_point:entry,targets:&[Some(wgpu::ColorTargetState {
            format:output,blend:None,write_mask:wgpu::ColorWrites::ALL})]}),
        primitive:wgpu::PrimitiveState::default(),depth_stencil:None,multisample:wgpu::MultisampleState::default(),multiview:None})
}
fn texture(device:&wgpu::Device,name:&str,dims:[u32;2],format:wgpu::TextureFormat,usage:wgpu::TextureUsages)->wgpu::Texture {
    device.create_texture(&wgpu::TextureDescriptor {label:Some(name),size:wgpu::Extent3d {width:dims[0],height:dims[1],depth_or_array_layers:1},
        mip_level_count:1,sample_count:1,dimension:wgpu::TextureDimension::D2,format,usage,view_formats:&[]})
}
impl ResidentWorld {
    pub fn new(device:&wgpu::Device,output:wgpu::TextureFormat)->Result<Self,String> {
        device.push_error_scope(wgpu::ErrorFilter::Validation);
        let light_layout=device.create_bind_group_layout(&wgpu::BindGroupLayoutDescriptor {label:Some("T5C world light layout"),
            entries:&[texture_entry(0,wgpu::TextureSampleType::Uint),texture_entry(1,wgpu::TextureSampleType::Uint),
            wgpu::BindGroupLayoutEntry {binding:2,visibility:wgpu::ShaderStages::FRAGMENT,
                ty:wgpu::BindingType::Buffer {ty:wgpu::BufferBindingType::Uniform,has_dynamic_offset:false,min_binding_size:wgpu::BufferSize::new(LIGHT_PARAM_BYTES as u64)},count:None},
            texture_entry(3,wgpu::TextureSampleType::Uint),storage_entry(4),storage_entry(5),texture_entry(6,wgpu::TextureSampleType::Uint)]});
        let compose_layout=device.create_bind_group_layout(&wgpu::BindGroupLayoutDescriptor {label:Some("T5C world compose layout"),
            entries:&[texture_entry(0,wgpu::TextureSampleType::Float {filterable:false}),texture_entry(1,wgpu::TextureSampleType::Uint),
                texture_entry(2,wgpu::TextureSampleType::Uint),texture_entry(3,wgpu::TextureSampleType::Uint),
                storage_entry(4),storage_entry(5),
                wgpu::BindGroupLayoutEntry {binding:6,visibility:wgpu::ShaderStages::FRAGMENT,
                    ty:wgpu::BindingType::Buffer {ty:wgpu::BufferBindingType::Uniform,has_dynamic_offset:false,
                        min_binding_size:wgpu::BufferSize::new(LIGHT_PARAM_BYTES as u64)},count:None},
                texture_entry(7,wgpu::TextureSampleType::Uint),texture_entry(8,wgpu::TextureSampleType::Uint),
                storage_entry(9),texture_entry(10,wgpu::TextureSampleType::Uint)]});
        let light_pipeline=pipeline(device,"T5C resident lighting",&light_layout,include_str!("world_light.wgsl"),LIT_FORMAT,"fs_light");
        let compose_pipeline=pipeline(device,"T5C resident composition",&compose_layout,concat!(include_str!("world_composite.wgsl"),include_str!("world_hd.wgsl")),output,
            if output.is_srgb() {"fs_srgb"} else {"fs_linear"});
        let params=device.create_buffer(&wgpu::BufferDescriptor {label:Some("resident light params"),size:LIGHT_PARAM_BYTES as u64,
            usage:wgpu::BufferUsages::UNIFORM|wgpu::BufferUsages::COPY_DST,mapped_at_creation:false});
        let sprite_draws=device.create_buffer(&wgpu::BufferDescriptor {label:Some("resident mixed RAW/NCK draw records"),
            size:(MAX_SPRITES*36) as u64,usage:wgpu::BufferUsages::STORAGE|wgpu::BufferUsages::COPY_DST,mapped_at_creation:false});
        let sprite_pixels=device.create_buffer(&wgpu::BufferDescriptor {label:Some("resident RAW RGB565 and NCK RGBA masks"),
            size:MAX_SPRITE_BYTES as u64,usage:wgpu::BufferUsages::STORAGE|wgpu::BufferUsages::COPY_DST,mapped_at_creation:false});
        let hd_size=if cfg!(test) || std::env::var("T5C_WORLD_HD").ok().as_deref()==Some("1") {HD_BYTES} else {HD_HEADER};
        let hd=device.create_buffer(&wgpu::BufferDescriptor {label:Some("T5C native RGBA8 artwork cache"),
            size:hd_size as u64,usage:wgpu::BufferUsages::STORAGE|wgpu::BufferUsages::COPY_DST,mapped_at_creation:false});
        if let Some(e)=pollster::block_on(device.pop_error_scope()) {return Err(format!("resident world pipeline validation: {e}"));}
        Ok(Self {light_pipeline,light_layout,compose_pipeline,compose_layout,params,sprite_draws,sprite_pixels,hd,hd_cache:Default::default(),hd_headers:Default::default(),hd_asset_uploads:0,hd_asset_bytes:0,actor_hd_active:false,terrain_staged:[false;MAX_TERRAIN_SPRITES],current_draws:Vec::new(),draws_delta:Default::default(),pixels_delta:Default::default(),upload_stats:Default::default(),light_dirty:Cell::new(true),light_params:Cell::new([0;CROP_AT]),last_light_params:Cell::new(None),light_reused:Cell::new(0),targets:None,compose_bind:None,target_epoch:0,draw_count:0})
    }
    pub fn stage_with_sprites(&mut self,device:&wgpu::Device,queue:&wgpu::Queue,desc:LightDesc,source:&[u8],
        light:&[u8],reference:&[u8],final_texture:&wgpu::Texture,sprites:Option<&SpriteInput<'_>>)->Result<SpriteStats,String> {
        self.compose_bind=None;self.draw_count=0;self.current_draws.clear();
        self.hd_cache.begin();self.actor_hd_active=false;self.terrain_staged.fill(false);
        self.hd_headers.begin();
        let (n,l)=desc.lengths().ok_or("invalid resident world dimensions/mode")?;
        let dims=[desc.width,desc.height]; let ld=desc.light_size();
        if source.len()!=n || reference.len()!=n || light.len()!=l || final_texture.width()!=dims[0] ||
            final_texture.height()!=dims[1] || final_texture.format()!=native_frame::FORMAT ||
            dims.iter().any(|d|*d>device.limits().max_texture_dimension_2d) {
            return Err("invalid resident world input lengths or frame format".into());
        }
        let stats=match sprites {
            Some(s)=>s.stats(dims).ok_or("invalid resident mixed sprite ownership data")?,
            None=>SpriteStats::default(),
        };
        let usage=wgpu::TextureUsages::COPY_DST|wgpu::TextureUsages::TEXTURE_BINDING;
        if self.targets.as_ref().map(|t|(t.dims,t.light_dims))!=Some((dims,ld)) {
            let source=texture(device,"world before lighting",dims,native_frame::FORMAT,usage);
            let light=texture(device,"world lightmap",ld,native_frame::FORMAT,usage);
            let reference=texture(device,"world CPU lighting reference",dims,native_frame::FORMAT,usage);
            let owners=texture(device,"world resident mixed ownership",dims,wgpu::TextureFormat::R16Uint,usage);
            let shadow=texture(device,"world common shadow layer",dims,wgpu::TextureFormat::Rgba8Uint,usage);
            let lit=texture(device,"world resident RGBA8",dims,LIT_FORMAT,wgpu::TextureUsages::RENDER_ATTACHMENT|wgpu::TextureUsages::TEXTURE_BINDING|wgpu::TextureUsages::COPY_SRC);
            let lit_view=lit.create_view(&Default::default());
            let sv=source.create_view(&Default::default());let lv=light.create_view(&Default::default());
            let ov=owners.create_view(&Default::default());let sh=shadow.create_view(&Default::default());
            let light_bind=device.create_bind_group(&wgpu::BindGroupDescriptor {label:Some("resident light binding"),layout:&self.light_layout,
                entries:&[wgpu::BindGroupEntry {binding:0,resource:wgpu::BindingResource::TextureView(&sv)},
                wgpu::BindGroupEntry {binding:1,resource:wgpu::BindingResource::TextureView(&lv)},
                wgpu::BindGroupEntry {binding:2,resource:self.params.as_entire_binding()},
                wgpu::BindGroupEntry {binding:3,resource:wgpu::BindingResource::TextureView(&ov)},
                wgpu::BindGroupEntry {binding:4,resource:self.sprite_draws.as_entire_binding()},
                wgpu::BindGroupEntry {binding:5,resource:self.sprite_pixels.as_entire_binding()},
                    wgpu::BindGroupEntry {binding:6,resource:wgpu::BindingResource::TextureView(&sh)}]});
            self.target_epoch=self.target_epoch.wrapping_add(1);
            self.light_dirty.set(true);
            self.targets=Some(Targets {dims,light_dims:ld,source,light,reference,owners,shadow,_lit:lit,lit_view,light_bind,
                source_delta:Default::default(),light_delta:Default::default(),reference_delta:Default::default(),
                owners_delta:Default::default(),shadow_delta:Default::default()});
        }
        let t=self.targets.as_mut().ok_or("resident world targets missing")?;
        let source_stats=t.source_delta.upload(queue,&t.source,source,2,dims[0] as usize*2)?;
        let light_stats=t.light_delta.upload(queue,&t.light,light,2,ld[0] as usize*2)?;
        if source_stats.writes!=0 || light_stats.writes!=0 {self.light_dirty.set(true);}
        self.upload_stats.add(source_stats);self.upload_stats.add(light_stats);
        self.upload_stats.add(t.reference_delta.upload(queue,&t.reference,reference,2,dims[0] as usize*2)?);
        let sprite_count=if let Some(s)=sprites {
            self.current_draws.extend_from_slice(s.draws);
            let mut draw_bytes=[0u8;MAX_SPRITES*36];
            for (record,d) in draw_bytes.chunks_exact_mut(36).zip(s.draws) {
                for (field,v) in record.chunks_exact_mut(4).zip([d.offset_words,d.x,d.y,d.width,d.height,d.format,d.keyed,d.low,d.high]) {
                    field.copy_from_slice(&v.to_le_bytes());
                }
            }
            let draws=self.draws_delta.upload(queue,&self.sprite_draws,&draw_bytes[..36*s.draws.len()]);
            let pixels=self.pixels_delta.upload(queue,&self.sprite_pixels,s.pixels);
            // u16 ownership ABI; supported targets are little endian.
            let owner_bytes=unsafe {std::slice::from_raw_parts(s.owners.as_ptr().cast::<u8>(),s.owners.len()*2)};
            let owners=t.owners_delta.upload(queue,&t.owners,owner_bytes,2,dims[0] as usize*2)?;
            if draws.writes!=0 || pixels.writes!=0 || owners.writes!=0 {self.light_dirty.set(true);}
            self.upload_stats.add(draws);self.upload_stats.add(pixels);self.upload_stats.add(owners);
            s.draws.len() as u32
        } else {0};
        self.draw_count=sprite_count as usize;
        let mut bytes=[0u8;LIGHT_PARAM_BYTES]; for (i,v) in [desc.mode,desc.mask,desc.step,sprite_count].into_iter().enumerate() {
            bytes[i*4..i*4+4].copy_from_slice(&v.to_le_bytes());}
        let terrain_count=self.current_draws.iter().take_while(|d|d.format==TERRAIN).count() as u32;
        bytes[SHADOW_FLAG_AT+8..SHADOW_FLAG_AT+12].copy_from_slice(&terrain_count.to_le_bytes());
        for (i,v) in [0u32,0,desc.width,desc.height].into_iter().enumerate() {
            bytes[CROP_AT+i*4..CROP_AT+i*4+4].copy_from_slice(&v.to_le_bytes());
        }
        queue.write_buffer(&self.params,0,&bytes);
        self.light_params.set(bytes[..CROP_AT].try_into().expect("light parameter layout"));
        let rv=t.reference.create_view(&Default::default());let fv=final_texture.create_view(&Default::default());
        let ov=t.owners.create_view(&Default::default());let lv=t.light.create_view(&Default::default());
        let sv=t.source.create_view(&Default::default());let sh=t.shadow.create_view(&Default::default());
        self.compose_bind=Some(device.create_bind_group(&wgpu::BindGroupDescriptor {label:Some("resident final composition binding"),layout:&self.compose_layout,
            entries:&[wgpu::BindGroupEntry {binding:0,resource:wgpu::BindingResource::TextureView(&t.lit_view)},
                wgpu::BindGroupEntry {binding:1,resource:wgpu::BindingResource::TextureView(&rv)},
                wgpu::BindGroupEntry {binding:2,resource:wgpu::BindingResource::TextureView(&fv)},
                wgpu::BindGroupEntry {binding:3,resource:wgpu::BindingResource::TextureView(&ov)},
                wgpu::BindGroupEntry {binding:4,resource:self.sprite_draws.as_entire_binding()},
                wgpu::BindGroupEntry {binding:5,resource:self.sprite_pixels.as_entire_binding()},
                wgpu::BindGroupEntry {binding:6,resource:self.params.as_entire_binding()},
                wgpu::BindGroupEntry {binding:7,resource:wgpu::BindingResource::TextureView(&lv)},
                wgpu::BindGroupEntry {binding:8,resource:wgpu::BindingResource::TextureView(&sv)},
                wgpu::BindGroupEntry {binding:9,resource:self.hd.as_entire_binding()},
                wgpu::BindGroupEntry {binding:10,resource:wgpu::BindingResource::TextureView(&sh)}]}));
        Ok(stats)
    }
    pub fn set_crop(&self,queue:&wgpu::Queue,crop:[u32;4])->Result<(),String> {
        let t=self.targets.as_ref().ok_or("world crop targets")?;
        let [x,y,w,h]=crop;
        if self.compose_bind.is_none() || w==0 || h==0 || x>t.dims[0] || y>t.dims[1] ||
            w>t.dims[0]-x || h>t.dims[1]-y {return Err("invalid world crop".into());}
        let mut bytes=[0u8;16];
        for (f,v) in bytes.chunks_exact_mut(4).zip(crop) { f.copy_from_slice(&v.to_le_bytes()); }
        queue.write_buffer(&self.params,CROP_AT as u64,&bytes);
        Ok(())
    }
    pub fn stage_common_shadows(&mut self,queue:&wgpu::Queue,pixels:&[u8])->Result<(),String> {
        let t=self.targets.as_mut().ok_or("common shadow targets")?;
        if self.compose_bind.is_none() || pixels.len()!=t.dims[0] as usize*t.dims[1] as usize*4 {
            return Err("invalid common shadow dimensions".into());
        }
        let stats=t.shadow_delta.upload(queue,&t.shadow,pixels,4,t.dims[0] as usize*4)?;
        if stats.writes!=0 {self.light_dirty.set(true);}
        self.upload_stats.add(stats);
        // Each normal world stage zeroes the flag; no stale texture use.
        queue.write_buffer(&self.params,SHADOW_FLAG_AT as u64,&1u32.to_le_bytes());
        let mut params=self.light_params.get();
        params[SHADOW_FLAG_AT..SHADOW_FLAG_AT+4].copy_from_slice(&1u32.to_le_bytes());
        self.light_params.set(params);
        Ok(())
    }
    // old ABI: immutable process-lifetime pointer from the previous client.
    pub fn stage_hd(&mut self,queue:&wgpu::Queue,index:usize,pixels:&[u8],w:u32,h:u32,scale:u32,crop_x:u32,crop_y:u32,mirror:u32)->Result<(),String> {
        self.stage_hd_key(queue,index,pixels,w,h,scale,crop_x,crop_y,mirror,(false,pixels.as_ptr() as usize,w,h),0)
    }
    // New ABI uses a monotonic decoder generation, never a recycled address.
    pub fn stage_hd_id(&mut self,queue:&wgpu::Queue,index:usize,pixels:&[u8],w:u32,h:u32,scale:u32,crop_x:u32,crop_y:u32,mirror:u32,id:u32)->Result<(),String> {
        if id==0 {return Err("HD asset identity".into());}
        self.stage_hd_key(queue,index,pixels,w,h,scale,crop_x,crop_y,mirror,(true,id as usize,w,h),0)
    }
    // Only the native client can assign an exact frame-local actor group.
    // The old ABI is unchanged. The new one does not change texture identity.
    pub fn stage_hd_actor(&mut self,queue:&wgpu::Queue,index:usize,pixels:&[u8],w:u32,h:u32,scale:u32,crop_x:u32,crop_y:u32,mirror:u32,id:u32,group:u32)->Result<(),String> {
        if id==0 || group&255==0 || (group&255) as usize>MAX_DYNAMIC_SPRITES || group&!511!=0 || scale!=4 ||
            self.current_draws.get(index).map_or(true,|d|d.format==HD_RAW || d.format==TERRAIN) {return Err("HD actor group".into());}
        self.stage_hd_key(queue,index,pixels,w,h,scale,crop_x,crop_y,mirror,(true,id as usize,w,h),group)?;
        if !self.actor_hd_active {
            queue.write_buffer(&self.params,(SHADOW_FLAG_AT+4) as u64,&1u32.to_le_bytes());
            self.actor_hd_active=true;
        }
        Ok(())
    }
    fn stage_hd_key(&mut self,queue:&wgpu::Queue,index:usize,pixels:&[u8],w:u32,h:u32,scale:u32,crop_x:u32,crop_y:u32,mirror:u32,key:HdKey,group:u32)->Result<(),String> {
        let d=self.current_draws.get(index).ok_or("HD draw index")?;
        if !matches!(scale,1|2|4) || w==0 || h==0 || w>2048 || h>2048 ||
            w%scale!=0 || h%scale!=0 || w/scale>512 || h/scale>512 || mirror>1 ||
            crop_x>w/scale || d.width>w/scale-crop_x || crop_y>h/scale || d.height>h/scale-crop_y ||
            pixels.len()!=w as usize*h as usize*4 {return Err("HD dimensions".into());}
        let (offset,upload)=self.hd_cache.stage(key,pixels.len(),self.hd.size() as usize)
            .ok_or("HD GPU live frame exceeds available cache")?;
        if upload {
            queue.write_buffer(&self.hd,offset as u64,pixels);
            self.hd_asset_uploads=self.hd_asset_uploads.saturating_add(1);
            self.hd_asset_bytes=self.hd_asset_bytes.saturating_add(pixels.len() as u64);
        }
        let offset=(offset/4) as u32;
        self.hd_headers.set(index,[offset,w,h,scale,crop_x,crop_y,mirror,group]);
        if d.format==TERRAIN {self.terrain_staged[index]=true;}
        Ok(())
    }
    pub fn draw_count(&self)->usize {self.draw_count}
    pub fn terrain_staged_count(&self)->usize {self.terrain_staged.iter().filter(|&&v|v).count()}
    // Tags are frame-local payload, mapped to persistent inter-frame slots by
    // MotionRenderer; every stage resets them even without motion metadata.
    pub fn set_actor_slots(&self,queue:&wgpu::Queue,slots:&[u32;MAX_SPRITES]) {
        let mut bytes=[0u8;MAX_SPRITES*4];
        for (i,tag) in slots.iter().take(self.draw_count).enumerate() {
            if *tag<=128 {bytes[i*4..i*4+4].copy_from_slice(&tag.to_le_bytes());}
        }
        queue.write_buffer(&self.params,16,&bytes);
        let mut params=self.light_params.get();
        params[16..SHADOW_FLAG_AT].copy_from_slice(&bytes);
        self.light_params.set(params);
    }
    pub(crate) fn actor_geometry(&self)->Option<ActorGeometry<'_>> {
        let t=self.targets.as_ref()?;
        self.compose_bind.as_ref()?;
        if self.draw_count==0 {return None;}
        Some(ActorGeometry {owners:&t.owners,light:&t.light,source:&t.source,shadow:&t.shadow,
            draws:&self.sprite_draws,pixels:&self.sprite_pixels,params:&self.params,hd:&self.hd})
    }
    pub fn motion_input(&self)->Option<(&wgpu::Texture,&wgpu::Texture,u64)> {
        let t=self.targets.as_ref()?;
        self.compose_bind.as_ref()?;
        Some((&t._lit,&t.reference,self.target_epoch))
    }
    pub fn hd_upload_totals(&self)->(u64,u64,u64,u64) {
        (self.hd_headers.writes.get(),self.hd_headers.reused.get(),self.hd_asset_uploads,self.hd_asset_bytes)
    }
    pub fn encode_light(&self,queue:&wgpu::Queue,encoder:&mut wgpu::CommandEncoder)->bool {
        let Some(t)=self.targets.as_ref() else {return false;};
        if self.compose_bind.is_none() {return false;}
        self.hd_headers.flush(queue,&self.hd);
        // RGB and actor-ID alpha depend on all source textures, ordered masks,
        // light mode, shadow flag and actor tags. Never reuse based on camera
        // position or a probabilistic hash. Crop, HD and reference only affect
        // composition; they do not occur in world_light.wgsl.
        if delta_upload::enabled() && !self.light_dirty.get() &&
            self.last_light_params.get()==Some(self.light_params.get()) {
            self.light_reused.set(self.light_reused.get()+1);
            return true;
        }
        let attachments=[Some(wgpu::RenderPassColorAttachment {view:&t.lit_view,resolve_target:None,
            ops:wgpu::Operations {load:wgpu::LoadOp::Clear(wgpu::Color::BLACK),store:wgpu::StoreOp::Store}})];
        let mut pass=encoder.begin_render_pass(&wgpu::RenderPassDescriptor {label:Some("T5C GPU-resident lighting"),
            color_attachments:&attachments,depth_stencil_attachment:None,timestamp_writes:None,occlusion_query_set:None});
        pass.set_pipeline(&self.light_pipeline);pass.set_bind_group(0,&t.light_bind,&[]);pass.draw(0..3,0..1);
        true
    }
    // A discarded encoder must never mark the result valid. Only call this
    // after submitting a command buffer containing encode_light.
    pub fn mark_light_submitted(&self) {
        self.light_dirty.set(false);
        self.last_light_params.set(Some(self.light_params.get()));
    }
    pub fn upload_totals(&self)->(UploadStats,u64) {(self.upload_stats,self.light_reused.get())}
    pub fn draw<'a>(&'a self,pass:&mut wgpu::RenderPass<'a>)->bool {
        let Some(bind)=self.compose_bind.as_ref() else {return false;};
        pass.set_pipeline(&self.compose_pipeline);pass.set_bind_group(0,bind,&[]);pass.draw(0..3,0..1);
        true
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    fn words(v:&[u16])->Vec<u8> {v.iter().flat_map(|p|p.to_le_bytes()).collect()}
    fn rgb(v:u16)->[u8;4] {
        let v=u32::from(v);
        [((((v>>11)&31)*255+15)/31) as u8,((((v>>5)&63)*255+31)/63) as u8,(((v&31)*255+15)/31) as u8,255]
    }
    fn cpu_light(p:u16,l:u16)->u16 {
        let p=u32::from(p);let l=u32::from(l);
        ((((p&0xf800)*(l&0x7c00)>>15)&0xf800)|
         (((p&0x07e0)*(l&0x03e0)>>10)&0x07e0)|
         (((p&0x001f)*(l&0x001f)>>5)&0x001f)) as u16
    }
    #[test]
    fn resident_contract_dimensions() {
        let d=LightDesc {width:1280,height:800,mode:0,mask:0,step:0};
        assert_eq!(d.lengths(),Some((2048000,512000)));
        assert_eq!(LightDesc {mode:1,mask:0x7bef,step:1,..d}.lengths(),Some((2048000,2)));
        for bad in [LightDesc {width:1279,..d},LightDesc {height:0,..d},LightDesc {mode:9,..d},
            LightDesc {step:6,mode:1,..d},LightDesc {mask:1,..d}] {assert!(bad.lengths().is_none());}
    }
    fn render(device:&wgpu::Device,queue:&wgpu::Queue,r:&mut ResidentWorld,desc:LightDesc,source:&[u8],
        light:&[u8],reference:&[u8],final_pixels:&[u8],format:wgpu::TextureFormat)->Vec<u8> {
        render_sprites(device,queue,r,desc,source,light,reference,final_pixels,format,None)
    }
    fn render_sprites(device:&wgpu::Device,queue:&wgpu::Queue,r:&mut ResidentWorld,desc:LightDesc,source:&[u8],
        light:&[u8],reference:&[u8],final_pixels:&[u8],format:wgpu::TextureFormat,sprites:Option<&SpriteInput<'_>>)->Vec<u8> {
        let dims=[desc.width,desc.height];
        let final_texture=texture(device,"resident test final",dims,native_frame::FORMAT,wgpu::TextureUsages::COPY_DST|wgpu::TextureUsages::TEXTURE_BINDING);
        native_frame::upload(queue,&final_texture,final_pixels,dims[0],dims[1],dims[0] as usize*2).unwrap();
        r.stage_with_sprites(device,queue,desc,source,light,reference,&final_texture,sprites).unwrap();
        render_output(device,queue,r,dims,format)
    }
    fn render_output(device:&wgpu::Device,queue:&wgpu::Queue,r:&ResidentWorld,dims:[u32;2],format:wgpu::TextureFormat)->Vec<u8> {
        let target=texture(device,"resident test output",dims,format,wgpu::TextureUsages::RENDER_ATTACHMENT|wgpu::TextureUsages::COPY_SRC);
        let view=target.create_view(&Default::default());
        let row=(dims[0]*4+255)&!255;
        let buffer=device.create_buffer(&wgpu::BufferDescriptor {label:Some("TEST ONLY resident readback"),size:u64::from(row)*u64::from(dims[1]),
            usage:wgpu::BufferUsages::COPY_DST|wgpu::BufferUsages::MAP_READ,mapped_at_creation:false});
        let mut encoder=device.create_command_encoder(&Default::default());
        assert!(r.encode_light(queue,&mut encoder));
        {
            let attachments=[Some(wgpu::RenderPassColorAttachment {view:&view,resolve_target:None,
                ops:wgpu::Operations {load:wgpu::LoadOp::Clear(wgpu::Color::BLACK),store:wgpu::StoreOp::Store}})];
            let mut pass=encoder.begin_render_pass(&wgpu::RenderPassDescriptor {label:Some("resident test composite"),
                color_attachments:&attachments,depth_stencil_attachment:None,timestamp_writes:None,occlusion_query_set:None});
            assert!(r.draw(&mut pass));
        }
        encoder.copy_texture_to_buffer(wgpu::ImageCopyTexture {texture:&target,mip_level:0,origin:wgpu::Origin3d::ZERO,aspect:wgpu::TextureAspect::All},
            wgpu::ImageCopyBuffer {buffer:&buffer,layout:wgpu::ImageDataLayout {offset:0,bytes_per_row:Some(row),rows_per_image:Some(dims[1])}},
            wgpu::Extent3d {width:dims[0],height:dims[1],depth_or_array_layers:1});
        queue.submit(Some(encoder.finish()));
        r.mark_light_submitted();
        let slice=buffer.slice(..);
        let (tx,rx)=std::sync::mpsc::channel();
        slice.map_async(wgpu::MapMode::Read,move |v|{let _=tx.send(v);});
        device.poll(wgpu::Maintain::Wait);
        rx.recv().unwrap().unwrap();
        let data=slice.get_mapped_range();
        let out=(0..dims[1] as usize).flat_map(|y|data[y*row as usize..y*row as usize+dims[0] as usize*4].to_vec()).collect();
        drop(data);buffer.unmap();out
    }
    #[test]
    fn headless_common_shadow_layer_single_opacity_and_reset() {
        let instance=wgpu::Instance::new(wgpu::InstanceDescriptor {backends:wgpu::Backends::DX12|wgpu::Backends::VULKAN,
            dx12_shader_compiler:wgpu::Dx12Compiler::Fxc,..Default::default()});
        let Some(adapter)=pollster::block_on(instance.request_adapter(&wgpu::RequestAdapterOptions::default())) else {
            eprintln!("common shadow GPU test skipped: no adapter");return;
        };
        let (device,queue)=pollster::block_on(adapter.request_device(&wgpu::DeviceDescriptor {label:Some("common shadow test"),
            required_features:wgpu::Features::empty(),required_limits:wgpu::Limits::downlevel_defaults()},None)).unwrap();
        let format=wgpu::TextureFormat::Rgba8Unorm;
        let mut r=ResidentWorld::new(&device,format).unwrap();
        let desc=LightDesc {width:4,height:2,mode:1,mask:65535,step:0};
        let source=words(&[0,0x7bef,0,0,0xffff,0xffff,0xffff,0xffff]);
        let reference=source.clone();
        let final_texture=texture(&device,"shadow final",[4,2],native_frame::FORMAT,wgpu::TextureUsages::COPY_DST|wgpu::TextureUsages::TEXTURE_BINDING);
        let mut final_pixels=reference.clone();final_pixels[6..8].copy_from_slice(&0x07e0u16.to_le_bytes());
        native_frame::upload(&queue,&final_texture,&final_pixels,4,2,8).unwrap();
        r.stage_with_sprites(&device,&queue,desc,&source,&[0,0],&reference,&final_texture,None).unwrap();
        let mut shadow=[0u8;32];
        shadow[..16].copy_from_slice(&[255,255,160,160, 255,255,160,160, 255,255,128,0, 255,255,160,160]);
        r.stage_common_shadows(&queue,&shadow).unwrap();
        let out=render_output(&device,&queue,&r,[4,2],format);
        assert_eq!(&out[..4],&out[4..8],"shadow overlap and standalone use the same max opacity");
        assert!((i16::from(out[0])-96).abs()<=1,"single 160/256 opacity, not double");
        assert!((i16::from(out[8])-128).abs()<=1);
        assert_eq!(&out[12..16],&rgb(0x07e0),"post-light overlay remains opaque");
        // Identical light inputs, including the re-enabled shadow layer,
        // preserve the rendered texture. Then test that removing the shadow
        // still invalidates it even when every texture is byte-identical.
        r.stage_with_sprites(&device,&queue,desc,&source,&[0,0],&reference,&final_texture,None).unwrap();
        r.stage_common_shadows(&queue,&shadow).unwrap();
        assert_eq!(render_output(&device,&queue,&r,[4,2],format),out);
        if delta_upload::enabled() {assert_eq!(r.upload_totals().1,1);}
        r.stage_with_sprites(&device,&queue,desc,&source,&[0,0],&reference,&final_texture,None).unwrap();
        let out=render_output(&device,&queue,&r,[4,2],format);
        assert_eq!(&out[..4],&rgb(0));assert_eq!(&out[4..8],&rgb(0x7bef));
        eprintln!("GPU common shadow layer: single max opacity, independent original base, overlay and reset PASS ({:?})",adapter.get_info().backend);
    }

    #[test]
    fn hd_cache_recycles_ranges_without_overwriting_active_frame() {
        let mut cache=HdCache::default();
        let key=|id| (true,id,1,1);
        let cap=HD_HEADER+16;
        cache.begin();
        assert_eq!(cache.stage(key(1),8,cap),Some((HD_HEADER,true)));
        assert_eq!(cache.stage(key(2),8,cap),Some((HD_HEADER+8,true)));
        assert_eq!(cache.stage(key(1),8,cap),Some((HD_HEADER,false)));
        assert!(cache.stage(key(3),4,cap).is_none());
        cache.begin();
        assert_eq!(cache.stage(key(2),8,cap),Some((HD_HEADER+8,false)));
        assert_eq!(cache.stage(key(3),8,cap),Some((HD_HEADER,true)));
        assert!(!cache.entries.contains_key(&key(1)));
        assert!(cache.stage(key(1),8,cap).is_none());
        cache.begin();
        assert_eq!(cache.stage(key(4),16,cap),Some((HD_HEADER,true)));
        assert_eq!(cache.entries.len(),1);
    }
    #[test]
    fn headless_world_hd_native_subpixels_mirror_and_reset() {
        let instance=wgpu::Instance::new(wgpu::InstanceDescriptor {backends:wgpu::Backends::DX12|wgpu::Backends::VULKAN,
            dx12_shader_compiler:wgpu::Dx12Compiler::Fxc,..Default::default()});
        let Some(adapter)=pollster::block_on(instance.request_adapter(&wgpu::RequestAdapterOptions::default())) else {
            eprintln!("world HD GPU test skipped: no adapter");return;
        };
        let (device,queue)=pollster::block_on(adapter.request_device(&wgpu::DeviceDescriptor {label:Some("world HD test"),
            required_features:wgpu::Features::empty(),required_limits:wgpu::Limits::downlevel_defaults()},None)).unwrap();
        let format=wgpu::TextureFormat::Rgba8Unorm;
        let mut r=ResidentWorld::new(&device,format).unwrap();
        let desc=LightDesc {width:2,height:2,mode:1,mask:65535,step:0};
        let source=words(&[0,0x001f,0,0]);let reference=words(&[0xffff,0x001f,0,0]);
        let final_texture=texture(&device,"HD final",[2,2],native_frame::FORMAT,wgpu::TextureUsages::COPY_DST|wgpu::TextureUsages::TEXTURE_BINDING);
        native_frame::upload(&queue,&final_texture,&reference,2,2,4).unwrap();
        let draws=[SpriteDraw {width:1,height:1,format:RAW,..Default::default()}];
        let sprites=SpriteInput {owners:&[1,0,0,0],draws:&draws,pixels:&[255,255,0,0],owned:1};
        let hd=[255,0,0,255, 0,255,0,255, 0,0,255,255, 255,255,0,255];
        r.stage_with_sprites(&device,&queue,desc,&source,&[0,0],&reference,&final_texture,Some(&sprites)).unwrap();
        r.stage_hd(&queue,0,&hd,2,2,2,0,0,0).unwrap();
        let out=render_output(&device,&queue,&r,[4,4],format);
        assert_eq!(&out[0..8],&hd[0..8]);assert_eq!(&out[16..24],&hd[8..16]);
        assert_eq!(&out[8..12],&rgb(0x001f));
        let cached=r.hd_cache.entries.len();
        r.stage_hd(&queue,0,&hd,2,2,2,0,0,1).unwrap();
        assert_eq!(r.hd_cache.entries.len(),cached);
        let out=render_output(&device,&queue,&r,[4,4],format);
        assert_eq!(&out[0..4],&hd[4..8]);assert_eq!(&out[4..8],&hd[0..4]);
        r.stage_with_sprites(&device,&queue,desc,&source,&[0,0],&reference,&final_texture,Some(&sprites)).unwrap();
        let mut reused=hd;
        r.stage_hd_id(&queue,0,&reused,2,2,2,0,0,0,11).unwrap();
        assert_eq!(&render_output(&device,&queue,&r,[4,4],format)[..4],&hd[..4]);
        r.stage_with_sprites(&device,&queue,desc,&source,&[0,0],&reference,&final_texture,Some(&sprites)).unwrap();
        reused[..4].copy_from_slice(&[42,19,78,255]);
        r.stage_hd_id(&queue,0,&reused,2,2,2,0,0,0,12).unwrap();
        assert_eq!(&render_output(&device,&queue,&r,[4,4],format)[..4],&reused[..4]);
        r.stage_with_sprites(&device,&queue,desc,&source,&[0,0],&reference,&final_texture,Some(&sprites)).unwrap();
        let out=render_output(&device,&queue,&r,[4,4],format);
        assert_eq!(&out[0..4],&rgb(0xffff));assert_eq!(&out[4..8],&rgb(0xffff));
        eprintln!("GPU world HD native RGBA8 subpixels, mirroring, cache and legacy reset PASS ({:?})",adapter.get_info().backend);
    }

    #[test]
    fn headless_terrain_thresholds_and_reordered_placements() {
        let instance=wgpu::Instance::default();
        let Some(adapter)=pollster::block_on(instance.request_adapter(&wgpu::RequestAdapterOptions::default())) else {
            eprintln!("terrain threshold GPU test skipped: no adapter");return;
        };
        let (device,queue)=pollster::block_on(adapter.request_device(&wgpu::DeviceDescriptor {
            label:Some("terrain threshold GPU test"),required_features:wgpu::Features::empty(),
            required_limits:wgpu::Limits::downlevel_defaults()},None)).unwrap();
        let format=wgpu::TextureFormat::Rgba8Unorm;
        let mut r=ResidentWorld::new(&device,format).unwrap();
        const W:usize=352;
        let desc=LightDesc {width:W as u32,height:2,mode:1,mask:65535,step:0};
        let source=words(&vec![0;2*W]);
        let final_texture=texture(&device,"threshold final",[W as u32,2],native_frame::FORMAT,wgpu::TextureUsages::COPY_DST|wgpu::TextureUsages::TEXTURE_BINDING);
        let art0=[22,71,134,255].repeat(16);
        let art1=[191,44,58,255].repeat(16);
        for n in [223usize,224,225,256,320,223] {
            let mut first=None;
            for reverse in [false,true] {
                let mut reference_words=vec![0;2*W];reference_words[..n].fill(0xffff);reference_words[320..W].fill(0xffff);
                let reference=words(&reference_words);
                native_frame::upload(&queue,&final_texture,&reference,W as u32,2,W*2).unwrap();
                let mut owners=vec![0u16;2*W];
                let mut draws=Vec::new();
                let mut pixels=Vec::new();
                for i in 0..n+MAX_DYNAMIC_SPRITES {
                    let x=if i<n {if reverse {n-1-i}else{i}} else {320+i-n};
                    let kind=if i<n {TERRAIN}else if i<n+16 {NCK}else{RAW};
                    draws.push(SpriteDraw {offset_words:i as u32,x:x as u32,width:1,height:1,format:kind,..Default::default()});
                    owners[x]=(i+1) as u16;
                    pixels.extend_from_slice(if kind==RAW {&[255,255,0,0]} else {&[255,255,255,255]});
                }
                let sprites=SpriteInput {owners:&owners,draws:&draws,pixels:&pixels,owned:(n+MAX_DYNAMIC_SPRITES) as u32};
                r.stage_with_sprites(&device,&queue,desc,&source,&[0,0],&reference,&final_texture,Some(&sprites)).unwrap();
                for (i,d) in draws.iter().take(n).enumerate() {
                    let (art,id)=if d.x%2==0 {(&art0,1)}else{(&art1,2)};
                    r.stage_hd_id(&queue,i,art,4,4,4,0,0,0,id).unwrap();
                }
                r.stage_hd_id(&queue,n+MAX_DYNAMIC_SPRITES-1,&art1,4,4,4,0,0,0,2).unwrap();
                let out=render_output(&device,&queue,&r,[W as u32,2],format);
                for x in 0..W {
                    let expected=if x<n {if x%2==0 {&art0[..4]}else{&art1[..4]}}
                        else if x==W-1 {&art1[..4]}else if x>=320 {&[255,255,255,255]}else{&[0,0,0,255]};
                    assert_eq!(&out[x*4..x*4+4],expected,"terrain threshold {n} reverse {reverse} x {x}");
                }
                assert_eq!(r.terrain_staged_count(),n);
                if let Some(previous)=&first {assert_eq!(previous,&out);}else{first=Some(out);}
            }
        }
        let (_,_,uploads,bytes)=r.hd_upload_totals();
        assert_eq!((uploads,bytes),(2,(art0.len()+art1.len()) as u64));
        eprintln!("GPU terrain thresholds 223/224/225/256/320, reversed order, shrink, 32 dynamic slots PASS ({:?})",adapter.get_info().backend);
    }

    #[test]
    fn headless_full_dynamic_budget_retains_hd_terrain() {
        let instance=wgpu::Instance::default();
        let Some(adapter)=pollster::block_on(instance.request_adapter(&wgpu::RequestAdapterOptions::default())) else {
            eprintln!("HD terrain budget GPU test skipped: no adapter");return;
        };
        let (device,queue)=pollster::block_on(adapter.request_device(&wgpu::DeviceDescriptor {label:Some("HD terrain budget test"),
            required_features:wgpu::Features::empty(),required_limits:wgpu::Limits::downlevel_defaults()},None)).unwrap();
        let format=wgpu::TextureFormat::Rgba8Unorm;
        let mut r=ResidentWorld::new(&device,format).unwrap();
        let width=MAX_SPRITES as u32;
        let desc=LightDesc {width,height:2,mode:1,mask:65535,step:0};
        let source=words(&vec![0;2*MAX_SPRITES]);
        let mut reference_words=vec![0;2*MAX_SPRITES];
        reference_words[..MAX_SPRITES].fill(0xffff);
        let reference=words(&reference_words);
        let final_texture=texture(&device,"budget final",[width,2],native_frame::FORMAT,wgpu::TextureUsages::COPY_DST|wgpu::TextureUsages::TEXTURE_BINDING);
        native_frame::upload(&queue,&final_texture,&reference,width,2,(width*2) as usize).unwrap();
        let draws:Vec<SpriteDraw>=(0..MAX_SPRITES).map(|i|SpriteDraw {offset_words:i as u32,x:i as u32,width:1,height:1,
            format:if i<MAX_TERRAIN_SPRITES {TERRAIN}else if i<MAX_TERRAIN_SPRITES+16 {NCK}else{RAW},..Default::default()}).collect();
        let mut pixels=vec![255u8;MAX_SPRITES*4];
        for p in pixels.chunks_exact_mut(4).skip(MAX_TERRAIN_SPRITES+16) {p[2]=0;p[3]=0;}
        let mut owners=vec![0;2*MAX_SPRITES];
        for (i,p) in owners[..MAX_SPRITES].iter_mut().enumerate() {*p=(i+1) as u16;}
        let sprites=SpriteInput {owners:&owners,draws:&draws,pixels:&pixels,owned:MAX_SPRITES as u32};
        let hd=[22,71,134,255].repeat(16);
        let last=[191,44,58,255].repeat(16);
        // Two successive full frames must keep all reserved terrain HD records,
        // and the highest dynamic index must still select its own HD texture.
        for pass in 0..2 {
            r.stage_with_sprites(&device,&queue,desc,&source,&[0,0],&reference,&final_texture,Some(&sprites)).unwrap();
            if pass==1 {
                let mut shadow=vec![0;2*MAX_SPRITES*4];shadow[..4].copy_from_slice(&[255,255,128,128]);
                r.stage_common_shadows(&queue,&shadow).unwrap();
            }
            for i in 0..MAX_TERRAIN_SPRITES {r.stage_hd_id(&queue,i,&hd,4,4,4,0,0,0,1).unwrap();}
            r.stage_hd_id(&queue,MAX_SPRITES-1,&last,4,4,4,0,0,0,2).unwrap();
            let mut tags=[0;MAX_SPRITES];tags[MAX_SPRITES-1]=42;
            r.set_actor_slots(&queue,&tags);
            let out=render_output(&device,&queue,&r,[width,2],format);
            for i in 0..MAX_TERRAIN_SPRITES {
                if pass==1 && i==0 {
                    for channel in 0..3 {assert!((i32::from(out[channel])*2-i32::from(hd[channel])).abs()<=1);}
                    assert_eq!(out[3],255);
                } else {assert_eq!(&out[i*4..i*4+4],&hd[..4]);}
            }
            assert_eq!(&out[MAX_TERRAIN_SPRITES*4..MAX_TERRAIN_SPRITES*4+4],&rgb(0xffff));
            assert_eq!(&out[(MAX_SPRITES-1)*4..MAX_SPRITES*4],&last[..4]);
        }
        // Full terrain reservation plus a dynamic HD record, but only one metadata queue write
        // across two identical tables. Each unique artwork uploaded once.
        assert_eq!(r.hd_upload_totals(),(1,1,2,(hd.len()+last.len()) as u64));
        // New stage with no HD records: whole table reset, including high
        // dynamic index. No stale terrain survives and no artwork reupload.
        r.stage_with_sprites(&device,&queue,desc,&source,&[0,0],&reference,&final_texture,Some(&sprites)).unwrap();
        let out=render_output(&device,&queue,&r,[width,2],format);
        assert_eq!(&out[..4],&rgb(0xffff));
        assert_eq!(&out[(MAX_SPRITES-1)*4..MAX_SPRITES*4],&rgb(0xffff));
        assert_eq!(r.hd_upload_totals(),(2,1,2,(hd.len()+last.len()) as u64));
        eprintln!("GPU HD batch: {} records, one metadata write, identical reuse, exact reset PASS",MAX_TERRAIN_SPRITES+1); 
        eprintln!("GPU HD terrain reserved slots + full dynamic budget PASS ({:?})",adapter.get_info().backend);
    }

    #[test]
    fn headless_v11_independent_contours_and_actor_layers() {
        let instance=wgpu::Instance::default();
        let Some(adapter)=pollster::block_on(instance.request_adapter(&wgpu::RequestAdapterOptions::default())) else {
            eprintln!("V11 actor GPU test skipped: no adapter");return;
        };
        let (device,queue)=pollster::block_on(adapter.request_device(&wgpu::DeviceDescriptor {label:Some("V11 contours test"),
            required_features:wgpu::Features::empty(),required_limits:wgpu::Limits::downlevel_defaults()},None)).unwrap();
        let format=wgpu::TextureFormat::Rgba8Unorm;
        let mut r=ResidentWorld::new(&device,format).unwrap();
        let desc=LightDesc {width:4,height:2,mode:1,mask:65535,step:0};
        let source=words(&[0x001f,0x001f,0x001f,0x001f,0,0,0,0]);
        let reference=words(&[0x07e0,0x001f,0x001f,0x001f,0,0,0,0]);
        let final_texture=texture(&device,"V11 final",[4,2],native_frame::FORMAT,wgpu::TextureUsages::COPY_DST|wgpu::TextureUsages::TEXTURE_BINDING);
        native_frame::upload(&queue,&final_texture,&reference,4,2,8).unwrap();
        let draws=[SpriteDraw {width:3,height:1,format:RAW,keyed:1,low:65535,high:65535,..Default::default()},
            SpriteDraw {offset_words:2,width:3,height:1,format:RAW,keyed:1,low:65535,high:65535,..Default::default()}];
        let packed=words(&[0xf800,65535,65535,0,0x07e0,65535,65535,0]);
        let sprites=SpriteInput {owners:&[32770,16384,65535,0,0,0,0,0],draws:&draws,pixels:&packed,owned:1};
        let mut body=vec![0u8;12*4*4];let mut top=body.clone();
        for y in 0..4 {for x in 0..12 {
            let at=(y*12+x)*4;
            body[at..at+4].copy_from_slice(&[255,0,0,255]);
            if x<4 {top[at..at+4].copy_from_slice(&[0,255,0,128]);}
        }}
        r.stage_with_sprites(&device,&queue,desc,&source,&[0,0],&reference,&final_texture,Some(&sprites)).unwrap();
        r.stage_hd_actor(&queue,0,&body,12,4,4,0,0,0,1,1).unwrap();
        r.stage_hd_actor(&queue,1,&top,12,4,4,0,0,0,2,1).unwrap();
        let out=render_output(&device,&queue,&r,[16,8],format);
        assert!((i16::from(out[0])-127).abs()<=1 && (i16::from(out[1])-128).abs()<=1 && out[2]==0);
        assert!(out[16]>0 && out[16]<255 && out[18]>0); // narrow feather outside historical key
        assert_eq!(&out[28..32],&rgb(0x001f)); // opaque padding cannot fill the bounding rectangle
        assert_eq!(&out[32..36],&rgb(0x001f)); // conflict untouched
        // Different actors cannot be merged, even if they share images.
        r.stage_with_sprites(&device,&queue,desc,&source,&[0,0],&reference,&final_texture,Some(&sprites)).unwrap();
        r.stage_hd_actor(&queue,0,&body,12,4,4,0,0,0,1,2).unwrap();
        r.stage_hd_actor(&queue,1,&top,12,4,4,0,0,0,2,1).unwrap();
        let out=render_output(&device,&queue,&r,[16,8],format);
        assert_eq!(&out[..4],&rgb(0x07e0));
        // Saturated batches cannot claim a multilayer or expanded cell.
        r.stage_with_sprites(&device,&queue,desc,&source,&[0,0],&reference,&final_texture,Some(&sprites)).unwrap();
        r.stage_hd_actor(&queue,0,&body,12,4,4,0,0,0,1,257).unwrap();
        r.stage_hd_actor(&queue,1,&top,12,4,4,0,0,0,2,257).unwrap();
        let out=render_output(&device,&queue,&r,[16,8],format);
        assert_eq!(&out[..4],&rgb(0x07e0));assert_eq!(&out[16..20],&rgb(0x001f));
        // No V11 stage on next frame, no stale actor flag or header.
        r.stage_with_sprites(&device,&queue,desc,&source,&[0,0],&reference,&final_texture,Some(&sprites)).unwrap();
        assert_eq!(&render_output(&device,&queue,&r,[16,8],format)[16..20],&rgb(0x001f));
        eprintln!("GPU V11 independent alpha, ordered layers, conflicts, saturation and reset PASS");
    }

    #[test]
    fn headless_hd_outline_opacity_and_backdrop() {
        let instance=wgpu::Instance::new(wgpu::InstanceDescriptor {backends:wgpu::Backends::DX12|wgpu::Backends::VULKAN,
            dx12_shader_compiler:wgpu::Dx12Compiler::Fxc,..Default::default()});
        let Some(adapter)=pollster::block_on(instance.request_adapter(&wgpu::RequestAdapterOptions::default())) else {
            eprintln!("HD effects test skipped: no adapter");return;
        };
        let (device,queue)=pollster::block_on(adapter.request_device(&wgpu::DeviceDescriptor {label:Some("HD effects test"),
            required_features:wgpu::Features::empty(),required_limits:wgpu::Limits::downlevel_defaults()},None)).unwrap();
        let format=wgpu::TextureFormat::Rgba8Unorm;
        let mut r=ResidentWorld::new(&device,format).unwrap();
        let desc=LightDesc {width:4,height:2,mode:1,mask:65535,step:0};
        let source=words(&[0,0,0,0,0,0,0,0]);
        let reference=words(&[0xf800,0xffff,0xf800,0xf800,0,0,0,0]);
        let final_texture=texture(&device,"HD effects final",[4,2],native_frame::FORMAT,wgpu::TextureUsages::COPY_DST|wgpu::TextureUsages::TEXTURE_BINDING);
        native_frame::upload(&queue,&final_texture,&reference,4,2,8).unwrap();
        let draws=[SpriteDraw {width:4,height:1,format:HD_RAW,..Default::default()}];
        // final legacy 565, before-draw 565, coverage/status, opacity
        let mut records=Vec::new();
        for (result,background,coverage,opacity) in [(0xf800u32,31u32,1u32,140u32),(65535,31,2,255),
            (0xf800,31,1,255),(0xf800,31,1,255)] {
            records.extend_from_slice(&(result|(background<<16)).to_le_bytes());
            records.extend_from_slice(&(coverage|(opacity<<16)).to_le_bytes());
        }
        let sprites=SpriteInput {owners:&[1,1,1,1,0,0,0,0],draws:&draws,pixels:&records,owned:4};
        r.stage_with_sprites(&device,&queue,desc,&source,&[0,0],&reference,&final_texture,Some(&sprites)).unwrap();
        let hd=[255,0,0,255,255,0,0,255,0,255,0,255,255,0,0,128];
        r.stage_hd(&queue,0,&hd,4,1,1,0,0,0).unwrap();
        let out=render_output(&device,&queue,&r,[4,2],format);
        assert!((i16::from(out[0])-140).abs()<=1 && (i16::from(out[2])-115).abs()<=1);
        assert_eq!(&out[4..8],&rgb(0xffff)); // CPU selection contour
        assert_eq!(&out[8..12],&[0,255,0,255]); // opaque HD
        assert!((i16::from(out[12])-128).abs()<=1 && (i16::from(out[14])-127).abs()<=1);
        // Missing HD artwork leaves the full exact legacy render including contour.
        r.stage_with_sprites(&device,&queue,desc,&source,&[0,0],&reference,&final_texture,Some(&sprites)).unwrap();
        let out=render_output(&device,&queue,&r,[4,2],format);
        assert_eq!(&out[..4],&rgb(0xf800));assert_eq!(&out[4..8],&rgb(0xffff));
        eprintln!("GPU HD focus, actor reveal, PNG alpha and exact legacy fallback PASS ({:?})",adapter.get_info().backend);
    }

    #[test]
    fn headless_cropped_mirror_hd_preserves_screen_overlay_and_resets() {
        let instance=wgpu::Instance::new(wgpu::InstanceDescriptor {backends:wgpu::Backends::DX12|wgpu::Backends::VULKAN,
            dx12_shader_compiler:wgpu::Dx12Compiler::Fxc,..Default::default()});
        let Some(adapter)=pollster::block_on(instance.request_adapter(&wgpu::RequestAdapterOptions::default())) else {
            eprintln!("world zoom test skipped: no adapter");return;
        };
        let (device,queue)=pollster::block_on(adapter.request_device(&wgpu::DeviceDescriptor {label:Some("cropped HD test"),
            required_features:wgpu::Features::empty(),required_limits:wgpu::Limits::downlevel_defaults()},None)).unwrap();
        let format=wgpu::TextureFormat::Rgba8Unorm;
        let mut r=ResidentWorld::new(&device,format).unwrap();
        let desc=LightDesc {width:4,height:4,mode:1,mask:65535,step:0};
        let mut source=[0x001fu16;16];source[5]=0;
        let mut reference=source;reference[5]=0xffff;
        let mut final_pixels=[0u16;16];
        for y in 0..4 {for x in 0..4 {final_pixels[y*4+x]=reference[(1+y/2)*4+1+x/2];}}
        final_pixels[0]=0xf800; // UI on the post-stretch CPU image
        let final_texture=texture(&device,"zoom final",[4,4],native_frame::FORMAT,wgpu::TextureUsages::COPY_DST|wgpu::TextureUsages::TEXTURE_BINDING);
        native_frame::upload(&queue,&final_texture,&words(&final_pixels),4,4,8).unwrap();
        let mut owners=[0u16;16];owners[5]=1;
        let draws=[SpriteDraw {x:1,y:1,width:1,height:1,format:RAW,..Default::default()}];
        let sprites=SpriteInput {owners:&owners,draws:&draws,pixels:&[255,255,0,0],owned:1};
        let hd:Vec<u8>=(0..16).flat_map(|i|[i*13,255-i*13,7,255]).collect();
        r.stage_with_sprites(&device,&queue,desc,&words(&source),&[0,0],&words(&reference),&final_texture,Some(&sprites)).unwrap();
        assert!(r.set_crop(&queue,[3,3,2,2]).is_err());
        r.set_crop(&queue,[1,1,2,2]).unwrap();
        r.stage_hd(&queue,0,&hd,8,2,2,1,0,1).unwrap();
        let out=render_output(&device,&queue,&r,[8,8],format);
        assert_eq!(&out[0..4],&rgb(0xf800)); // unscaled overlay
        assert_eq!(&out[8..12],&hd[16..20]); // mirrored original texel 4, clipped cropX=1
        assert_eq!(&out[16..20],&rgb(0x001f)); // world outside draw
        r.stage_hd(&queue,0,&hd,8,2,2,1,0,0).unwrap();
        let out=render_output(&device,&queue,&r,[8,8],format);
        assert_eq!(&out[8..12],&hd[12..16]); // direct original texel 3
        native_frame::upload(&queue,&final_texture,&words(&reference),4,4,8).unwrap();
        r.stage_with_sprites(&device,&queue,desc,&words(&source),&[0,0],&words(&reference),&final_texture,Some(&sprites)).unwrap();
        r.stage_hd(&queue,0,&hd,8,2,2,1,0,1).unwrap();
        let out=render_output(&device,&queue,&r,[8,8],format);
        assert_eq!(&out[0..4],&rgb(0x001f)); // fresh stage reset: full crop
        assert_eq!(&out[(2*8+2)*4..(2*8+3)*4],&hd[20..24]);
        eprintln!("GPU cropped world HD, clipped mirror, screen overlay and crop reset PASS");
    }

    #[test]
    fn headless_resident_light_composition_and_overlay_parity() {
        let instance=wgpu::Instance::new(wgpu::InstanceDescriptor {backends:wgpu::Backends::DX12|wgpu::Backends::VULKAN,
            dx12_shader_compiler:wgpu::Dx12Compiler::Fxc,..Default::default()});
        let Some(adapter)=pollster::block_on(instance.request_adapter(&wgpu::RequestAdapterOptions::default())) else {
            eprintln!("resident world GPU test skipped: no adapter");return;
        };
        let (device,queue)=pollster::block_on(adapter.request_device(&wgpu::DeviceDescriptor {label:Some("resident world parity test"),
            required_features:wgpu::Features::empty(),required_limits:wgpu::Limits::downlevel_defaults()},None)).unwrap();
        let source=[0xffff,0xf800,0x07e0,0x001f,0x1234,0xabcd,0x7bef,0,0x5555,0xaaaa,0x001f,0xf800,0x07e0,0xffff,0x1010,0x7fff];
        let map=[0x7fff,0x107f,0x03e0,0x4c0f];
        let desc=LightDesc {width:4,height:4,mode:0,mask:0,step:0};
        for format in [wgpu::TextureFormat::Rgba8Unorm,wgpu::TextureFormat::Rgba8UnormSrgb] {
            let mut r=ResidentWorld::new(&device,format).unwrap();
            let reference:Vec<u16>=source.iter().enumerate().map(|(i,p)|cpu_light(*p,map[(i/4/2)*2+(i%4)/2])).collect();
            let mut final_pixels=reference.clone();final_pixels[2]=0xffff;final_pixels[5]=0;final_pixels[14]=0xf800;
            let out=render(&device,&queue,&mut r,desc,&words(&source),&words(&map),&words(&reference),&words(&final_pixels),format);
            let expected:Vec<u8>=final_pixels.iter().flat_map(|v|rgb(*v)).collect();
            assert_eq!(out,expected);
            // Negative control: CPU says unchanged but its reference is
            // deliberately wrong. Must display the actual GPU-lit pixel.
            let mut false_reference=reference.clone();false_reference[0]=0;
            let out=render(&device,&queue,&mut r,desc,&words(&source),&words(&map),&words(&false_reference),&words(&false_reference),format);
            assert_eq!(&out[..4],&rgb(reference[0]));
            assert_ne!(&out[..4],&rgb(false_reference[0]));
            for step in 0..=5 {
                let mask=((0xf800>>step)&0xf800)|((0x07e0>>step)&0x07e0)|((31>>step)&31);
                let d=LightDesc {mode:1,mask,step,..desc};
                let reference:Vec<u16>=source.iter().map(|p|(*p>>step)&mask as u16).collect();
                let mut final_pixels=reference.clone();final_pixels[3]=0x1234;
                let out=render(&device,&queue,&mut r,d,&words(&source),&[0,0],&words(&reference),&words(&final_pixels),format);
                assert_eq!(out,final_pixels.iter().flat_map(|v|rgb(*v)).collect::<Vec<_>>());
            }
        }
        eprintln!("GPU resident light: RGB555 map, simplified shift, post-light overlay, exact colors and negative control passed ({:?})",adapter.get_info().backend);
    }

    #[test]
    fn resident_nck_ownership_contract() {
        let d=[SpriteDraw {offset_words:0,x:0,y:0,width:2,height:1,..Default::default()}];
        let valid=SpriteInput {owners:&[1,0,0,0],draws:&d,pixels:&[0;8],owned:1};
        assert!(valid.stats([2,2]).is_some());
        assert!(SpriteInput {owners:&[16385,16384,65535,0],..valid}.stats([2,2]).is_some());
        assert!(!SpriteInput {owners:&[32769,16384,0,0],..valid}.stats([2,2]).is_some());
        assert!(!SpriteInput {owners:&[32768,16384,0,0],..valid}.stats([2,2]).is_some());
        let chain_draws=[d[0],SpriteDraw {offset_words:2,..d[0]}];
        let chain=SpriteInput {owners:&[32770,16384,0,0],draws:&chain_draws,pixels:&[0;16],owned:1};
        assert!(chain.stats([2,2]).is_some());
        assert!(!SpriteInput {owners:&[49154,16384,0,0],..chain}.stats([2,2]).is_some());
        assert!(!SpriteInput {owners:&[16386,16384,0,0],..valid}.stats([2,2]).is_some());
        assert!(!SpriteInput {owners:&[2,0,0,0],..valid}.stats([2,2]).is_some());
        assert!(!SpriteInput {owned:2,..valid}.stats([2,2]).is_some());
        assert!(!SpriteInput {pixels:&[0;4],..valid}.stats([2,2]).is_some());
        let d=[SpriteDraw {width:2,height:1,format:RAW,keyed:1,low:30,high:32,..Default::default()}];
        let raw=SpriteInput {owners:&[1,65535,0,0],draws:&d,pixels:&[0;4],owned:1};
        assert_eq!(raw.stats([2,2]).unwrap(),SpriteStats {raw_draws:1,raw_pixels:1,..Default::default()});
        assert!(!SpriteInput {owned:2,..raw}.stats([2,2]).is_some()); // conflict not a hole
        let reversed=[SpriteDraw {low:33,..d[0]}];
        assert!(!SpriteInput {draws:&reversed,..raw}.stats([2,2]).is_some());
        let odd=[SpriteDraw {width:3,..d[0]}];
        assert!(!SpriteInput {draws:&odd,owners:&[1,0,0,0,0,0],..raw}.stats([3,2]).is_some()); // missing odd padding word
        let mut sparse=[0u16;30];
        sparse[8..16].fill(16384);
        sparse[17]=1;sparse[29]=65535;
        assert_eq!(SpriteInput {owners:&sparse,..raw}.stats([5,6]).unwrap().raw_pixels,1);
        sparse[28]=32769;
        assert!(SpriteInput {owners:&sparse,..raw}.stats([5,6]).is_none());
        sparse[28]=0;sparse[1]=2;
        assert!(SpriteInput {owners:&sparse,..raw}.stats([5,6]).is_none());
    }

    #[test]
    fn headless_resident_nck_from_masks_with_cpu_holes() {
        let instance=wgpu::Instance::new(wgpu::InstanceDescriptor {backends:wgpu::Backends::DX12|wgpu::Backends::VULKAN,
            dx12_shader_compiler:wgpu::Dx12Compiler::Fxc,..Default::default()});
        let Some(adapter)=pollster::block_on(instance.request_adapter(&wgpu::RequestAdapterOptions::default())) else {
            eprintln!("resident NCK GPU test skipped: no adapter");return;
        };
        let (device,queue)=pollster::block_on(adapter.request_device(&wgpu::DeviceDescriptor {label:Some("resident NCK test"),
            required_features:wgpu::Features::empty(),required_limits:wgpu::Limits::downlevel_defaults()},None)).unwrap();
        let desc=LightDesc {width:4,height:2,mode:0,mask:0,step:0};
        let draws=[SpriteDraw {offset_words:0,x:0,y:0,width:4,height:1,..Default::default()},
                   SpriteDraw {offset_words:4,x:0,y:0,width:2,height:1,..Default::default()}];
        let pixels=[255,0,0,255,0,0,0,255,0,0,0,0,0,255,0,255,
                    0,0,255,255,255,255,255,0];
        let owners=[2,1,0,0,0,0,0,0];
        let masked=[0,0,0xf800,0xffff,0x1234,0xabcd,0x7bef,0];
        let unmasked=[0x001f,0,0xf800,0xffff,0x1234,0xabcd,0x7bef,0];
        let map=[0x7fff,0x4c0f];
        let expected:Vec<u16>=unmasked.iter().enumerate().map(|(i,p)|cpu_light(*p,map[(i%4)/2])).collect();
        let mut final_pixels=expected.clone();final_pixels[4]=0xffff;
        let sprites=SpriteInput {owners:&owners,draws:&draws,pixels:&pixels,owned:2};
        for format in [wgpu::TextureFormat::Rgba8Unorm,wgpu::TextureFormat::Rgba8UnormSrgb] {
            let mut r=ResidentWorld::new(&device,format).unwrap();
            let out=render_sprites(&device,&queue,&mut r,desc,&words(&masked),&words(&map),&words(&expected),
                &words(&final_pixels),format,Some(&sprites));
            assert_eq!(out,final_pixels.iter().flat_map(|v|rgb(*v)).collect::<Vec<_>>());
            // With the CPU hole still present, disable sprite reconstruction:
            // first pixel must turn black, proving its color came from the GPU mask.
            let no_sprites=render(&device,&queue,&mut r,desc,&words(&masked),&words(&map),&words(&expected),&words(&final_pixels),format);
            assert_eq!(&no_sprites[..4],&rgb(0));assert_ne!(&no_sprites[..4],&out[..4]);
            for step in [0,1,5] {
                let mask=((0xf800>>step)&0xf800)|((0x07e0>>step)&0x07e0)|((31>>step)&31);
                let d=LightDesc {mode:1,mask,step,..desc};
                let reference:Vec<u16>=unmasked.iter().map(|v|(*v>>step)&mask as u16).collect();
                let out=render_sprites(&device,&queue,&mut r,d,&words(&masked),&[0,0],&words(&reference),
                    &words(&reference),format,Some(&sprites));
                assert_eq!(out,reference.iter().flat_map(|v|rgb(*v)).collect::<Vec<_>>());
            }
        }
        eprintln!("GPU resident NCK: original masks, CPU holes, ordered ownership, post-light overlay and negative control passed ({:?})",adapter.get_info().backend);
    }
    #[test]
    fn headless_resident_mixed_raw_nck_native_packed() {
        let instance=wgpu::Instance::new(wgpu::InstanceDescriptor {backends:wgpu::Backends::DX12|wgpu::Backends::VULKAN,
            dx12_shader_compiler:wgpu::Dx12Compiler::Fxc,..Default::default()});
        let Some(adapter)=pollster::block_on(instance.request_adapter(&wgpu::RequestAdapterOptions::default())) else {
            eprintln!("resident mixed GPU test skipped: no adapter");return;
        };
        let (device,queue)=pollster::block_on(adapter.request_device(&wgpu::DeviceDescriptor {label:Some("resident mixed test"),
            required_features:wgpu::Features::empty(),required_limits:wgpu::Limits::downlevel_defaults()},None)).unwrap();
        let desc=LightDesc {width:6,height:2,mode:0,mask:0,step:0};
        // Actual interleaved layout with padded odd-sized RAW sources.
        let draws=[SpriteDraw {offset_words:0,x:0,y:0,width:5,height:1,format:RAW,keyed:1,low:0x07e0,high:0x07e1},
            SpriteDraw {offset_words:3,x:1,y:0,width:3,height:1,..Default::default()},
            SpriteDraw {offset_words:6,x:2,y:0,width:3,height:1,format:RAW,keyed:1,low:31,high:32},
            SpriteDraw {offset_words:8,x:3,y:1,width:3,height:1,format:RAW,keyed:1,low:0xf0,high:0xf1}];
        let mut pixels=words(&[0xf800,0x07e0,31,0,0x1234,0]); // 12 B including padding
        pixels.extend_from_slice(&[255,255,255,255,0,0,0,255,0,0,0,0]); // NCK (12 B)
        pixels.extend_from_slice(&words(&[31,0x7bef,0xffff,0])); // RAW (8 B)
        pixels.extend_from_slice(&words(&[0xf0,0xf1,0xf81f,0])); // RAW (8 B, last pixel uses odd word)
        let owners=[1,2,2,3,65535,0, 0,0,0,0,0,4];
        let masked=[0,0,0,0,0x4321,0x1234, 0x7bef,0x1111,0x2222,0x3333,0x4444,0];
        let unmasked=[0xf800,0xffff,0,0x7bef,0x4321,0x1234, 0x7bef,0x1111,0x2222,0x3333,0x4444,0xf81f];
        let map=[0x7fff,0x4c0f,0x7fff];
        let expected:Vec<u16>=unmasked.iter().enumerate().map(|(i,p)|cpu_light(*p,map[(i%6)/2])).collect();
        let mut final_pixels=expected.clone();final_pixels[6]=0xffff;
        let sprites=SpriteInput {owners:&owners,draws:&draws,pixels:&pixels,owned:5};
        assert_eq!(sprites.stats([6,2]).unwrap(),SpriteStats {nck_draws:1,raw_draws:3,nck_pixels:2,raw_pixels:3});
        for format in [wgpu::TextureFormat::Rgba8Unorm,wgpu::TextureFormat::Rgba8UnormSrgb] {
            let mut r=ResidentWorld::new(&device,format).unwrap();
            let out=render_sprites(&device,&queue,&mut r,desc,&words(&masked),&words(&map),&words(&expected),
                &words(&final_pixels),format,Some(&sprites));
            assert_eq!(out,final_pixels.iter().flat_map(|v|rgb(*v)).collect::<Vec<_>>());
            let no_sprites=render(&device,&queue,&mut r,desc,&words(&masked),&words(&map),&words(&expected),&words(&final_pixels),format);
            for i in [0,1,3,11] {assert_eq!(&no_sprites[i*4..i*4+4],&rgb(0));assert_ne!(&out[i*4..i*4+4],&no_sprites[i*4..i*4+4]);}
            // Independently exercise inclusive GPU color-key guard: identify
            // both range endpoints despite retaining their nonzero CPU base.
            // Neither should resolve to the original transparent RAW color.
            let mut key_owners=owners;key_owners[9]=4;key_owners[10]=4;
            let key_guard=SpriteInput {owners:&key_owners,owned:7,..sprites};
            let out=render_sprites(&device,&queue,&mut r,desc,&words(&masked),&words(&map),&words(&expected),
                &words(&final_pixels),format,Some(&key_guard));
            assert_eq!(out,final_pixels.iter().flat_map(|v|rgb(*v)).collect::<Vec<_>>());
            for step in [0,1,5] {
                let mask=((0xf800>>step)&0xf800)|((0x07e0>>step)&0x07e0)|((31>>step)&31);
                let d=LightDesc {mode:1,mask,step,..desc};
                let reference:Vec<u16>=unmasked.iter().map(|v|(*v>>step)&mask as u16).collect();
                let out=render_sprites(&device,&queue,&mut r,d,&words(&masked),&[0,0],&words(&reference),
                    &words(&reference),format,Some(&sprites));
                assert_eq!(out,reference.iter().flat_map(|v|rgb(*v)).collect::<Vec<_>>());
            }
        }
        eprintln!("GPU resident RAW/NCK mixed: packed odd widths, inclusive color keys, CPU holes, conflicts, order and negative control passed ({:?})",adapter.get_info().backend);
    }


    #[test]
    fn headless_resident_true_alpha_shadow() {
        let instance=wgpu::Instance::new(wgpu::InstanceDescriptor {backends:wgpu::Backends::DX12|wgpu::Backends::VULKAN,
            dx12_shader_compiler:wgpu::Dx12Compiler::Fxc,..Default::default()});
        let Some(adapter)=pollster::block_on(instance.request_adapter(&wgpu::RequestAdapterOptions::default())) else {
            eprintln!("resident alpha shadow GPU test skipped: no adapter");return;
        };
        let (device,queue)=pollster::block_on(adapter.request_device(&wgpu::DeviceDescriptor {label:Some("resident alpha shadow test"),
            required_features:wgpu::Features::empty(),required_limits:wgpu::Limits::downlevel_defaults()},None)).unwrap();
        let desc=LightDesc {width:4,height:2,mode:0,mask:0,step:0};
        let draw=[SpriteDraw{width:4,height:2,..Default::default()}];
        // Red under two different checker phases, opaque black, and a
        // shadow that will be superseded by a post-light overlay.
        // Second row is not GPU-owned and must remain the CPU background.
        let pixels=[0,0xf8,0,129, 0,0xf8,0,128, 0,0,0,255, 0xe0,7,0,129,
                    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0];
        let owners=[1,1,1,1,0,0,0,0];
        let source=[0,0,0,0,0xffff,0x4321,0x7bef,0x07e0];
        let sprites=SpriteInput {owners:&owners,draws:&draw,pixels:&pixels,owned:4};
        let light=[0x7fff,0x7fff];
        let original=[0,0xf800,0,0,0xffff,0x4321,0x7bef,0x07e0];
        for mode in [0,1] {
            let d=LightDesc {mode,mask:if mode==0 {0}else{0x7bef},step:mode,..desc};
            let shade=|v:u16|if mode==0 {cpu_light(v,light[0])}else{(v>>1)&0x7bef};
            let reference:Vec<u16>=original.iter().map(|&v|shade(v)).collect();
            let mut final_pixels=reference.clone();final_pixels[3]=0x07e0;
            for format in [wgpu::TextureFormat::Rgba8Unorm,wgpu::TextureFormat::Rgba8UnormSrgb] {
                let mut r=ResidentWorld::new(&device,format).unwrap();
                let out=render_sprites(&device,&queue,&mut r,d,&words(&source),&words(&light[..if mode==0 {2}else{1}]),
                    &words(&reference),&words(&final_pixels),format,Some(&sprites));
                let red=rgb(shade(0xf800))[0];
                assert!((i16::from(out[0])*2-i16::from(red)).abs()<=2);
                assert_eq!(&out[0..4],&out[4..8],"checker gap and painted pixel must have identical translucency");
                assert_eq!(&out[8..12],&rgb(0));assert_eq!(&out[12..16],&rgb(0x07e0));
                for i in 4..8 {assert_eq!(&out[i*4..i*4+4],&rgb(reference[i]));}
                // Negative control: without the ownership data, the original
                // CPU checker (not the modern color) remains the reference.
                let old=render(&device,&queue,&mut r,d,&words(&original),&words(&light[..if mode==0 {2}else{1}]),
                    &words(&reference),&words(&final_pixels),format);
                assert_eq!(&old[..4],&rgb(0));assert_eq!(&old[4..8],&rgb(shade(0xf800)));
            }
        }
        eprintln!("GPU resident alpha shadows: both phases, lighting, opaque black, UI and CPU fallback PASS");
    }

    #[test]
    fn headless_resident_actor_identity_only_on_opaque_owned_pixels() {
        let instance=wgpu::Instance::new(wgpu::InstanceDescriptor {backends:wgpu::Backends::DX12|wgpu::Backends::VULKAN,
            dx12_shader_compiler:wgpu::Dx12Compiler::Fxc,..Default::default()});
        let Some(adapter)=pollster::block_on(instance.request_adapter(&wgpu::RequestAdapterOptions::default())) else {
            eprintln!("resident actor identity GPU test skipped: no adapter");return;
        };
        let (device,queue)=pollster::block_on(adapter.request_device(&wgpu::DeviceDescriptor {label:Some("actor identity test"),
            required_features:wgpu::Features::empty(),required_limits:wgpu::Limits::downlevel_defaults()},None)).unwrap();
        let dims=[4,2];
        let desc=LightDesc {width:4,height:2,mode:0,mask:0,step:0};
        let draw=[SpriteDraw{width:3,height:1,..Default::default()},
            SpriteDraw{offset_words:3,x:0,y:1,width:3,height:1,format:RAW,keyed:1,low:0,high:0}];
        let mut pixels=vec![255,0,0,255,0xe0,7,0,129,0,0,0,0];
        pixels.extend_from_slice(&words(&[0x001f,0,0xf800,0]));
        let owners=[1,1,0,65535,2,0,2,0];
        let source=[0,0,0xffff,0x4321,0,0x07e0,0,0x07e0];
        let reference=[0;8];let map=[0x7fff,0x7fff];
        let sprites=SpriteInput {owners:&owners,draws:&draw,pixels:&pixels,owned:4};
        let final_texture=texture(&device,"tag test final",dims,native_frame::FORMAT,wgpu::TextureUsages::COPY_DST|wgpu::TextureUsages::TEXTURE_BINDING);
        native_frame::upload(&queue,&final_texture,&words(&reference),4,2,8).unwrap();
        let mut r=ResidentWorld::new(&device,wgpu::TextureFormat::Rgba8Unorm).unwrap();
        r.stage_with_sprites(&device,&queue,desc,&words(&source),&words(&map),&words(&reference),&final_texture,Some(&sprites)).unwrap();
        let mut slots=[0;MAX_SPRITES];slots[0]=42;slots[1]=7;
        r.set_actor_slots(&queue,&slots);
        let buffer=device.create_buffer(&wgpu::BufferDescriptor {label:Some("TEST ONLY actor identity readback"),size:512,
            usage:wgpu::BufferUsages::COPY_DST|wgpu::BufferUsages::MAP_READ,mapped_at_creation:false});
        let mut enc=device.create_command_encoder(&Default::default());
        assert!(r.encode_light(&queue,&mut enc));
        let (lit,_,_)=r.motion_input().unwrap();
        enc.copy_texture_to_buffer(wgpu::ImageCopyTexture {texture:lit,mip_level:0,origin:wgpu::Origin3d::ZERO,aspect:wgpu::TextureAspect::All},
            wgpu::ImageCopyBuffer{buffer:&buffer,layout:wgpu::ImageDataLayout{offset:0,bytes_per_row:Some(256),rows_per_image:Some(2)}},
            wgpu::Extent3d{width:4,height:2,depth_or_array_layers:1});
        queue.submit(Some(enc.finish()));
        let slice=buffer.slice(..);let (tx,rx)=std::sync::mpsc::channel();
        slice.map_async(wgpu::MapMode::Read,move |v|{let _=tx.send(v);});device.poll(wgpu::Maintain::Wait);
        rx.recv().unwrap().unwrap();let data=slice.get_mapped_range();
        let tag=|x:usize,y:usize|data[y*256+x*4+3];
        assert_eq!([tag(0,0),tag(1,0),tag(2,0),tag(3,0)],[42,255,255,255]);
        assert_eq!([tag(0,1),tag(1,1),tag(2,1),tag(3,1)],[7,255,7,255]);
        drop(data);buffer.unmap();
        eprintln!("GPU resident: exact RAW/NCK actor identity, shadow exclusion, CPU conflicts and holes PASS");
    }
}
