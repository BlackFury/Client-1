// The native framebuffer path borrows the RGB565 bytes during Queue::write_texture.
// A Win32 surface's row padding is passed to the GPU copy and never interpreted
// as extra visible pixels. The original CPU conversion remains the compatibility
// path for other masks, 32-bit surfaces, unusual pitches and unsupported GPUs.
use crate::pixels::{self, PackedFormat};

pub const FORMAT: wgpu::TextureFormat = wgpu::TextureFormat::R16Uint;

pub fn eligible(fmt: PackedFormat, pitch: usize) -> bool {
    fmt.bits == 16 && fmt.red == 0xf800 && fmt.green == 0x07e0 && fmt.blue == 0x001f &&
        pitch % 2 == 0 && u32::try_from(pitch).is_ok()
}

pub struct NativeFramePipeline {
    pub bind_layout: wgpu::BindGroupLayout,
    pub pipeline: wgpu::RenderPipeline,
}

impl NativeFramePipeline {
    pub fn new(device: &wgpu::Device, output: wgpu::TextureFormat) -> Result<Self,String> {
        device.push_error_scope(wgpu::ErrorFilter::Validation);
        let bind_layout=device.create_bind_group_layout(&wgpu::BindGroupLayoutDescriptor {
            label:Some("T5C native RGB565 frame layout"),
            entries:&[wgpu::BindGroupLayoutEntry {
                binding:0,visibility:wgpu::ShaderStages::FRAGMENT,
                ty:wgpu::BindingType::Texture {
                    sample_type:wgpu::TextureSampleType::Uint,
                    view_dimension:wgpu::TextureViewDimension::D2,multisampled:false,
                },count:None,
            }]
        });
        let layout=device.create_pipeline_layout(&wgpu::PipelineLayoutDescriptor {
            label:Some("T5C native RGB565 pipeline layout"),
            bind_group_layouts:&[&bind_layout],push_constant_ranges:&[],
        });
        let shader=device.create_shader_module(wgpu::ShaderModuleDescriptor {
            label:Some("T5C native RGB565 shader"),
            source:wgpu::ShaderSource::Wgsl(include_str!("packed_frame.wgsl").into()),
        });
        let pipeline=device.create_render_pipeline(&wgpu::RenderPipelineDescriptor {
            label:Some("T5C native RGB565 full-frame pass"),
            layout:Some(&layout),
            vertex:wgpu::VertexState {module:&shader,entry_point:"vs_main",buffers:&[]},
            fragment:Some(wgpu::FragmentState {
                module:&shader,entry_point:if output.is_srgb() {"fs_srgb"} else {"fs_linear"},
                targets:&[Some(wgpu::ColorTargetState {format:output,blend:None,write_mask:wgpu::ColorWrites::ALL})],
            }),
            primitive:wgpu::PrimitiveState::default(),depth_stencil:None,
            multisample:wgpu::MultisampleState::default(),multiview:None,
        });
        if let Some(e)=pollster::block_on(device.pop_error_scope()) { return Err(format!("native RGB565 pipeline validation: {e}")); }
        Ok(Self {bind_layout,pipeline})
    }
}

