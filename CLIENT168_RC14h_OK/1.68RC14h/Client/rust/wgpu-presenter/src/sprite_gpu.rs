use crate::sprite_layer::{self, Placement};

struct Texture {
    texture: wgpu::Texture,
    group: wgpu::BindGroup,
    size: [u32;2],
    packed: bool,
    uploaded: Vec<u8>,
}

const MAX_COMMANDS: usize = 8;

struct PackedPipeline {
    pipeline: wgpu::RenderPipeline,
    layout: wgpu::BindGroupLayout,
}

struct Slot {
    texture: Texture,
    uniform: wgpu::Buffer,
    placement: Placement,
    interface_sprite: bool,
    native_rgba: bool,
    key: Option<(u32,u32)>,
}

// Device-owned ordered tail layer. Every command uses its own texture and
// placement buffer: queue writes happen before the single render submission.
// Slots persist across frames and compare contents, never C++ pointer identity.
pub struct SpriteLayer {
    pipeline: wgpu::RenderPipeline,
    layout: wgpu::BindGroupLayout,
    format: wgpu::TextureFormat,
    packed: Option<PackedPipeline>,
    packed_status: String,
    slots: Vec<Slot>,
    scratch: Vec<u8>,
    pending: usize,
}

impl SpriteLayer {
    // The original RGBA path is always constructed. Native R16Uint sprite
    // support is optional and its validation scope cannot disable RGBA.
    pub fn new(device: &wgpu::Device, output: wgpu::TextureFormat, allow_packed: bool) -> Result<Self,String> {
        device.push_error_scope(wgpu::ErrorFilter::Validation);
        let layout=device.create_bind_group_layout(&wgpu::BindGroupLayoutDescriptor {
            label:Some("T5C sprite texture and placement"),
            entries:&[
                wgpu::BindGroupLayoutEntry {
                    binding:0, visibility:wgpu::ShaderStages::FRAGMENT,
                    ty:wgpu::BindingType::Texture {
                        sample_type:wgpu::TextureSampleType::Float { filterable:false },
                        view_dimension:wgpu::TextureViewDimension::D2, multisampled:false,
                    },count:None,
                },
                wgpu::BindGroupLayoutEntry {
                    binding:1, visibility:wgpu::ShaderStages::FRAGMENT,
                    ty:wgpu::BindingType::Buffer { ty:wgpu::BufferBindingType::Uniform,
                        has_dynamic_offset:false,min_binding_size:wgpu::BufferSize::new(32) },
                    count:None,
                }
            ],
        });
        let pipe_layout=device.create_pipeline_layout(&wgpu::PipelineLayoutDescriptor {
            label:Some("T5C sprite pipeline layout"),bind_group_layouts:&[&layout],push_constant_ranges:&[],
        });
        let shader=device.create_shader_module(wgpu::ShaderModuleDescriptor {
            label:Some("T5C sprite shader"),source:wgpu::ShaderSource::Wgsl(include_str!("sprite.wgsl").into()),
        });
        let pipeline=device.create_render_pipeline(&wgpu::RenderPipelineDescriptor {
            label:Some("T5C static sprite pass"),layout:Some(&pipe_layout),
            vertex:wgpu::VertexState { module:&shader,entry_point:"vs_main",buffers:&[] },
            fragment:Some(wgpu::FragmentState {
                module:&shader,entry_point:"fs_main",
                targets:&[Some(wgpu::ColorTargetState {format:output,
                    blend:Some(wgpu::BlendState::ALPHA_BLENDING),write_mask:wgpu::ColorWrites::ALL})],
            }),
            primitive:wgpu::PrimitiveState::default(),depth_stencil:None,
            multisample:wgpu::MultisampleState::default(),multiview:None,
        });
        if let Some(e)=pollster::block_on(device.pop_error_scope()) { return Err(format!("sprite pipeline validation: {e}")); }
        let format=if output.is_srgb() { wgpu::TextureFormat::Rgba8UnormSrgb } else { wgpu::TextureFormat::Rgba8Unorm };
        let (packed,packed_status)=if allow_packed {
            match Self::packed_pipeline(device,output) {
                Ok(p)=>(Some(p),"native RGB565 sprite pipeline ready (R16Uint; shader color key)".to_owned()),
                Err(e)=>(None,format!("native RGB565 sprite pipeline unavailable: {e}; using CPU RGBA conversion")),
            }
        } else { (None,"native RGB565 sprite pipeline disabled or unsupported; using CPU RGBA conversion".to_owned()) };
        Ok(Self {pipeline,layout,format,packed,packed_status,slots:Vec::new(),scratch:Vec::new(),pending:0})
    }

