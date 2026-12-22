// Offscreen parity probe for a real, clipped RAW blit on the pre-light world
// surface. Never writes to the live CPU surface or to the presentation layer.
use crate::{native_frame::{self, NativeFramePipeline}, pixels::{self, PackedFormat},
            sprite_gpu::SpriteLayer, sprite_layer::{self, Placement}};
use std::{sync::mpsc, time::{Duration, Instant}};

const OUTPUT: wgpu::TextureFormat = wgpu::TextureFormat::Rgba8Unorm;
const RGB565: PackedFormat = PackedFormat {bits:16, red:0xf800, green:0x07e0, blue:31};

#[repr(C)]
#[derive(Default, Debug)]
pub struct ProbeResult {
    pub mismatches: u32,
    pub cpu_changed: u32,
    pub transparent: u32,
}

pub struct WorldProbe {
    base: NativeFramePipeline,
    layer: SpriteLayer,
}

pub fn required_bytes(w:u32,h:u32) -> Option<usize> {
    sprite_layer::required_bytes(w,h,(w as usize).checked_mul(2)?)
}

impl WorldProbe {
    pub fn new(device:&wgpu::Device) -> Result<Self,String> {
        Ok(Self {
            base:NativeFramePipeline::new(device,OUTPUT)?,
            layer:SpriteLayer::new(device,OUTPUT,true)?,
        })
    }

    pub fn compare(&mut self, device:&wgpu::Device, queue:&wgpu::Queue,
                   before:&[u8], sprite:&[u8], after:&[u8], w:u32,h:u32,
                   key:Option<(u32,u32)>) -> Result<ProbeResult,String> {
        let bytes=required_bytes(w,h).ok_or("invalid world probe dimensions")?;
        if before.len()!=bytes || sprite.len()!=bytes || after.len()!=bytes {
            return Err("invalid world probe pixel lengths".into());
        }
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
        let placement=Placement::new([w,h],[w,h],[0,0],[0,0,w as i32,h as i32]).ok_or("world probe placement")?;
        self.layer.append(device,queue,sprite,[w,h],w as usize*2,key,placement,false)?;
        let count=self.layer.take();
        let mut encoder=device.create_command_encoder(&wgpu::CommandEncoderDescriptor {label:Some("T5C world offscreen probe")});
        {
            let attachments=[Some(wgpu::RenderPassColorAttachment {
                view:&view,resolve_target:None,
                ops:wgpu::Operations {load:wgpu::LoadOp::Clear(wgpu::Color::BLACK),store:wgpu::StoreOp::Store},
            })];
            let mut pass=encoder.begin_render_pass(&wgpu::RenderPassDescriptor {
                label:Some("T5C world base + RAW sprite"),color_attachments:&attachments,
                depth_stencil_attachment:None,timestamp_writes:None,occlusion_query_set:None,
            });
            pass.set_pipeline(&self.base.pipeline);
            pass.set_bind_group(0,&base_bind,&[]);
            pass.draw(0..3,0..1);
            // Do not mistake the CPU-expanded fallback layer for native GPU parity.
            if self.layer.draw(&mut pass,count,[w,h]) != (1,0,0,1) {
                return Err("native packed world sprite unavailable".into());
            }
        }
        encoder.copy_texture_to_buffer(
            wgpu::ImageCopyTexture {texture:&target,mip_level:0,origin:wgpu::Origin3d::ZERO,aspect:wgpu::TextureAspect::All},
            wgpu::ImageCopyBuffer {buffer:&buffer,layout:wgpu::ImageDataLayout {offset:0,bytes_per_row:Some(row),rows_per_image:Some(h)}},size);
        queue.submit(Some(encoder.finish()));
        let slice=buffer.slice(..);
        let (tx,rx)=mpsc::channel();
        slice.map_async(wgpu::MapMode::Read,move |r|{let _=tx.send(r);});
        // Opt-in diagnostic only. Do not wait indefinitely in the drawing
        // thread. Device polling does not take a surface or object lock.
        let deadline=Instant::now()+Duration::from_millis(if cfg!(test) {5000} else {250});
        loop {
            device.poll(wgpu::Maintain::Poll);
            match rx.try_recv() {
                Ok(Ok(()))=>break,
                Ok(Err(e))=>return Err(format!("world probe readback: {e}")),
                Err(mpsc::TryRecvError::Disconnected)=>return Err("world probe readback disconnected".into()),
                Err(mpsc::TryRecvError::Empty) if Instant::now()>=deadline=>return Err("world probe readback timed out".into()),
                Err(mpsc::TryRecvError::Empty)=>std::thread::sleep(Duration::from_millis(1)),
            }
        }
        let mut reference=Vec::new();
        pixels::convert(after,w,h,w as usize*2,RGB565,&mut reference)?;
        let data=slice.get_mapped_range();
        let mut result=ProbeResult::default();
        for y in 0..h as usize {
            let actual=&data[y*row as usize..y*row as usize+w as usize*4];
            let expected=&reference[y*w as usize*4..(y+1)*w as usize*4];
            result.mismatches+=actual.chunks_exact(4).zip(expected.chunks_exact(4)).filter(|(a,b)|a!=b).count() as u32;
        }
        drop(data);
        buffer.unmap();
        result.cpu_changed=before.chunks_exact(2).zip(after.chunks_exact(2)).filter(|(a,b)|a!=b).count() as u32;
        if let Some((lo,hi))=key {
            result.transparent=sprite.chunks_exact(2).filter(|v| {
                let v=u32::from(u16::from_le_bytes([v[0],v[1]]));
                v>=lo && v<=hi
            }).count() as u32;
        }
        Ok(result)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn bounded_probe_dimensions() {
        assert_eq!(required_bytes(3,2),Some(12));
        assert_eq!(required_bytes(0,2),None);
        assert_eq!(required_bytes(513,2),None);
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
        eprintln!("World intermediate GPU parity and negative control passed ({:?})",adapter.get_info().backend);
    }
}
