// Motion-compensated presentation between exact legacy world ticks.
// No gameplay update, readback, or full-image CPU upload here.
use std::time::Instant;

pub const MAX_ACTORS:usize=128;
const CELL:u32=16;
#[repr(C)]
#[derive(Clone,Copy,Debug,Default)]
pub struct ActorSample {
    pub id:u32,pub kind:u32,pub x:i32,pub y:i32,
    pub left:i32,pub top:i32,pub right:i32,pub bottom:i32,pub ambiguous:u32,
}
pub struct Snapshot {
    pub sequence:u32,pub world:u32,pub camera:[i32;2],pub time_ms:u64,
    pub dims:[u32;2],pub actors:Vec<ActorSample>,
}
impl Snapshot {
    pub fn valid(&self)->bool {
        self.dims.iter().all(|&d|d>0 && d<=2048) && self.actors.len()<=MAX_ACTORS &&
        self.actors.iter().all(|a|a.id!=0 && a.ambiguous<=1 && a.left>=0 && a.top>=0 &&
            a.right>a.left && a.bottom>a.top && a.right<=self.dims[0] as i32 &&
            a.bottom<=self.dims[1] as i32)
    }
}
struct Plan {
    camera:[i32;2],grid_dims:[u32;2],grid:Vec<u8>,interval_ms:u64,actors:usize,
}
fn delta(a:i32,b:i32,limit:i32)->Option<i32> {
    let v=a.checked_sub(b)?;
    (v>=-limit && v<=limit).then_some(v)
}
fn plan(prev:&Snapshot,curr:&Snapshot)->Option<Plan> {
    if !prev.valid() || !curr.valid() || prev.dims!=curr.dims || prev.world!=curr.world ||
        curr.sequence!=prev.sequence.wrapping_add(1) {return None;}
    let interval_ms=curr.time_ms.checked_sub(prev.time_ms)?;
    if !(8..=100).contains(&interval_ms) {return None;}
    let camera=[delta(prev.camera[0],curr.camera[0],8)?,delta(prev.camera[1],curr.camera[1],4)?];
    let grid_dims=[curr.dims[0].div_ceil(CELL),curr.dims[1].div_ceil(CELL)];
    let mut grid=vec![0; (grid_dims[0]*grid_dims[1]*4) as usize];
    let mut actors=0;
    for a in &curr.actors {
        let Some(b)=prev.actors.iter().find(|b|b.id==a.id && b.kind==a.kind) else {continue;};
        if a.ambiguous!=0 || b.ambiguous!=0 {continue;}
        let (Some(dx),Some(dy))=(delta(a.x,b.x,16),delta(a.y,b.y,16)) else {continue;};
        // Include anchors with zero velocity (player locked to camera).
        // Even camera-matched actors mark their areas so overlaps with a
        // different vector are conservatively rejected.
        if [dx,dy]!=camera {actors+=1;}
        let left=(a.left.min(b.left)-2).max(0) as u32/CELL;
        let top=(a.top.min(b.top)-2).max(0) as u32/CELL;
        let right=((a.right.max(b.right)+2) as u32).min(curr.dims[0]).div_ceil(CELL);
        let bottom=((a.bottom.max(b.bottom)+2) as u32).min(curr.dims[1]).div_ceil(CELL);
        let value=[(dx+128) as u8,(dy+128) as u8,1,0];
        for y in top..bottom {for x in left..right {
            let at=((y*grid_dims[0]+x)*4) as usize;
            let block=&mut grid[at..at+4];
            if block[2]==0 {block.copy_from_slice(&value);}
            else if block!=&value[..] {block[2]=2;}
        }}
    }
    let actor_motion=grid.chunks_exact(4).any(|p|p[2]==1 && [p[0] as i32-128,p[1] as i32-128]!=camera);
    if camera==[0,0] && !actor_motion {return None;}
    Some(Plan {camera,grid_dims,grid,interval_ms,actors})
}
fn extent(d:[u32;2])->wgpu::Extent3d {wgpu::Extent3d {width:d[0],height:d[1],depth_or_array_layers:1}}
fn tex(device:&wgpu::Device,d:[u32;2],format:wgpu::TextureFormat)->wgpu::Texture {
    device.create_texture(&wgpu::TextureDescriptor {label:Some("T5C motion history/grid"),size:extent(d),mip_level_count:1,
        sample_count:1,dimension:wgpu::TextureDimension::D2,format,
        usage:wgpu::TextureUsages::TEXTURE_BINDING|wgpu::TextureUsages::COPY_DST,view_formats:&[]})
}
fn image(t:&wgpu::Texture)->wgpu::ImageCopyTexture<'_> {
    wgpu::ImageCopyTexture {texture:t,mip_level:0,origin:wgpu::Origin3d::ZERO,aspect:wgpu::TextureAspect::All}
}
pub struct MotionRenderer {
    layout:wgpu::BindGroupLayout,pipeline:wgpu::RenderPipeline,params:wgpu::Buffer,
    history:Option<(wgpu::Texture,wgpu::Texture,[u32;2])>,last:Option<(Snapshot,u64)>,
    bind:Option<wgpu::BindGroup>,active:Option<Plan>,start:Instant,
    presents:u64,refreshes:u64,
}
impl MotionRenderer {
    pub fn new(device:&wgpu::Device,output:wgpu::TextureFormat)->Result<Self,String> {
        device.push_error_scope(wgpu::ErrorFilter::Validation);
        let mut entries:Vec<_>=(0..5).map(|binding|wgpu::BindGroupLayoutEntry {
            binding,visibility:wgpu::ShaderStages::FRAGMENT,
            ty:wgpu::BindingType::Texture {sample_type:if binding<2 {wgpu::TextureSampleType::Float {filterable:false}}
                else {wgpu::TextureSampleType::Uint},view_dimension:wgpu::TextureViewDimension::D2,multisampled:false},count:None
        }).collect();
        entries.push(wgpu::BindGroupLayoutEntry {binding:5,visibility:wgpu::ShaderStages::FRAGMENT,
            ty:wgpu::BindingType::Buffer {ty:wgpu::BufferBindingType::Uniform,has_dynamic_offset:false,
                min_binding_size:wgpu::BufferSize::new(16)},count:None});
        let layout=device.create_bind_group_layout(&wgpu::BindGroupLayoutDescriptor {label:Some("motion inputs"),entries:&entries});
        let pipeline=super::world_resident::pipeline(device,"T5C motion composition",&layout,include_str!("world_motion.wgsl"),output,
            if output.is_srgb() {"fs_srgb"} else {"fs_linear"});
        let params=device.create_buffer(&wgpu::BufferDescriptor {label:Some("T5C motion parameters"),size:16,
            usage:wgpu::BufferUsages::UNIFORM|wgpu::BufferUsages::COPY_DST,mapped_at_creation:false});
        if let Some(e)=pollster::block_on(device.pop_error_scope()) {return Err(format!("motion pipeline validation: {e}"));}
        Ok(Self {layout,pipeline,params,history:None,last:None,bind:None,active:None,start:Instant::now(),presents:0,refreshes:0})
    }
    pub fn invalidate(&mut self) {self.last=None;self.bind=None;self.active=None;}
    pub fn prepare(&mut self,device:&wgpu::Device,queue:&wgpu::Queue,encoder:&mut wgpu::CommandEncoder,
        snapshot:Snapshot,lit:&wgpu::Texture,reference:&wgpu::Texture,final_frame:&wgpu::Texture,epoch:u64)->bool {
        self.bind=None; self.active=None;
        let next=self.last.as_ref().and_then(|(previous,old_epoch)|if *old_epoch==epoch {plan(previous,&snapshot)} else {None});
        let dims=snapshot.dims;
        self.last=Some((snapshot,epoch));
        let Some(p)=next else {return false;};
        if self.history.as_ref().map(|t|t.2)!=Some(dims) {
            self.history=Some((tex(device,dims,wgpu::TextureFormat::Rgba8Unorm),
                tex(device,p.grid_dims,wgpu::TextureFormat::Rgba8Uint),dims));
        }
        let (previous,grid,_)=self.history.as_ref().unwrap();
        // Must be encoded BEFORE the new lighting pass replaces lit.
        encoder.copy_texture_to_texture(image(lit),image(previous),extent(dims));
        queue.write_texture(image(grid),&p.grid,wgpu::ImageDataLayout {offset:0,bytes_per_row:Some(p.grid_dims[0]*4),
            rows_per_image:Some(p.grid_dims[1])},extent(p.grid_dims));
        let views=[lit,previous,reference,final_frame,grid].map(|t|t.create_view(&Default::default()));
        let mut entries:Vec<_>=views.iter().enumerate().map(|(i,v)|wgpu::BindGroupEntry {
            binding:i as u32,resource:wgpu::BindingResource::TextureView(v)}).collect();
        entries.push(wgpu::BindGroupEntry {binding:5,resource:self.params.as_entire_binding()});
        self.bind=Some(device.create_bind_group(&wgpu::BindGroupDescriptor {label:Some("motion composition"),layout:&self.layout,entries:&entries}));
        self.active=Some(p);
        self.phase(queue,0.5);
        true
    }
    pub fn phase(&self,queue:&wgpu::Queue,value:f32) {
        if let Some(p)=&self.active {
            let mut bytes=[0u8;16]; bytes[0..4].copy_from_slice(&value.to_le_bytes());
            bytes[4..8].copy_from_slice(&p.camera[0].to_le_bytes()); bytes[8..12].copy_from_slice(&p.camera[1].to_le_bytes());
            queue.write_buffer(&self.params,0,&bytes);
        }
    }
    pub fn refresh_phase(&self,queue:&wgpu::Queue)->bool {
        let Some(p)=&self.active else {return false;};
        let phase=0.5+self.start.elapsed().as_secs_f32()*1000.0/p.interval_ms as f32;
        if phase>=1.0 {return false;}
        self.phase(queue,phase);true
    }
    pub fn draw<'a>(&'a self,pass:&mut wgpu::RenderPass<'a>)->bool {
        let Some(bind)=&self.bind else {return false;};
        pass.set_pipeline(&self.pipeline);pass.set_bind_group(0,bind,&[]);pass.draw(0..3,0..1);true
    }
    pub fn presented(&mut self,refresh:bool)->Option<String> {
        if !refresh {self.start=Instant::now();}
        let p=self.active.as_ref()?;
        self.presents+=1;
        if refresh {self.refreshes+=1;}
        if self.presents==1 || self.presents%150==0 {
            Some(format!("world-motion: presented={} interpolated_refreshes={} camera=({}, {}) actor_vectors={} interval_ms={} GPU history copy; screen-anchored shadow phase guard; no simulation step/readback",
                self.presents,self.refreshes,p.camera[0],p.camera[1],p.actors,p.interval_ms))
        } else {None}
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    fn s(seq:u32,cam:[i32;2],actors:Vec<ActorSample>)->Snapshot {
        Snapshot {sequence:seq,world:1,camera:cam,time_ms:1000+seq as u64*32,dims:[64,64],actors}
    }
    fn a(id:u32,x:i32,y:i32)->ActorSample {
        ActorSample {id,kind:1,x,y,left:x-2,top:y-2,right:x+3,bottom:y+3,ambiguous:0}
    }
    #[test] fn motion_sign_and_fixed_player() {
        let prev=s(0,[100,100],vec![a(1,24,24),a(2,56,56)]);
        let next=s(1,[104,98],vec![a(1,24,24),a(2,54,54)]);
        let p=plan(&prev,&next).unwrap();
        assert_eq!(p.camera,[-4,2]);
        assert_eq!(&p.grid[20..24],&[128,128,1,0]);
        assert_eq!(&p.grid[60..64],&[126,126,1,0]);
        assert_eq!(p.actors,2);
    }
    #[test] fn motion_rejects_discontinuities() {
        let p=s(0,[0,0],vec![]);
        assert!(plan(&p,&s(2,[1,1],vec![])).is_none());
        assert!(plan(&p,&s(1,[100,0],vec![])).is_none());
        let mut n=s(1,[1,0],vec![]);n.world=2;
        assert!(plan(&p,&n).is_none());
        n.world=1;n.time_ms+=500;
        assert!(plan(&p,&n).is_none());
        assert!(plan(&p,&s(1,[0,0],vec![])).is_none());
        assert_eq!(std::mem::size_of::<ActorSample>(),36);
    }
    #[test] fn conflicting_actor_vectors_are_not_guessed() {
        let p=s(0,[0,0],vec![a(1,24,24),a(2,24,24)]);
        let n=s(1,[0,0],vec![a(1,26,24),a(2,22,24)]);
        assert!(plan(&p,&n).is_none());
        let mut n=s(1,[0,0],vec![a(1,26,24)]);
        n.actors[0].ambiguous=1;
        assert!(plan(&p,&n).is_none());
    }
    #[test] fn headless_motion_midpoint_and_fixed_overlay() {
        let instance=wgpu::Instance::new(wgpu::InstanceDescriptor {backends:wgpu::Backends::DX12|wgpu::Backends::VULKAN,
            dx12_shader_compiler:wgpu::Dx12Compiler::Fxc,..Default::default()});
        let Some(adapter)=pollster::block_on(instance.request_adapter(&wgpu::RequestAdapterOptions::default())) else {
            eprintln!("motion GPU test skipped: no adapter");return;
        };
        let (device,queue)=pollster::block_on(adapter.request_device(&wgpu::DeviceDescriptor {label:Some("motion test"),
            required_features:wgpu::Features::empty(),required_limits:wgpu::Limits::downlevel_defaults()},None)).unwrap();
        let dims=[64,16];
        let make_lit=||device.create_texture(&wgpu::TextureDescriptor {label:Some("test motion lit"),
            size:extent(dims),mip_level_count:1,sample_count:1,dimension:wgpu::TextureDimension::D2,
            format:wgpu::TextureFormat::Rgba8Unorm,usage:wgpu::TextureUsages::TEXTURE_BINDING|wgpu::TextureUsages::COPY_DST|
                wgpu::TextureUsages::COPY_SRC,view_formats:&[]});
        let lit=make_lit();let incoming=make_lit();
        let reference=tex(&device,dims,wgpu::TextureFormat::R16Uint);
        let final_frame=tex(&device,dims,wgpu::TextureFormat::R16Uint);
        let pixels=|red_x:u32,blue_x:u32,shadow_x:u32|->Vec<u8> {
            (0..dims[1]).flat_map(|y|(0..dims[0]).flat_map(|x| {
                if (red_x..red_x+4).contains(&x) {[255,0,0,255]}
                else if (blue_x..blue_x+4).contains(&x) {[0,0,255,255]}
                // Real legacy NCK pattern: world bounds move but the black
                // checker parity is anchored to the destination framebuffer.
                else if (shadow_x..shadow_x+12).contains(&x) {
                    if (x+y)%2==0 {[0,0,0,255]} else {[160,112,64,255]}
                }
                else {[0,0,0,255]}
            }).collect::<Vec<_>>()).collect()
        };
        let upload=|t:&wgpu::Texture,data:&[u8],bpp:u32|queue.write_texture(image(t),data,
            wgpu::ImageDataLayout {offset:0,bytes_per_row:Some(dims[0]*bpp),rows_per_image:Some(dims[1])},extent(dims));
        upload(&lit,&pixels(4,40,16),4);upload(&incoming,&pixels(6,36,18),4);
        upload(&reference,&vec![0;64*16*2],2);
        let mut final_bytes=vec![0;64*16*2];final_bytes[12..14].copy_from_slice(&0x07e0u16.to_le_bytes());
        upload(&final_frame,&final_bytes,2);
        let mut p=s(0,[0,0],vec![a(1,40,8)]);p.dims=dims;
        let mut n=s(1,[-2,0],vec![a(1,36,8)]);n.dims=dims;
        let output=wgpu::TextureFormat::Rgba8Unorm;
        let mut motion=MotionRenderer::new(&device,output).unwrap();
        let mut enc=device.create_command_encoder(&Default::default());
        assert!(!motion.prepare(&device,&queue,&mut enc,p,&lit,&reference,&final_frame,1));
        assert!(motion.prepare(&device,&queue,&mut enc,n,&lit,&reference,&final_frame,1));
        enc.copy_texture_to_texture(image(&incoming),image(&lit),extent(dims));
        let target=device.create_texture(&wgpu::TextureDescriptor {label:Some("test motion output"),size:extent(dims),
            mip_level_count:1,sample_count:1,dimension:wgpu::TextureDimension::D2,format:output,
            usage:wgpu::TextureUsages::RENDER_ATTACHMENT|wgpu::TextureUsages::COPY_SRC,view_formats:&[]});
        let view=target.create_view(&Default::default());
        let buffer=device.create_buffer(&wgpu::BufferDescriptor {label:Some("TEST ONLY motion readback"),
            size:64*16*4,usage:wgpu::BufferUsages::COPY_DST|wgpu::BufferUsages::MAP_READ,mapped_at_creation:false});
        {
            let at=[Some(wgpu::RenderPassColorAttachment {view:&view,resolve_target:None,
                ops:wgpu::Operations {load:wgpu::LoadOp::Clear(wgpu::Color::BLACK),store:wgpu::StoreOp::Store}})];
            let mut pass=enc.begin_render_pass(&wgpu::RenderPassDescriptor {label:Some("motion midpoint"),color_attachments:&at,
                depth_stencil_attachment:None,timestamp_writes:None,occlusion_query_set:None});
            assert!(motion.draw(&mut pass));
        }
        enc.copy_texture_to_buffer(image(&target),wgpu::ImageCopyBuffer {buffer:&buffer,
            layout:wgpu::ImageDataLayout {offset:0,bytes_per_row:Some(256),rows_per_image:Some(16)}},extent(dims));
        queue.submit(Some(enc.finish()));
        let slice=buffer.slice(..);let (tx,rx)=std::sync::mpsc::channel();
        slice.map_async(wgpu::MapMode::Read,move |v|{let _=tx.send(v);});device.poll(wgpu::Maintain::Wait);
        rx.recv().unwrap().unwrap();
        let data=slice.get_mapped_range();
        let pixel=|x:usize,y:usize|->[u8;4] {data[(y*64+x)*4..(y*64+x+1)*4].try_into().unwrap()};
        assert_eq!(pixel(5,8),[255,0,0,255]); // red is halfway between x=4 and x=6
        assert_eq!(pixel(4,8),[0,0,0,255]);
        // Before the guard, every one of these interior shadow samples
        // inverted at the midpoint (source pixel x+1) and flashed back at 1.
        for y in 2..14 {
            for x in 20..26 {
                let expected=if (x+y)%2==0 {[0,0,0,255]} else {[160,112,64,255]};
                assert_eq!(pixel(x,y),expected,"screen-anchored shadow parity at ({x},{y})");
            }
        }
        assert_eq!(pixel(40,8),[0,0,255,255]); // blue actor moved against camera
        assert_eq!(pixel(6,0),[0,255,0,255]); // fixed overlay
        drop(data);buffer.unmap();
        eprintln!("GPU motion: prior texture copy, odd camera midpoint, independent actor, fixed overlay and shadow parity passed ({:?})",adapter.get_info().backend);
    }

}