    pub fn packed_status(&self) -> &str { &self.packed_status }
    fn packed_pipeline(device:&wgpu::Device,output:wgpu::TextureFormat)->Result<PackedPipeline,String> {
        device.push_error_scope(wgpu::ErrorFilter::Validation);
        let layout=device.create_bind_group_layout(&wgpu::BindGroupLayoutDescriptor {
            label:Some("T5C packed RGB565 sprite layout"),
            entries:&[
                wgpu::BindGroupLayoutEntry {
                    binding:0,visibility:wgpu::ShaderStages::FRAGMENT,
                    ty:wgpu::BindingType::Texture {sample_type:wgpu::TextureSampleType::Uint,
                        view_dimension:wgpu::TextureViewDimension::D2,multisampled:false},count:None,
                },
                wgpu::BindGroupLayoutEntry {
                    binding:1,visibility:wgpu::ShaderStages::FRAGMENT,
                    ty:wgpu::BindingType::Buffer {ty:wgpu::BufferBindingType::Uniform,
                        has_dynamic_offset:false,min_binding_size:wgpu::BufferSize::new(48)},count:None,
                }
            ],
        });
        let pipe_layout=device.create_pipeline_layout(&wgpu::PipelineLayoutDescriptor {
            label:Some("T5C packed sprite pipeline layout"),bind_group_layouts:&[&layout],push_constant_ranges:&[],
        });
        let shader=device.create_shader_module(wgpu::ShaderModuleDescriptor {
            label:Some("T5C packed RGB565 sprite shader"),
            source:wgpu::ShaderSource::Wgsl(include_str!("packed_sprite.wgsl").into()),
        });
        let pipeline=device.create_render_pipeline(&wgpu::RenderPipelineDescriptor {
            label:Some("T5C native RGB565 sprite pass"),layout:Some(&pipe_layout),
            vertex:wgpu::VertexState {module:&shader,entry_point:"vs_main",buffers:&[]},
            fragment:Some(wgpu::FragmentState {
                module:&shader,entry_point:if output.is_srgb() {"fs_srgb"} else {"fs_linear"},
                targets:&[Some(wgpu::ColorTargetState {format:output,
                    blend:Some(wgpu::BlendState::ALPHA_BLENDING),write_mask:wgpu::ColorWrites::ALL})],
            }),
            primitive:wgpu::PrimitiveState::default(),depth_stencil:None,
            multisample:wgpu::MultisampleState::default(),multiview:None,
        });
        if let Some(e)=pollster::block_on(device.pop_error_scope()) {return Err(format!("packed sprite validation: {e}"));}
        Ok(PackedPipeline {pipeline,layout})
    }

    pub fn reset(&mut self) { self.pending=0; }

    pub fn append(&mut self, device:&wgpu::Device, queue:&wgpu::Queue, input:&[u8],
                  size:[u32;2], pitch:usize, key:Option<(u32,u32)>, placement:Placement,
                  interface_sprite: bool) -> Result<(),String> {
        if self.pending >= MAX_COMMANDS { return Err("sprite command limit reached".into()); }
        let packed=self.packed.is_some();
        if packed {
            sprite_layer::copy_packed(input,size[0],size[1],pitch,&mut self.scratch)?;
        } else {
            sprite_layer::convert_sprite(input,size[0],size[1],pitch,key,&mut self.scratch)?;
        }
        self.append_ready(device,queue,size,placement,interface_sprite,false,packed,key)
    }

    pub fn append_rgba(&mut self,device:&wgpu::Device,queue:&wgpu::Queue,input:&[u8],
                       size:[u32;2],pitch:usize,placement:Placement,interface_sprite:bool)->Result<(),String> {
        if self.pending>=MAX_COMMANDS { return Err("sprite command limit reached".into()); }
        sprite_layer::copy_rgba(input,size[0],size[1],pitch,&mut self.scratch)?;
        self.append_ready(device,queue,size,placement,interface_sprite,true,false,None)
    }

