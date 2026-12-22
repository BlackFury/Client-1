use crate::sprite_layer::{self, Placement};

struct Texture {
    texture: wgpu::Texture,
    group: wgpu::BindGroup,
    size: [u32;2],
    uploaded: Vec<u8>,
}

// Device-owned final sprite layer, independent from the RGB565 frame upload.
// Texture contents are cached by size and bytes, never by C++ pointer identity.
pub struct SpriteLayer {
    pipeline: wgpu::RenderPipeline,
    layout: wgpu::BindGroupLayout,
    uniform: wgpu::Buffer,
    format: wgpu::TextureFormat,
    texture: Option<Texture>,
    scratch: Vec<u8>,
    pending: Option<Placement>,
}

impl SpriteLayer {
    pub fn new(device: &wgpu::Device, output: wgpu::TextureFormat) -> Result<Self,String> {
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
        let uniform=device.create_buffer(&wgpu::BufferDescriptor {
            label:Some("T5C sprite placement"),size:32,
            usage:wgpu::BufferUsages::UNIFORM|wgpu::BufferUsages::COPY_DST,
            mapped_at_creation:false,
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
        Ok(Self {pipeline,layout,uniform,format,texture:None,scratch:Vec::new(),pending:None})
    }

    pub fn reset(&mut self) { self.pending=None; }

    pub fn upload(&mut self, device:&wgpu::Device, queue:&wgpu::Queue, input:&[u8],
                  size:[u32;2], pitch:usize, key:Option<(u32,u32)>, placement:Placement) -> Result<(),String> {
        self.reset();
        sprite_layer::convert_sprite(input,size[0],size[1],pitch,key,&mut self.scratch)?;
        if self.texture.as_ref().map(|t|t.size) != Some(size) {
            let texture=device.create_texture(&wgpu::TextureDescriptor {
                label:Some("T5C static RGBA sprite"),size:wgpu::Extent3d {width:size[0],height:size[1],depth_or_array_layers:1},
                mip_level_count:1,sample_count:1,dimension:wgpu::TextureDimension::D2,
                format:self.format,usage:wgpu::TextureUsages::TEXTURE_BINDING|wgpu::TextureUsages::COPY_DST,
                view_formats:&[],
            });
            let view=texture.create_view(&Default::default());
            let group=device.create_bind_group(&wgpu::BindGroupDescriptor {
                label:Some("T5C sprite bind group"),layout:&self.layout,
                entries:&[
                    wgpu::BindGroupEntry {binding:0,resource:wgpu::BindingResource::TextureView(&view)},
                    wgpu::BindGroupEntry {binding:1,resource:self.uniform.as_entire_binding()},
                ],
            });
            self.texture=Some(Texture {texture,group,size,uploaded:Vec::new()});
        }
        let tex=self.texture.as_mut().ok_or("missing sprite texture")?;
        if tex.uploaded != self.scratch {
            queue.write_texture(
                wgpu::ImageCopyTexture {texture:&tex.texture,mip_level:0,origin:wgpu::Origin3d::ZERO,aspect:wgpu::TextureAspect::All},
                &self.scratch,wgpu::ImageDataLayout {offset:0,bytes_per_row:Some(size[0]*4),rows_per_image:Some(size[1])},
                wgpu::Extent3d {width:size[0],height:size[1],depth_or_array_layers:1});
            std::mem::swap(&mut tex.uploaded,&mut self.scratch);
        }
        queue.write_buffer(&self.uniform,0,&placement.uniform());
        self.pending=Some(placement);
        Ok(())
    }

    // Consume this frame's command before swapchain acquisition; even a
    // skipped/failed present must not leak the sprite into subsequent frames.
    pub fn take(&mut self) -> Option<Placement> { self.pending.take() }

    pub fn draw<'a>(&'a self, pass:&mut wgpu::RenderPass<'a>, placement:Placement, output:[u32;2]) -> bool {
        let Some(tex)=self.texture.as_ref() else { return false; };
        let [x,y,w,h]=placement.scissor(output);
        if w==0 || h==0 { return false; }
        pass.set_pipeline(&self.pipeline);
        pass.set_bind_group(0,&tex.group,&[]);
        pass.set_scissor_rect(x,y,w,h);
        pass.draw(0..3,0..1);
        true
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn headless_gpu_composes_keyed_sprite_when_adapter_available() {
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
        let (device,queue)=pollster::block_on(adapter.request_device(&wgpu::DeviceDescriptor {
            label:Some("T5C sprite test"),required_features:wgpu::Features::empty(),
            required_limits:wgpu::Limits::downlevel_defaults(),
        },None)).expect("headless device");
        let mut layer=SpriteLayer::new(&device,wgpu::TextureFormat::Rgba8Unorm).unwrap();
        // 2x2 sprite: red, transparent green, blue, white; crop its left column,
        // render at fractional scale (4x2 logical frame -> 6x3 output).
        let sprite=[0x00,0xf8,0xe0,0x07,0x1f,0x00,0xff,0xff];
        let placement=Placement::new([4,2],[2,2],[-1,0],[0,0,4,2]).unwrap();
        layer.upload(&device,&queue,&sprite,[2,2],4,Some((0x07e0,0x07e0)),placement).unwrap();
        assert_eq!(layer.take(),Some(placement));
        assert!(layer.take().is_none());
        let target=device.create_texture(&wgpu::TextureDescriptor {
            label:Some("sprite parity target"),size:wgpu::Extent3d{width:6,height:3,depth_or_array_layers:1},
            mip_level_count:1,sample_count:1,dimension:wgpu::TextureDimension::D2,
            format:wgpu::TextureFormat::Rgba8Unorm,usage:wgpu::TextureUsages::RENDER_ATTACHMENT|wgpu::TextureUsages::COPY_SRC,
            view_formats:&[],
        });
        let read=device.create_buffer(&wgpu::BufferDescriptor {
            label:Some("sprite parity readback"),size:256*3,usage:wgpu::BufferUsages::COPY_DST|wgpu::BufferUsages::MAP_READ,mapped_at_creation:false,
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
            assert!(layer.draw(&mut pass,placement,[6,3]));
        }
        encoder.copy_texture_to_buffer(
            wgpu::ImageCopyTexture{texture:&target,mip_level:0,origin:wgpu::Origin3d::ZERO,aspect:wgpu::TextureAspect::All},
            wgpu::ImageCopyBuffer{buffer:&read,layout:wgpu::ImageDataLayout{offset:0,bytes_per_row:Some(256),rows_per_image:Some(3)}},
            wgpu::Extent3d{width:6,height:3,depth_or_array_layers:1});
        queue.submit(Some(encoder.finish()));
        let slice=read.slice(..);
        let (tx,rx)=std::sync::mpsc::channel();
        slice.map_async(wgpu::MapMode::Read,move |r|{let _=tx.send(r);});
        device.poll(wgpu::Maintain::Wait);
        rx.recv().unwrap().unwrap();
        let data=slice.get_mapped_range();
        // Only logical pixel (0,1) is white; all others stay clear black.
        // At noninteger scale boundary ties are implementation-sensitive;
        // check interior pixels and opaque vs retained background.
        assert_eq!(&data[0..4],&[0,0,0,255]); // transparent green
        assert_eq!(&data[2*256..2*256+4],&[255,255,255,255]); // white
        assert_eq!(&data[2*256+8..2*256+12],&[0,0,0,255]); // outside sprite
        drop(data);
        read.unmap();
        eprintln!("Headless GPU static sprite composition passed ({:?}).",adapter.get_info().backend);
    }
}