pub fn upload(queue:&wgpu::Queue,texture:&wgpu::Texture,input:&[u8],
              width:u32,height:u32,pitch:usize) -> Result<(),String> {
    let needed=pixels::required_bytes(width,height,pitch,16).ok_or("invalid RGB565 frame geometry")?;
    let pitch=u32::try_from(pitch).map_err(|_| "RGB565 pitch exceeds GPU copy limit")?;
    if pitch % 2 != 0 || input.len()<needed || texture.width()!=width || texture.height()!=height ||
        texture.format()!=FORMAT { return Err("invalid RGB565 upload".into()); }
    queue.write_texture(
        wgpu::ImageCopyTexture {texture,mip_level:0,origin:wgpu::Origin3d::ZERO,aspect:wgpu::TextureAspect::All},
        &input[..needed],wgpu::ImageDataLayout {offset:0,bytes_per_row:Some(pitch),rows_per_image:Some(height)},
        wgpu::Extent3d {width,height,depth_or_array_layers:1});
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    const RGB565:PackedFormat=PackedFormat {bits:16,red:0xf800,green:0x07e0,blue:0x001f};

    #[test]
    fn native_only_for_exact_supported_layout() {
        assert!(eligible(RGB565,512));
        assert!(!eligible(RGB565,513));
        assert!(!eligible(PackedFormat {red:0x7c00,green:0x03e0,..RGB565},512));
        assert!(!eligible(PackedFormat {bits:32,..RGB565},1024));
    }

    fn render(device:&wgpu::Device,queue:&wgpu::Queue,input:&[u8],
              src:[u32;2],pitch:usize,dst:[u32;2],format:wgpu::TextureFormat,
              overlay:bool,full_sprite:Option<Option<(u32,u32)>>,allow_packed:bool) -> Vec<u8> {
        eprintln!("GPU parity render {format:?}, overlay={overlay}, full_sprite={full_sprite:?}, packed={allow_packed}");
        let pipe=NativeFramePipeline::new(device,format).expect("packed frame pipeline");
        let texture=device.create_texture(&wgpu::TextureDescriptor {
            label:Some("native RGB565 test input"),
            size:wgpu::Extent3d {width:src[0],height:src[1],depth_or_array_layers:1},
            mip_level_count:1,sample_count:1,dimension:wgpu::TextureDimension::D2,format:FORMAT,
            usage:wgpu::TextureUsages::TEXTURE_BINDING|wgpu::TextureUsages::COPY_DST,view_formats:&[],
        });
        upload(queue,&texture,input,src[0],src[1],pitch).unwrap();
        assert!(upload(queue,&texture,&input[..input.len()-1],src[0],src[1],pitch).is_err());
        let view=texture.create_view(&Default::default());
        let binding=device.create_bind_group(&wgpu::BindGroupDescriptor {
            label:Some("native RGB565 test binding"),layout:&pipe.bind_layout,
            entries:&[wgpu::BindGroupEntry {binding:0,resource:wgpu::BindingResource::TextureView(&view)}],
        });
        let target=device.create_texture(&wgpu::TextureDescriptor {
            label:Some("native RGB565 test output"),
            size:wgpu::Extent3d {width:dst[0],height:dst[1],depth_or_array_layers:1},
            mip_level_count:1,sample_count:1,dimension:wgpu::TextureDimension::D2,format,
            usage:wgpu::TextureUsages::RENDER_ATTACHMENT|wgpu::TextureUsages::COPY_SRC,view_formats:&[],
        });
        let row=(dst[0]*4+255)&!255;
        let buffer=device.create_buffer(&wgpu::BufferDescriptor {
            label:Some("native RGB565 test readback"),size:u64::from(row)*u64::from(dst[1]),
            usage:wgpu::BufferUsages::COPY_DST|wgpu::BufferUsages::MAP_READ,mapped_at_creation:false,
        });
        // Use the actual ordered sprite pipeline above the native integer frame.
        let mut layer=crate::sprite_gpu::SpriteLayer::new(device,format,allow_packed).unwrap();
        if let Some(key)=full_sprite {
            let placement=crate::sprite_layer::Placement::new(src,src,[0,0],[0,0,src[0] as i32,src[1] as i32]).unwrap();
            layer.append(device,queue,input,src,pitch,key,placement,true).unwrap();
        } else if overlay {
            let placement=crate::sprite_layer::Placement::new(src,[2,1],[0,0],[0,0,src[0] as i32,src[1] as i32]).unwrap();
            layer.append(device,queue,&[0xe0,0x07,0x00,0xf8],[2,1],4,Some((0x07e0,0x07e0)),placement,true).unwrap();
        }
        let count=layer.take();
        let view_out=target.create_view(&Default::default());
        let mut encoder=device.create_command_encoder(&Default::default());
        {
            let attachments=[Some(wgpu::RenderPassColorAttachment {view:&view_out,resolve_target:None,
                ops:wgpu::Operations {load:wgpu::LoadOp::Clear(wgpu::Color::BLACK),store:wgpu::StoreOp::Store}})];
            let mut pass=encoder.begin_render_pass(&wgpu::RenderPassDescriptor {
                label:Some("native RGB565 parity pass"),color_attachments:&attachments,
                depth_stencil_attachment:None,timestamp_writes:None,occlusion_query_set:None,
            });
            if full_sprite.is_none() {
                pass.set_pipeline(&pipe.pipeline);
                pass.set_bind_group(0,&binding,&[]);
                pass.draw(0..3,0..1);
            }
            let result=layer.draw(&mut pass,count,dst);
            assert_eq!(result,if overlay || full_sprite.is_some() {(1,1,0,if allow_packed {1} else {0})} else {(0,0,0,0)});
        }
        encoder.copy_texture_to_buffer(
            wgpu::ImageCopyTexture {texture:&target,mip_level:0,origin:wgpu::Origin3d::ZERO,aspect:wgpu::TextureAspect::All},
            wgpu::ImageCopyBuffer {buffer:&buffer,layout:wgpu::ImageDataLayout {offset:0,bytes_per_row:Some(row),rows_per_image:Some(dst[1])}},
            wgpu::Extent3d {width:dst[0],height:dst[1],depth_or_array_layers:1});
        queue.submit(Some(encoder.finish()));
        let slice=buffer.slice(..);
        let (tx,rx)=std::sync::mpsc::channel();
        slice.map_async(wgpu::MapMode::Read,move |r|{let _=tx.send(r);});
        device.poll(wgpu::Maintain::Wait);
        rx.recv().unwrap().unwrap();
        let data=slice.get_mapped_range();
        let mut output=Vec::new();
        for y in 0..dst[1] as usize {
            output.extend_from_slice(&data[y*row as usize..y*row as usize+dst[0] as usize*4]);
        }
        drop(data);
        buffer.unmap();
        output
    }

    #[test]
    fn headless_native_frame_matches_all_rgb565_colors() {
        let instance=wgpu::Instance::new(wgpu::InstanceDescriptor {
            backends:wgpu::Backends::DX12|wgpu::Backends::VULKAN,
            dx12_shader_compiler:wgpu::Dx12Compiler::Fxc,..Default::default()
        });
        let Some(adapter)=pollster::block_on(instance.request_adapter(&wgpu::RequestAdapterOptions::default())) else {
            eprintln!("No headless graphics adapter; shader and native eligibility tests still executed.");
            return;
        };
        eprintln!("Native RGB565 parity adapter: {:?}",adapter.get_info().backend);
        let (device,queue)=pollster::block_on(adapter.request_device(&wgpu::DeviceDescriptor {
            label:Some("T5C native RGB565 parity device"),
            required_features:wgpu::Features::empty(),required_limits:wgpu::Limits::downlevel_defaults(),
        },None)).expect("headless device");
        let width=256u32;
        let height=256u32;
        let pitch=width as usize*2+10;
        let len=pixels::required_bytes(width,height,pitch,16).unwrap();
        let mut input=vec![0xab;len];
        for v in 0..=u16::MAX {
            let x=(v as usize)%width as usize;
            let y=(v as usize)/width as usize;
            let i=y*pitch+x*2;
            input[i..i+2].copy_from_slice(&v.to_le_bytes());
        }
        let mut expected=Vec::new();
        pixels::convert(&input,width,height,pitch,RGB565,&mut expected).unwrap();
        for format in [wgpu::TextureFormat::Rgba8Unorm,wgpu::TextureFormat::Rgba8UnormSrgb] {
            let actual=render(&device,&queue,&input,[width,height],pitch,[width,height],format,false,None,true);
            assert_eq!(actual.len(),expected.len());
            for (i,(a,b)) in actual.chunks_exact(4).zip(expected.chunks_exact(4)).enumerate() {
                assert_eq!(a,b,"RGB565 {i:#06x} in {format:?}");
            }
            // Same exhaustive data through the integer *sprite* pipeline;
            // clear background exposes transparent holes and verifies that the
            // key range is compared before unpacking, including 32-bit keys.
            for key in [None,Some((0x1234,0xabcd)),Some((0x10000,0xffffffff)),Some((0x8000,0x1000))] {
                let mut reference=Vec::new();
                crate::sprite_layer::convert_sprite(&input,width,height,pitch,key,&mut reference).unwrap();
                for pixel in reference.chunks_exact_mut(4) {
                    if pixel[3]==0 { pixel.copy_from_slice(&[0,0,0,255]); }
                }
                let actual=render(&device,&queue,&input,[width,height],pitch,[width,height],format,false,Some(key),true);
                assert_eq!(actual.len(),reference.len());
                for (i,(a,b)) in actual.chunks_exact(4).zip(reference.chunks_exact(4)).enumerate() {
                    assert_eq!(a,b,"packed sprite {i:#06x} in {format:?}, key {key:?}");
                }
                // Independent baseline through the retained CPU RGBA path.
                let fallback=render(&device,&queue,&input,[width,height],pitch,[width,height],format,false,Some(key),false);
                assert_eq!(fallback,actual,"packed/CPU sprite parity {format:?}, key {key:?}");
            }
            // 3x3 source, two deliberate padding bytes per row; first sprite
            // pixel is transparent, second red. Test nearest-neighbour scaling.
            let small=[0x1f,0x00,0xff,0xff,0x00,0xf8,0xab,0xcd,
                       0xe0,0x07,0x00,0x00,0x11,0x22,0xab,0xcd,
                       0x12,0x34,0x56,0x78,0xcd,0xab];
            let mut reference=Vec::new();
            pixels::convert(&small,3,3,8,RGB565,&mut reference).unwrap();
            reference[4..8].copy_from_slice(&[255,0,0,255]);
            let actual=render(&device,&queue,&small,[3,3],8,[7,7],format,true,None,true);
            for y in 0..7 {
                for x in 0..7 {
                    let ix=(2*x+1)*3/14; let iy=(2*y+1)*3/14;
                    let a=(y*7+x)*4; let b=(iy*3+ix)*4;
                    assert_eq!(&actual[a..a+4],&reference[b..b+4],"scaled RGB565 ({x},{y}) in {format:?}");
                }
            }
        }
        eprintln!("Native RGB565 GPU parity: all 65536 frame AND sprite colors, linear + sRGB, padded rows, key ranges and CPU fallback, fractional scaling and sprite overlay passed ({:?}).",adapter.get_info().backend);
    }
}