    fn append_ready(&mut self,device:&wgpu::Device,queue:&wgpu::Queue,size:[u32;2],
                    placement:Placement,interface_sprite:bool,native_rgba:bool,packed:bool,
                    key:Option<(u32,u32)>)->Result<(),String> {
        let index = self.pending;
        if self.slots.get(index).map(|s|(s.texture.size,s.texture.packed)) != Some((size,packed)) {
            let (format,layout,uniform_size)=if packed {
                (wgpu::TextureFormat::R16Uint,&self.packed.as_ref().ok_or("packed sprite pipeline missing")?.layout,48)
            } else { (self.format,&self.layout,32) };
            let uniform=device.create_buffer(&wgpu::BufferDescriptor {
                label:Some("T5C sprite placement"),size:uniform_size,
                usage:wgpu::BufferUsages::UNIFORM|wgpu::BufferUsages::COPY_DST,
                mapped_at_creation:false,
            });
            let texture=device.create_texture(&wgpu::TextureDescriptor {
                label:Some(if packed {"T5C static packed RGB565 sprite"} else {"T5C static RGBA sprite"}),size:wgpu::Extent3d {width:size[0],height:size[1],depth_or_array_layers:1},
                mip_level_count:1,sample_count:1,dimension:wgpu::TextureDimension::D2,
                format,usage:wgpu::TextureUsages::TEXTURE_BINDING|wgpu::TextureUsages::COPY_DST,
                view_formats:&[],
            });
            let view=texture.create_view(&Default::default());
            let group=device.create_bind_group(&wgpu::BindGroupDescriptor {
                label:Some("T5C sprite bind group"),layout,
                entries:&[
                    wgpu::BindGroupEntry {binding:0,resource:wgpu::BindingResource::TextureView(&view)},
                    wgpu::BindGroupEntry {binding:1,resource:uniform.as_entire_binding()},
                ],
            });
            let slot=Slot {texture:Texture {texture,group,size,packed,uploaded:Vec::new()},uniform,placement,interface_sprite,native_rgba,key};
            if index == self.slots.len() { self.slots.push(slot); }
            else { self.slots[index]=slot; }
        }
        let slot=&mut self.slots[index];
        let tex=&mut slot.texture;
        if tex.uploaded != self.scratch {
            queue.write_texture(
                wgpu::ImageCopyTexture {texture:&tex.texture,mip_level:0,origin:wgpu::Origin3d::ZERO,aspect:wgpu::TextureAspect::All},
                &self.scratch,wgpu::ImageDataLayout {offset:0,bytes_per_row:Some(size[0]*if packed {2} else {4}),rows_per_image:Some(size[1])},
                wgpu::Extent3d {width:size[0],height:size[1],depth_or_array_layers:1});
            std::mem::swap(&mut tex.uploaded,&mut self.scratch);
        }
        if slot.placement != placement {
            slot.placement=placement;
        }
        // New buffers are uninitialized, so write placement on every append.
        if packed { queue.write_buffer(&slot.uniform,0,&placement.packed_uniform(key)); }
        else { queue.write_buffer(&slot.uniform,0,&placement.uniform()); }
        slot.interface_sprite=interface_sprite;
        slot.native_rgba=native_rgba;
        slot.key=key;
        self.pending+=1;
        Ok(())
    }

    // Consume this frame's count before swapchain acquisition; even a
    // skipped/failed present must not leak commands into subsequent frames.
    pub fn take(&mut self) -> usize { std::mem::take(&mut self.pending) }

    // A replay never re-uploads the sprite pixels. Only the final cursor's
    // placement changes, with clipping recomputed in logical coordinates.
    pub fn move_cursor(&mut self,queue:&wgpu::Queue,count:usize,delta:[i32;2])->bool {
        let Some(slot)=count.checked_sub(1).and_then(|i|self.slots.get_mut(i)) else {return false;};
        if slot.interface_sprite {return false;}
        let Some(placement)=slot.placement.translated(slot.texture.size,delta) else {return false;};
        if slot.placement!=placement {
            slot.placement=placement;
            if slot.texture.packed {queue.write_buffer(&slot.uniform,0,&placement.packed_uniform(slot.key));}
            else {queue.write_buffer(&slot.uniform,0,&placement.uniform());}
        }
        true
    }

    pub fn draw<'a>(&'a self, pass:&mut wgpu::RenderPass<'a>, count:usize, output:[u32;2]) -> (usize,usize,usize,usize) {
        self.draw_in_viewport(pass,count,[0,0,output[0],output[1]])
    }
    pub fn draw_in_viewport<'a>(&'a self, pass:&mut wgpu::RenderPass<'a>, count:usize, viewport:[u32;4]) -> (usize,usize,usize,usize) {
        let [vx,vy,vw,vh]=viewport;
        let mut drawn=0;
        let mut ui=0;
        let mut native=0;
        let mut packed=0;
        for slot in self.slots.iter().take(count) {
            let [x,y,w,h]=slot.placement.scissor([vw,vh]);
            if w==0 || h==0 { continue; }
            if slot.texture.packed {
                pass.set_pipeline(&self.packed.as_ref().expect("packed slot has pipeline").pipeline);
                packed+=1;
            } else { pass.set_pipeline(&self.pipeline); }
            pass.set_bind_group(0,&slot.texture.group,&[]);
            pass.set_scissor_rect(vx+x,vy+y,w,h);
            pass.draw(0..3,0..1);
            drawn+=1;
            if slot.interface_sprite { ui+=1; }
            if slot.native_rgba { native+=1; }
        }
        (drawn,ui,native,packed)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn headless_gpu_composes_ordered_keyed_sprites_when_adapter_available() {
        let instance=wgpu::Instance::new(wgpu::InstanceDescriptor {
            backends:wgpu::Backends::DX12|wgpu::Backends::VULKAN,
            dx12_shader_compiler:wgpu::Dx12Compiler::Fxc,..Default::default()
        });
        let adapter=pollster::block_on(instance.request_adapter(&wgpu::RequestAdapterOptions {
            compatible_surface:None,force_fallback_adapter:false,..Default::default()
        }));
        let Some(adapter)=adapter else {
            eprintln!("No headless graphics adapter; shader and CPU parity tests still executed.");
            return;
        };
        eprintln!("Ordered sprite parity adapter: {:?}",adapter.get_info().backend);
        let (device,queue)=pollster::block_on(adapter.request_device(&wgpu::DeviceDescriptor {
            label:Some("T5C sprite test"),required_features:wgpu::Features::empty(),
            required_limits:wgpu::Limits::downlevel_defaults(),
        },None)).expect("headless device");
        let mut layer=SpriteLayer::new(&device,wgpu::TextureFormat::Rgba8Unorm,true).unwrap();
        assert!(layer.packed.is_some(),"{}",layer.packed_status());
        eprintln!("Ordered sprite pipelines ready.");
        // 2x2 sprite: red, transparent green, blue, white; crop its left column,
        // render at fractional scale (4x2 logical frame -> 6x3 output).
        let sprite=[0x00,0xf8,0xe0,0x07,0x1f,0x00,0xff,0xff];
        let placement=Placement::new([4,2],[2,2],[-1,0],[0,0,4,2]).unwrap();
        // Simulate an interface indicator under the old sprite. Its red and
        // blue pixels make transparent holes and top-most opaque pixels distinct.
        let under=[0x00,0xf8,0x1f,0x00,0x00,0xf8,0x1f,0x00];
        let under_place=Placement::new([4,2],[2,2],[0,0],[0,0,4,2]).unwrap();
        layer.append(&device,&queue,&under,[2,2],4,None,under_place,true).unwrap();
        layer.append(&device,&queue,&sprite,[2,2],4,Some((0x07e0,0x07e0)),placement,false).unwrap();
        // Native RGBA sits above both historical sprites: red with 128 alpha
        // over blue, then a completely transparent pixel over black.
        let rgba=[255,0,0,128,22,44,66,0];
        let rgba_place=Placement::new([4,2],[2,1],[1,0],[0,0,4,2]).unwrap();
        layer.append_rgba(&device,&queue,&rgba,[2,1],8,rgba_place,false).unwrap();
        let count=layer.take();
        assert_eq!(count,3);
        assert_eq!(layer.take(),0);
        let target=device.create_texture(&wgpu::TextureDescriptor {
            label:Some("sprite parity target"),size:wgpu::Extent3d{width:8,height:5,depth_or_array_layers:1},
            mip_level_count:1,sample_count:1,dimension:wgpu::TextureDimension::D2,
            format:wgpu::TextureFormat::Rgba8Unorm,usage:wgpu::TextureUsages::RENDER_ATTACHMENT|wgpu::TextureUsages::COPY_SRC,
            view_formats:&[],
        });
        let read=device.create_buffer(&wgpu::BufferDescriptor {
            label:Some("sprite parity readback"),size:256*5,usage:wgpu::BufferUsages::COPY_DST|wgpu::BufferUsages::MAP_READ,mapped_at_creation:false,
        });
        let view=target.create_view(&Default::default());
        let mut encoder=device.create_command_encoder(&Default::default());
        {
            let attachments=[Some(wgpu::RenderPassColorAttachment {view:&view,resolve_target:None,
                ops:wgpu::Operations {load:wgpu::LoadOp::Clear(wgpu::Color {r:0.0,g:0.0,b:0.0,a:1.0}),store:wgpu::StoreOp::Store}})];
            let mut pass=encoder.begin_render_pass(&wgpu::RenderPassDescriptor {
                label:Some("sprite parity pass"),color_attachments:&attachments,depth_stencil_attachment:None,
                timestamp_writes:None,occlusion_query_set:None,
            });
            pass.set_viewport(1.0,1.0,6.0,3.0,0.0,1.0);
            assert_eq!(layer.draw_in_viewport(&mut pass,count,[1,1,6,3]),(3,1,1,2));
        }
        encoder.copy_texture_to_buffer(
            wgpu::ImageCopyTexture{texture:&target,mip_level:0,origin:wgpu::Origin3d::ZERO,aspect:wgpu::TextureAspect::All},
            wgpu::ImageCopyBuffer{buffer:&read,layout:wgpu::ImageDataLayout{offset:0,bytes_per_row:Some(256),rows_per_image:Some(5)}},
            wgpu::Extent3d{width:8,height:5,depth_or_array_layers:1});
        queue.submit(Some(encoder.finish()));
        let slice=read.slice(..);
        let (tx,rx)=std::sync::mpsc::channel();
        slice.map_async(wgpu::MapMode::Read,move |r|{let _=tx.send(r);});
        device.poll(wgpu::Maintain::Wait);
        rx.recv().unwrap().unwrap();
        let data=slice.get_mapped_range();
        // At noninteger scale boundary ties are implementation-sensitive;
        // check interior pixels. Transparent green reveals RED from the earlier
        // sprite, WHITE overwrites the same red, native red blends over BLUE.
        let pixel=|x:usize,y:usize| &data[y*256+x*4..y*256+x*4+4];
        assert_eq!(pixel(1,1),&[255,0,0,255]);
        assert_eq!(pixel(1,3),&[255,255,255,255]);
        assert_eq!(pixel(3,1),&[128,0,127,255]);
        assert_eq!(pixel(4,1),&[0,0,0,255]);
        assert_eq!(pixel(4,3),&[0,0,0,255]);
        for x in 0..8 {
            assert_eq!(pixel(x,0),&[0,0,0,255]);
            assert_eq!(pixel(x,4),&[0,0,0,255]);
        }
        for y in 0..5 {
            assert_eq!(pixel(0,y),&[0,0,0,255]);
            assert_eq!(pixel(7,y),&[0,0,0,255]);
        }
        drop(data);
        read.unmap();
        // A slot can switch from R16Uint to RGBA and back even with identical
        // geometry and bytes. A key change never needs another texture upload,
        // but must use the current command's uniform (not the cached key).
        layer.append_rgba(&device,&queue,&[1;16],[2,2],8,under_place,false).unwrap();
        assert!(!layer.slots[0].texture.packed);
        assert!(layer.slots[0].native_rgba);
        layer.reset();
        layer.append(&device,&queue,&under,[2,2],4,Some((0,0xffff)),under_place,true).unwrap();
        assert!(layer.slots[0].texture.packed);
        assert_eq!(layer.slots[0].texture.uploaded,under);
        layer.reset();
        layer.append(&device,&queue,&under,[2,2],4,None,under_place,true).unwrap();
        assert_eq!(layer.slots[0].texture.uploaded,under);
        layer.reset();
        // Exercise the fixed command ceiling and clear-on-new-frame behavior.
        for _ in 0..MAX_COMMANDS {
            layer.append(&device,&queue,&under,[2,2],4,None,under_place,true).unwrap();
        }
        assert!(layer.append(&device,&queue,&under,[2,2],4,None,under_place,true).is_err());
        assert_eq!(layer.take(),MAX_COMMANDS);
        layer.append(&device,&queue,&under,[2,2],4,None,under_place,true).unwrap();
        layer.reset();
        assert_eq!(layer.take(),0);
        eprintln!("Headless GPU ordered native RGB565 + native RGBA alpha composition passed ({:?}).",adapter.get_info().backend);
        // The debug texture lives in a separate layer and remains drawable
        // across frames without re-staging. The cursor tail wins if they overlap.
        let mut debug=SpriteLayer::new(&device,wgpu::TextureFormat::Rgba8Unorm,false).unwrap();
        let debug_place=Placement::new([4,2],[2,1],[0,0],[0,0,4,2]).unwrap();
        debug.append_rgba(&device,&queue,&[255,0,0,255,0,255,0,255],[2,1],8,debug_place,false).unwrap();
        let cursor_place=Placement::new([4,2],[1,1],[0,0],[0,0,4,2]).unwrap();
        layer.append(&device,&queue,&[0x1f,0],[1,1],2,None,cursor_place,false).unwrap();
        let count=layer.take();
        // The second pass moves the retained cursor to the far right;
        // the old pixel must reveal the untouched HUD and the new pixel
        // must be blue, without staging any new texture.
        for replay in 0..2 {
            if replay==1 {
                assert!(layer.move_cursor(&queue,count,[3,0]));
                assert_eq!(layer.slots[0].texture.uploaded,[0x1f,0]);
                assert_eq!(layer.take(),0);
            }
            let mut encoder=device.create_command_encoder(&Default::default());
            {
                let attachments=[Some(wgpu::RenderPassColorAttachment{view:&view,resolve_target:None,
                    ops:wgpu::Operations{load:wgpu::LoadOp::Clear(wgpu::Color::BLACK),store:wgpu::StoreOp::Store}})];
                let mut pass=encoder.begin_render_pass(&wgpu::RenderPassDescriptor{label:Some("persistent debug overlay"),
                    color_attachments:&attachments,depth_stencil_attachment:None,timestamp_writes:None,occlusion_query_set:None});
                pass.set_viewport(1.0,1.0,6.0,3.0,0.0,1.0);
                assert_eq!(debug.draw_in_viewport(&mut pass,1,[1,1,6,3]).0,1);
                assert_eq!(layer.draw_in_viewport(&mut pass,count,[1,1,6,3]).0,1);
            }
            encoder.copy_texture_to_buffer(
                wgpu::ImageCopyTexture{texture:&target,mip_level:0,origin:wgpu::Origin3d::ZERO,aspect:wgpu::TextureAspect::All},
                wgpu::ImageCopyBuffer{buffer:&read,layout:wgpu::ImageDataLayout{offset:0,bytes_per_row:Some(256),rows_per_image:Some(5)}},
                wgpu::Extent3d{width:8,height:5,depth_or_array_layers:1});
            queue.submit(Some(encoder.finish()));
            let slice=read.slice(..);
            let (tx,rx)=std::sync::mpsc::channel();
            slice.map_async(wgpu::MapMode::Read,move |r|{let _=tx.send(r);});
            device.poll(wgpu::Maintain::Wait);
            rx.recv().unwrap().unwrap();
            let data=slice.get_mapped_range();
            let pixel=|x:usize,y:usize| &data[y*256+x*4..y*256+x*4+4];
            assert_eq!(pixel(1,1),if replay==0 {&[0,0,255,255]} else {&[255,0,0,255]});
            assert_eq!(pixel(3,1),&[0,255,0,255]); // cached overlay
            assert_eq!(pixel(4,1),&[0,0,0,255]); // outside HUD
            assert_eq!(pixel(6,1),if replay==0 {&[0,0,0,255]} else {&[0,0,255,255]});
            assert_eq!(pixel(0,1),&[0,0,0,255]); // outside fitted viewport
            assert_eq!(pixel(7,1),&[0,0,0,255]);
            drop(data);read.unmap();
        }
        eprintln!("Persistent independent debug layer and cursor priority passed ({:?}).",adapter.get_info().backend);
    }
}
