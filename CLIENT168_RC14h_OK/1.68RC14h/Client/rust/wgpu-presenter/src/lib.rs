mod pixels;
#[cfg(any(target_os = "windows",test))]
mod capture_bmp;
mod sprite_layer;
#[cfg(target_os = "windows")]
mod native_frame;
#[cfg(target_os = "windows")]
mod delta_upload;
#[cfg(target_os = "windows")]
mod sprite_gpu;
#[cfg(target_os = "windows")]
mod world_probe;
#[cfg(target_os = "windows")]
mod world_resident;
#[cfg(target_os = "windows")]
mod world_motion;

// Same integer aspect fit as RenderBackend.h. All GPU layers and the
// screenshot share the presentation viewport below.
#[cfg(any(target_os = "windows",test))]
fn fit_viewport(sw:u32,sh:u32,dw:u32,dh:u32)->[u32;4] {
    if sw==0 || sh==0 || dw==0 || dh==0 {return [0;4];}
    let (w,h)=if u64::from(dw)*u64::from(sh)>u64::from(dh)*u64::from(sw) {
        (((u64::from(dh)*u64::from(sw)/u64::from(sh)) as u32).max(1),dh)
    } else {
        (dw,((u64::from(dw)*u64::from(sh)/u64::from(sw)) as u32).max(1))
    };
    [(dw-w)/2,(dh-h)/2,w,h]
}

// Correct at most 2% of aspect mismatch from quantizing logical tiles;
// preserve letterboxing for materially different aspect ratios. Keep the
// same integer comparison as PresentOutputViewport in RenderBackend.h.
#[cfg(any(target_os = "windows",test))]
fn present_viewport(sw:u32,sh:u32,dw:u32,dh:u32)->[u32;4] {
    if sw==0 || sh==0 || dw==0 || dh==0 {return [0;4];}
    let a=u64::from(sw)*u64::from(dh);
    let b=u64::from(dw)*u64::from(sh);
    if a.max(b)-a.min(b)<=a.min(b)/50 {return [0,0,dw,dh];}
    fit_viewport(sw,sh,dw,dh)
}

#[cfg(test)]
#[test]
fn presentation_covers_rounding_but_preserves_large_aspect_changes() {
    assert_eq!(present_viewport(1920,1072,2560,1440),[0,0,2560,1440]);
    assert_eq!(present_viewport(1600,896,1600,900),[0,0,1600,900]);
    assert_eq!(present_viewport(1280,800,640,400),[0,0,640,400]);
    assert_eq!(present_viewport(1280,800,1281,800),[0,0,1281,800]);
    assert_eq!(present_viewport(1280,800,2560,1440),[128,0,2304,1440]);
    assert_eq!(present_viewport(1280,800,0,800),[0;4]);
    assert_eq!(present_viewport(100,100,102,100),[0,0,102,100]);
    assert_eq!(present_viewport(100,100,103,100),[1,0,100,100]);
}

#[cfg(test)]
#[test]
fn output_viewport_preserves_aspect_and_odd_margins() {
    assert_eq!(fit_viewport(1280,800,2560,1440),[128,0,2304,1440]);
    assert_eq!(fit_viewport(1280,720,2560,1440),[0,0,2560,1440]);
    assert_eq!(fit_viewport(1280,800,1281,800),[0,0,1280,800]);
    assert_eq!(fit_viewport(1280,800,800,800),[0,150,800,500]);
    assert_eq!(fit_viewport(1280,800,0,800),[0;4]);
    assert_eq!(fit_viewport(1280,800,1,1),[0,0,1,1]);
}

#[cfg(target_os = "windows")]
mod windows_presenter {
    use super::pixels::{self, PackedFormat, MAX_SIDE};
    use super::{native_frame::{self, NativeFramePipeline}, sprite_gpu::SpriteLayer, sprite_layer::{self, Placement}};
    use raw_window_handle::{RawDisplayHandle, RawWindowHandle, Win32WindowHandle, WindowsDisplayHandle};
    use std::{ffi::c_void, fs::OpenOptions, io::Write, num::NonZeroIsize, panic::{catch_unwind, AssertUnwindSafe}, ptr, sync::{Arc, atomic::{AtomicBool, Ordering}}};

    use std::{os::windows::ffi::OsStringExt, path::{Path,PathBuf}};

    // A one-shot capture reads the actual swap-chain image when supported.
    // Otherwise an identical render pass targets a same-format offscreen image.
    struct Capture {
        texture:Option<wgpu::Texture>,
        buffer:wgpu::Buffer,
        pitch:u32,
        bgra:bool,
    }
    impl Capture {
        fn new(device:&wgpu::Device,config:&wgpu::SurfaceConfiguration)->Option<Self> {
            let bgra=match config.format {
                wgpu::TextureFormat::Bgra8Unorm|wgpu::TextureFormat::Bgra8UnormSrgb=>true,
                wgpu::TextureFormat::Rgba8Unorm|wgpu::TextureFormat::Rgba8UnormSrgb=>false,
                _=>return None,
            };
            let pitch=(config.width*4+255)&!255;
            let size=u64::from(pitch)*u64::from(config.height);
            if size>device.limits().max_buffer_size || config.width>8192 || config.height>8192 {return None;}
            let texture=if config.usage.contains(wgpu::TextureUsages::COPY_SRC) {None} else {
                Some(device.create_texture(&wgpu::TextureDescriptor {
                    label:Some("T5C screenshot composition"),size:wgpu::Extent3d {width:config.width,height:config.height,depth_or_array_layers:1},
                    mip_level_count:1,sample_count:1,dimension:wgpu::TextureDimension::D2,format:config.format,
                    usage:wgpu::TextureUsages::RENDER_ATTACHMENT|wgpu::TextureUsages::COPY_SRC,view_formats:&[],
                }))
            };
            let buffer=device.create_buffer(&wgpu::BufferDescriptor {label:Some("T5C screenshot readback"),
                size,usage:wgpu::BufferUsages::COPY_DST|wgpu::BufferUsages::MAP_READ,mapped_at_creation:false});
            Some(Self {texture,buffer,pitch,bgra})
        }
        fn encode(&self,encoder:&mut wgpu::CommandEncoder,swapchain:&wgpu::Texture,width:u32,height:u32) {
            encoder.copy_texture_to_buffer(wgpu::ImageCopyTexture {texture:self.texture.as_ref().unwrap_or(swapchain),
                mip_level:0,origin:wgpu::Origin3d::ZERO,aspect:wgpu::TextureAspect::All},
                wgpu::ImageCopyBuffer {buffer:&self.buffer,layout:wgpu::ImageDataLayout {
                    offset:0,bytes_per_row:Some(self.pitch),rows_per_image:Some(height)}},
                wgpu::Extent3d {width,height,depth_or_array_layers:1});
        }
        fn save(&self,device:&wgpu::Device,dir:&Path,width:u32,height:u32)->Result<PathBuf,String> {
            let slice=self.buffer.slice(..);
            let (tx,rx)=std::sync::mpsc::channel();
            slice.map_async(wgpu::MapMode::Read,move |r| {let _=tx.send(r);});
            device.poll(wgpu::Maintain::Wait);
            rx.recv().map_err(|e|e.to_string())?.map_err(|e|e.to_string())?;
            let result={
                let pixels=slice.get_mapped_range();
                super::capture_bmp::save(dir,&pixels,width,height,self.pitch,self.bgra).map_err(|e|e.to_string())
            };
            self.buffer.unmap();
            result
        }
    }

    fn log(message: &str) {
        if let Ok(mut file) = OpenOptions::new().create(true).append(true).open("T5C-render.log") {
            let _ = writeln!(file, "wgpu: {message}");
        }
    }

    struct FrameTexture {
        texture: wgpu::Texture,
        bind_group: wgpu::BindGroup,
        width: u32,
        height: u32,
        packed: bool,
        delta:super::delta_upload::TextureDelta,
    }

    struct Presenter {
        surface: wgpu::Surface<'static>,
        device: wgpu::Device,
        queue: wgpu::Queue,
        config: wgpu::SurfaceConfiguration,
        bind_layout: wgpu::BindGroupLayout,
        pipeline: wgpu::RenderPipeline,
        native_pipeline: Option<NativeFramePipeline>,
        presented_native_frame: bool,
        frame: Option<FrameTexture>,
        sprites: Option<SpriteLayer>,
        // Independent, persistent overlay. No allocation when disabled and
        // never consumes a regular cursor/UI sprite slot.
        debug_layer: Option<SpriteLayer>,
        debug_frame: [u32;2],
        debug_drawn: bool,
        presented_count: u64,
        upload_stats: super::delta_upload::UploadStats,
        replay: Option<(bool,usize)>,
        world_probe: Option<super::world_probe::WorldProbe>,
        resident: Option<super::world_resident::ResidentWorld>,
        resident_ready: bool,
        motion:Option<super::world_motion::MotionRenderer>,
        motion_pending:Option<(super::world_motion::Snapshot,Vec<super::world_motion::ActorKey>)>,
        motion_failed:bool,
        resident_presented: u64,
        resident_sprite_ready: super::world_resident::SpriteStats,
        resident_nck_presented: u64,
        resident_nck_total_pixels: u64,
        resident_raw_presented: u64,
        resident_raw_total_pixels: u64,
        resident_mixed_presented: u64,
        presented_sprite: bool,
        presented_rgba_sprite: bool,
        presented_packed_sprite: bool,
        presented_ui_sprite: bool,
        presented_sprite_batch: bool,
        rgba: Vec<u8>,
        failed: Arc<AtomicBool>,
        missed_frames: u8,
        presented_first: bool,
        // Keep the instance alive until the surface and its device are dropped.
        _instance: wgpu::Instance,
    }

    impl Presenter {
        fn create(hwnd: *mut c_void, hinstance: *mut c_void, w: u32, h: u32) -> Result<Self, String> {
            log(&format!("presenter build commit {}",option_env!("T5C_BUILD_COMMIT").unwrap_or("local/unknown")));
            if w == 0 || h == 0 || w > MAX_SIDE || h > MAX_SIDE {
                return Err("invalid initial window size".into());
            }
            let hwnd = NonZeroIsize::new(hwnd as isize).ok_or("null HWND")?;
            let mut handle = Win32WindowHandle::new(hwnd);
            handle.hinstance = NonZeroIsize::new(hinstance as isize);
            let instance = wgpu::Instance::new(wgpu::InstanceDescriptor {
                backends: wgpu::Backends::DX12 | wgpu::Backends::VULKAN,
                dx12_shader_compiler: wgpu::Dx12Compiler::Fxc,
                ..Default::default()
            });
            // SAFETY: the C++ owner creates this on the HWND's owning thread,
            // serializes every use, and releases it before destroying/recreating the window.
            let surface: wgpu::Surface<'static> = unsafe {
                instance.create_surface_unsafe(wgpu::SurfaceTargetUnsafe::RawHandle {
                    raw_display_handle: RawDisplayHandle::Windows(WindowsDisplayHandle::new()),
                    raw_window_handle: RawWindowHandle::Win32(handle),
                })
            }.map_err(|e| format!("surface creation: {e}"))?;
            let adapter = pollster::block_on(instance.request_adapter(&wgpu::RequestAdapterOptions {
                power_preference: wgpu::PowerPreference::HighPerformance,
                compatible_surface: Some(&surface),
                force_fallback_adapter: false,
            })).ok_or("no compatible DX12/Vulkan adapter")?;
            let info = adapter.get_info();
            let (device, queue) = pollster::block_on(adapter.request_device(
                &wgpu::DeviceDescriptor {
                    label: Some("T5C presentation"),
                    required_features: wgpu::Features::empty(),
                    required_limits: wgpu::Limits::downlevel_defaults().using_resolution(adapter.limits()),
                }, None,
            )).map_err(|e| format!("device creation: {e}"))?;
            if w > device.limits().max_texture_dimension_2d || h > device.limits().max_texture_dimension_2d {
                return Err("initial size exceeds adapter limits".into());
            }
            let failed = Arc::new(AtomicBool::new(false));
            let failure = Arc::clone(&failed);
            device.on_uncaptured_error(Box::new(move |e| {
                log(&format!("device error: {e}"));
                failure.store(true, Ordering::Release);
            }));
            let mut config = surface.get_default_config(&adapter, w, h).ok_or("surface has no configuration")?;
            let caps = surface.get_capabilities(&adapter);
            if let Some(fmt) = caps.formats.iter().find(|f| f.is_srgb()) { config.format = *fmt; }
            config.present_mode = wgpu::PresentMode::Fifo;
            if caps.usages.contains(wgpu::TextureUsages::COPY_SRC) {
                config.usage|=wgpu::TextureUsages::COPY_SRC;
            }
            device.push_error_scope(wgpu::ErrorFilter::Validation);
            surface.configure(&device, &config);
            let bind_layout = device.create_bind_group_layout(&wgpu::BindGroupLayoutDescriptor {
                label: Some("T5C frame texture"),
                entries: &[wgpu::BindGroupLayoutEntry {
                    binding: 0,
                    visibility: wgpu::ShaderStages::FRAGMENT,
                    ty: wgpu::BindingType::Texture {
                        sample_type: wgpu::TextureSampleType::Float { filterable: false },
                        view_dimension: wgpu::TextureViewDimension::D2,
                        multisampled: false,
                    },
                    count: None,
                }],
            });
            let layout = device.create_pipeline_layout(&wgpu::PipelineLayoutDescriptor {
                label: Some("T5C presentation layout"),
                bind_group_layouts: &[&bind_layout],
                push_constant_ranges: &[],
            });
            let shader = device.create_shader_module(wgpu::ShaderModuleDescriptor {
                label: Some("T5C presentation shader"),
                source: wgpu::ShaderSource::Wgsl(include_str!("frame.wgsl").into()),
            });
            let pipeline = device.create_render_pipeline(&wgpu::RenderPipelineDescriptor {
                label: Some("T5C full-frame pass"),
                layout: Some(&layout),
                vertex: wgpu::VertexState { module: &shader, entry_point: "vs_main", buffers: &[] },
                fragment: Some(wgpu::FragmentState {
                    module: &shader, entry_point: "fs_main",
                    targets: &[Some(wgpu::ColorTargetState {
                        format: config.format, blend: None, write_mask: wgpu::ColorWrites::ALL,
                    })],
                }),
                primitive: wgpu::PrimitiveState::default(),
                depth_stencil: None,
                multisample: wgpu::MultisampleState::default(),
                multiview: None,
            });
            if let Some(e) = pollster::block_on(device.pop_error_scope()) {
                return Err(format!("pipeline validation: {e}"));
            }
            let usages = wgpu::TextureUsages::TEXTURE_BINDING | wgpu::TextureUsages::COPY_DST;
            let native_pipeline = if std::env::var("T5C_GPU_RGB565").ok().as_deref() == Some("0") {
                log("native RGB565 texture path disabled; keeping CPU conversion");
                None
            } else if !adapter.get_texture_format_features(native_frame::FORMAT).allowed_usages.contains(usages) {
                log("native RGB565 texture unsupported; keeping CPU conversion");
                None
            } else {
                match NativeFramePipeline::new(&device, config.format) {
                    Ok(p) => Some(p),
                    Err(e) => { log(&format!("optional native RGB565 pipeline unavailable: {e}")); None }
                }
            };
            let packed_sprites = if std::env::var("T5C_GPU_PACKED_SPRITES").ok().as_deref() == Some("0") {
                log("native RGB565 sprites explicitly disabled by T5C_GPU_PACKED_SPRITES=0");
                false
            } else if !adapter.get_texture_format_features(wgpu::TextureFormat::R16Uint).allowed_usages.contains(usages) {
                log("native RGB565 sprites unsupported by adapter (R16Uint texture usages)");
                false
            } else { true };
            let sprites = match SpriteLayer::new(&device, config.format, packed_sprites) {
                Ok(layer) => { log(layer.packed_status()); Some(layer) },
                Err(e) => { log(&format!("optional sprite layer unavailable: {e}")); None }
            };
            log(&format!("initialized {:?}, surface {}x{}, format {:?}", info.backend, w, h, config.format));
            Ok(Self { surface, device, queue, config, bind_layout, pipeline, native_pipeline,
                presented_native_frame: false, frame: None, sprites, debug_layer:None, debug_frame:[0,0], debug_drawn:false, presented_count:0, upload_stats:Default::default(), replay:None, world_probe: None, resident:None, resident_ready:false, motion:None, motion_pending:None, motion_failed:false, resident_presented:0, resident_sprite_ready:Default::default(), resident_nck_presented:0, resident_nck_total_pixels:0, resident_raw_presented:0, resident_raw_total_pixels:0, resident_mixed_presented:0,
                presented_sprite: false, presented_rgba_sprite: false, presented_packed_sprite: false, presented_ui_sprite: false, presented_sprite_batch: false, rgba: Vec::new(), failed, missed_frames: 0, presented_first: false, _instance: instance })
        }

        fn upload(&mut self, input: &[u8], width: u32, height: u32, pitch: usize, fmt: PackedFormat) -> Result<(), String> {
            // No replay may outlive the next frame upload or its sprite slots.
            self.replay=None;
            self.motion_pending=None;
            // A new upload invalidates the previous resident world frame.
            self.resident_ready=false;
            self.resident_sprite_ready=Default::default();
            // A new CPU frame begins a new sprite command lifetime.
            if let Some(layer) = self.sprites.as_mut() { layer.reset(); }
            if self.failed.load(Ordering::Acquire) {
                return Err("device failed".into());
            }
            if width > self.device.limits().max_texture_dimension_2d || height > self.device.limits().max_texture_dimension_2d {
                return Err("frame exceeds texture limits".into());
            }
            let packed = self.native_pipeline.is_some() && native_frame::eligible(fmt, pitch);
            // Keep the historical CPU format converter for all other layouts.
            if !packed { pixels::convert(input, width, height, pitch, fmt, &mut self.rgba)?; }
            if self.frame.as_ref().map(|f| (f.width, f.height, f.packed)) != Some((width, height, packed)) {
                let (format, bind_layout) = if packed {
                    (native_frame::FORMAT, &self.native_pipeline.as_ref().ok_or("native pipeline missing")?.bind_layout)
                } else {
                    (if self.config.format.is_srgb() { wgpu::TextureFormat::Rgba8UnormSrgb } else { wgpu::TextureFormat::Rgba8Unorm }, &self.bind_layout)
                };
                let texture = self.device.create_texture(&wgpu::TextureDescriptor {
                    label: Some("T5C packed frame upload"),
                    size: wgpu::Extent3d { width, height, depth_or_array_layers: 1 },
                    mip_level_count: 1, sample_count: 1, dimension: wgpu::TextureDimension::D2,
                    format, usage: wgpu::TextureUsages::TEXTURE_BINDING | wgpu::TextureUsages::COPY_DST,
                    view_formats: &[],
                });
                let view = texture.create_view(&Default::default());
                let bind_group = self.device.create_bind_group(&wgpu::BindGroupDescriptor {
                    label: Some("T5C frame bind group"),
                    layout: bind_layout,
                    entries: &[wgpu::BindGroupEntry { binding: 0, resource: wgpu::BindingResource::TextureView(&view) }],
                });
                self.frame = Some(FrameTexture { texture, bind_group, width, height, packed, delta:Default::default() });
                let path = if packed {"native GPU RGB565"} else {"CPU conversion to RGBA"};
                log(&format!("source frame {width}x{height}, {} bpp, {path}", fmt.bits));
            }
            let frame = self.frame.as_mut().ok_or("frame missing")?;
            let stats=if packed {
                frame.delta.upload(&self.queue,&frame.texture,input,2,pitch)?
            } else {
                frame.delta.upload(&self.queue,&frame.texture,&self.rgba,4,width as usize*4)?
            };
            self.upload_stats.add(stats);
            Ok(())
        }

        fn upload_sprite(&mut self, input: &[u8], w: u32, h: u32, pitch: usize,
                         key: Option<(u32,u32)>, origin: [i32;2], clip: [i32;4], interface_sprite: bool) -> Result<(),String> {
            if self.failed.load(Ordering::Acquire) { return Err("device failed".into()); }
            let frame = self.frame.as_ref().ok_or("frame missing")?;
            let layer = self.sprites.as_mut().ok_or("sprite pipeline unavailable")?;
            let placement = Placement::new([frame.width,frame.height],[w,h],origin,clip)
                .ok_or("invalid sprite placement")?;
            layer.append(&self.device,&self.queue,input,[w,h],pitch,key,placement,interface_sprite)
        }

        fn upload_rgba_sprite(&mut self,input:&[u8],w:u32,h:u32,pitch:usize,
                              origin:[i32;2],clip:[i32;4],interface_sprite:bool)->Result<(),String> {
            if self.failed.load(Ordering::Acquire) { return Err("device failed".into()); }
            let frame=self.frame.as_ref().ok_or("frame missing")?;
            let layer=self.sprites.as_mut().ok_or("sprite pipeline unavailable")?;
            let placement=Placement::new([frame.width,frame.height],[w,h],origin,clip)
                .ok_or("invalid native RGBA sprite placement")?;
            layer.append_rgba(&self.device,&self.queue,input,[w,h],pitch,placement,interface_sprite)
        }

        fn debug_bitmap(&mut self,input:&[u8],w:u32,h:u32)->Result<(),String> {
            // A rejected update hides only the debug texture.
            self.debug_frame=[0,0];
            if self.failed.load(Ordering::Acquire) {return Err("debug bitmap device failed".into());}
            let frame=self.frame.as_ref().ok_or("debug bitmap has no frame")?;
            let frame_size=[frame.width,frame.height];
            let placement=Placement::new(frame_size,[w,h],[8,8],[0,0,frame.width as i32,frame.height as i32])
                .ok_or("debug bitmap placement rejected")?;
            if self.debug_layer.is_none() {
                self.debug_layer=Some(SpriteLayer::new(&self.device,self.config.format,false)?);
            }
            let layer=self.debug_layer.as_mut().ok_or("debug layer unavailable")?;
            layer.reset();
            layer.append_rgba(&self.device,&self.queue,input,[w,h],w as usize*4,placement,false)?;
            // The one slot persists until another sample replaces it. Unlike
            // the normal sprite tail it is intentionally NOT consumed per frame.
            self.debug_frame=frame_size;
            Ok(())
        }

        fn stage_resident(&mut self,desc:super::world_resident::LightDesc,source:&[u8],light:&[u8],
            reference:&[u8],sprites:Option<&super::world_resident::SpriteInput<'_>>)->Result<(),String> {
            self.resident_ready=false;
            self.resident_sprite_ready=Default::default();
            if self.failed.load(Ordering::Acquire) {return Err("resident world device failed".into());}
            let frame=self.frame.as_ref().ok_or("resident world frame missing")?;
            if !frame.packed || frame.width!=desc.width || frame.height!=desc.height {
                return Err("resident world requires matching RGB565 frame".into());
            }
            if self.resident.is_none() {
                self.resident=Some(super::world_resident::ResidentWorld::new(&self.device,self.config.format)?);
            }
            self.resident_sprite_ready=self.resident.as_mut().ok_or("resident world pipeline missing")?.stage_with_sprites(
                &self.device,&self.queue,desc,source,light,reference,&frame.texture,sprites)?;
            self.resident_ready=true;
            Ok(())
        }

        fn present(&mut self, width: u32, height: u32,capture_dir:Option<&Path>) -> Result<bool, String> {
            self.replay=None;
            let resident_ready=std::mem::take(&mut self.resident_ready);
            let motion_pending=self.motion_pending.take();
            let sprite_stats=std::mem::take(&mut self.resident_sprite_ready);
            let sprite_count = self.sprites.as_mut().map_or(0,SpriteLayer::take);
            if width == 0 || height == 0 { return Ok(false); }
            if self.failed.load(Ordering::Acquire) || width > self.device.limits().max_texture_dimension_2d || height > self.device.limits().max_texture_dimension_2d {
                return Err("device failed or invalid output size".into());
            }
            let frame = self.frame.as_ref().ok_or("frame not uploaded")?;
            let viewport=super::present_viewport(frame.width,frame.height,width,height);
            let [vx,vy,vw,vh]=viewport;
            if (self.config.width, self.config.height) != (width, height) {
                // Outdated swap-chain images while the user is dragging are
                // transient. Count repeated failures only at a stable size.
                self.missed_frames=0;
                self.config.width = width;
                self.config.height = height;
                self.surface.configure(&self.device, &self.config);
            }
            let mut result = self.surface.get_current_texture();
            if matches!(&result, Err(wgpu::SurfaceError::Lost | wgpu::SurfaceError::Outdated)) {
                self.surface.configure(&self.device, &self.config);
                result = self.surface.get_current_texture();
            }
            let output = match result {
                Ok(output) => { self.missed_frames = 0; output }
                Err(wgpu::SurfaceError::OutOfMemory) => return Err("surface out of memory".into()),
                Err(e) => {
                    self.missed_frames = self.missed_frames.saturating_add(1);
                    if self.missed_frames > 5 { return Err(format!("repeated surface errors: {e}")); }
                    return Ok(false);
                }
            };
            let view = output.texture.create_view(&Default::default());
            let capture=capture_dir.and_then(|_|Capture::new(&self.device,&self.config));
            let capture_view=capture.as_ref().and_then(|c|c.texture.as_ref()).map(|t|t.create_view(&Default::default()));
            let mut encoder = self.device.create_command_encoder(&wgpu::CommandEncoderDescriptor { label: Some("T5C present") });
            let mut motion_active=false;
            if let Some(((snapshot,actor_keys),(lit,reference,epoch)))=motion_pending.zip(
                if resident_ready {self.resident.as_ref().and_then(|r|r.motion_input())} else {None}) {
                if self.motion.is_none() && !self.motion_failed {
                    match super::world_motion::MotionRenderer::new(&self.device,self.config.format) {
                        Ok(m)=>self.motion=Some(m),
                        Err(e)=>{log(&e);self.motion_failed=true;}
                    }
                }
                if let Some(m)=self.motion.as_mut() {
                    let (active,slots)=m.prepare(&self.device,&self.queue,&mut encoder,snapshot,lit,reference,&frame.texture,epoch,&actor_keys,
                        self.resident.as_ref().and_then(|r|r.actor_geometry()));
                    motion_active=active;
                    if let Some(r)=&self.resident {r.set_actor_slots(&self.queue,&slots);}
                }
            } else if let Some(m)=self.motion.as_mut() {m.invalidate();}
            let resident = if resident_ready {
                self.resident.as_ref().filter(|r|r.encode_light(&self.queue,&mut encoder))
            } else {None};
            if resident.is_none() {
                motion_active=false;
                if let Some(m)=self.motion.as_mut() {m.invalidate();}
            }
            let mut sprite_drawn = 0;
            let mut ui_drawn = 0;
            let mut rgba_drawn = 0;
            let mut packed_drawn = 0;
            let mut debug_drawn=false;
            for target in std::iter::once(&view).chain(capture_view.as_ref()) {
                let attachments = [Some(wgpu::RenderPassColorAttachment {
                    view: target, resolve_target: None,
                    ops: wgpu::Operations { load: wgpu::LoadOp::Clear(wgpu::Color::BLACK), store: wgpu::StoreOp::Store },
                })];
                let mut pass = encoder.begin_render_pass(&wgpu::RenderPassDescriptor {
                    label: Some("T5C present"), color_attachments: &attachments,
                    depth_stencil_attachment: None, timestamp_writes: None, occlusion_query_set: None,
                });
                pass.set_viewport(vx as f32,vy as f32,vw as f32,vh as f32,0.0,1.0);
                pass.set_scissor_rect(vx,vy,vw,vh);
                let pipeline = if frame.packed {
                    &self.native_pipeline.as_ref().ok_or("native frame pipeline missing")?.pipeline
                } else { &self.pipeline };
                if !(motion_active && self.motion.as_ref().map_or(false,|m|m.draw(&mut pass))) && !resident.map_or(false,|r|r.draw(&mut pass)) {
                    pass.set_pipeline(pipeline);
                    pass.set_bind_group(0, &frame.bind_group, &[]);
                    pass.draw(0..3, 0..1);
                }
                if self.debug_frame==[frame.width,frame.height] {
                    if let Some(layer)=&self.debug_layer {
                        debug_drawn=layer.draw_in_viewport(&mut pass,1,viewport).0!=0;
                    }
                }
                // Cursor/interface tail still has priority over the HUD.
                if let Some(layer) = &self.sprites {
                    (sprite_drawn,ui_drawn,rgba_drawn,packed_drawn) = layer.draw_in_viewport(&mut pass,sprite_count,viewport);
                }
            }
            if let Some(c)=&capture { c.encode(&mut encoder,&output.texture,width,height); }
            self.queue.submit(Some(encoder.finish()));
            if let Some(r)=resident {r.mark_light_submitted();}
            output.present();
            self.presented_count=self.presented_count.wrapping_add(1);
            let saved=match (capture_dir,capture.as_ref()) {
                (Some(dir),Some(c))=>match c.save(&self.device,dir,width,height) {
                    Ok(path)=>{log(&format!("screenshot: GPU final {}x{} saved {}; source={}",width,height,path.display(),
                        if c.texture.is_some() {"identical offscreen composition"} else {"swapchain"}));true},
                    Err(e)=>{log(&format!("screenshot: GPU export failed: {e}"));false},
                },
                (Some(_),None)=>{log("screenshot: surface format/size unsupported");false},
                _=>false,
            };
            self.replay=Some((resident.is_some(),sprite_count));
            if motion_active {
                if let Some(message)=self.motion.as_mut().and_then(|m|m.presented(false)) {log(&message);}
            }
            if debug_drawn && !self.debug_drawn {
                self.debug_drawn=true;
                log("debug overlay first actually presented; persistent isolated RGBA texture");
            }
            if let Some(r)=resident {
                self.resident_presented+=1;
                let terrain=r.terrain_staged_count();
                if terrain>0 && (self.resident_presented==1 || self.resident_presented%150==0) {
                    log(&format!("terrain-hd: presented_world_frame={} staged_records={}; submitted to GPU, no per-pixel readback",self.resident_presented,terrain));
                }
                if sprite_stats.nck_pixels>0 {
                    self.resident_nck_presented+=1;
                    self.resident_nck_total_pixels+=u64::from(sprite_stats.nck_pixels);
                    if self.resident_nck_presented==1 || self.resident_nck_presented%150==0 {
                        log(&format!("world-resident-nck: presented={} draws={} GPU_owned_pixels={} total_GPU_owned_pixels={} logical={}x{}; NCK color resolved from original mask before lighting; no GPU readback",
                            self.resident_nck_presented,sprite_stats.nck_draws,sprite_stats.nck_pixels,self.resident_nck_total_pixels,frame.width,frame.height));
                    }
                }
                if sprite_stats.raw_pixels>0 {
                    self.resident_raw_presented+=1;
                    self.resident_raw_total_pixels+=u64::from(sprite_stats.raw_pixels);
                    if self.resident_raw_presented==1 || self.resident_raw_presented%150==0 {
                        log(&format!("world-resident-raw: presented={} draws={} GPU_owned_pixels={} total_GPU_owned_pixels={} logical={}x{}; native packed RGB565, inclusive GPU color key, no CPU RGBA expansion or GPU readback",
                            self.resident_raw_presented,sprite_stats.raw_draws,sprite_stats.raw_pixels,self.resident_raw_total_pixels,frame.width,frame.height));
                    }
                }
                if sprite_stats.raw_pixels>0 && sprite_stats.nck_pixels>0 {
                    self.resident_mixed_presented+=1;
                    if self.resident_mixed_presented==1 || self.resident_mixed_presented%150==0 {
                        log(&format!("world-resident-mixed: presented={} raw_draws={} nck_draws={} raw_pixels={} nck_pixels={}; ordered prelight reconstruction",
                            self.resident_mixed_presented,sprite_stats.raw_draws,sprite_stats.nck_draws,sprite_stats.raw_pixels,sprite_stats.nck_pixels));
                    }
                }
                if self.resident_presented==1 || self.resident_presented%150==0 {
                    log(&format!("world-resident: presented={} logical={}x{} GPU lighting + post-light composition; no GPU readback",
                        self.resident_presented,frame.width,frame.height));
                    let (world,reused)=resident.unwrap().upload_totals();
                    let mut totals=self.upload_stats;totals.add(world);
                    log(&format!("gpu-upload: enabled={} frames={} requested_bytes={} uploaded_bytes={} writes={} full={} partial={} skipped={} reused_light_passes={}",
                        super::delta_upload::enabled(),self.resident_presented,totals.requested,totals.uploaded,totals.writes,totals.full,totals.partial,totals.skipped,reused));
                    let (headers,reused_headers,assets,asset_bytes)=resident.unwrap().hd_upload_totals();
                    log(&format!("gpu-hd: frames={} header_writes={} header_reused={} asset_uploads={} asset_bytes={}",
                        self.resident_presented,headers,reused_headers,assets,asset_bytes));
                }
            }
            if frame.packed && !self.presented_native_frame {
                log("first native RGB565 frame decoded by GPU (no CPU RGBA expansion)");
                self.presented_native_frame = true;
            }
            if packed_drawn > 0 && !self.presented_packed_sprite {
                log("first native RGB565 sprite composed by GPU (R16Uint, shader color key, no CPU RGBA expansion)");
                self.presented_packed_sprite = true;
            }
            if sprite_drawn > rgba_drawn + packed_drawn && !self.presented_sprite {
                log("first static RGBA sprite composed by GPU (color-keyed final layer)");
                self.presented_sprite = true;
            }
            if rgba_drawn > 0 && !self.presented_rgba_sprite {
                log("first native RGBA8 PNG sprite composed by GPU (straight alpha, no RGB565 intermediate)");
                self.presented_rgba_sprite = true;
            }
            if ui_drawn > 0 && !self.presented_ui_sprite {
                log("first interface indicator composed by GPU");
                self.presented_ui_sprite = true;
            }
            if sprite_drawn > 1 && !self.presented_sprite_batch {
                log(&format!("first ordered GPU sprite batch presented ({sprite_drawn} sprites, {ui_drawn} interface indicators, {rgba_drawn} native RGBA, {packed_drawn} packed RGB565, {} CPU-expanded)",sprite_drawn-rgba_drawn-packed_drawn));
                self.presented_sprite_batch = true;
            }
            if !self.presented_first {
                log(&format!("first frame presented at {width}x{height}"));
                self.presented_first = true;
            }
            Ok(saved)
        }
        // A successful original presentation owns all immutable resources.
        // Re-use the exact composed light/reference textures and ordered
        // overlay slots, moving only the proven GPU cursor at their tail.
        fn refresh_world(&mut self,width:u32,height:u32,delta:Option<[i32;2]>)->bool {
            let Some((resident_ready,count))=self.replay else {return false;};
            if (width,height)!=(self.config.width,self.config.height) || self.failed.load(Ordering::Acquire) {
                self.replay=None;return false;
            }
            let Some(frame)=self.frame.as_ref() else {return false;};
            if let Some(delta)=delta {
                let Some(layer)=self.sprites.as_mut() else {return false;};
                if !layer.move_cursor(&self.queue,count,delta) {self.replay=None;return false;}
            }
            let output=match self.surface.get_current_texture() {
                Ok(output)=>output,Err(_)=>{self.replay=None;return false;}
            };
            let view=output.texture.create_view(&Default::default());
            let mut encoder=self.device.create_command_encoder(&wgpu::CommandEncoderDescriptor {label:Some("T5C cached world refresh")});
            let motion_active=resident_ready && self.motion.as_ref().map_or(false,|m|m.refresh_phase(&self.queue));
            {
                let attachments=[Some(wgpu::RenderPassColorAttachment {view:&view,resolve_target:None,
                    ops:wgpu::Operations {load:wgpu::LoadOp::Clear(wgpu::Color::BLACK),store:wgpu::StoreOp::Store}})];
                let mut pass=encoder.begin_render_pass(&wgpu::RenderPassDescriptor {label:Some("T5C cached world refresh"),
                    color_attachments:&attachments,depth_stencil_attachment:None,timestamp_writes:None,occlusion_query_set:None});
                let viewport=super::present_viewport(frame.width,frame.height,width,height);
                let [vx,vy,vw,vh]=viewport;
                pass.set_viewport(vx as f32,vy as f32,vw as f32,vh as f32,0.0,1.0);
                pass.set_scissor_rect(vx,vy,vw,vh);
                let resident=if resident_ready {self.resident.as_ref()} else {None};
                if !(motion_active && self.motion.as_ref().map_or(false,|m|m.draw(&mut pass))) && !resident.map_or(false,|r|r.draw(&mut pass)) {
                    let pipeline=if frame.packed {
                        let Some(p)=self.native_pipeline.as_ref() else {return false;}; &p.pipeline
                    } else {&self.pipeline};
                    pass.set_pipeline(pipeline);pass.set_bind_group(0,&frame.bind_group,&[]);pass.draw(0..3,0..1);
                }
                if self.debug_frame==[frame.width,frame.height] {
                    if let Some(debug)=&self.debug_layer {debug.draw_in_viewport(&mut pass,1,viewport);}
                }
                if let Some(layer)=&self.sprites {layer.draw_in_viewport(&mut pass,count,viewport);}
            }
            self.queue.submit(Some(encoder.finish()));
            output.present();
            self.presented_count=self.presented_count.wrapping_add(1);
            if motion_active {
                if let Some(message)=self.motion.as_mut().and_then(|m|m.presented(true)) {log(&message);}
            }
            true
        }
    }

    fn ffi_result(result: Result<Result<(), String>, Box<dyn std::any::Any + Send>>) -> i32 {
        match result {
            Ok(Ok(())) => 1,
            Ok(Err(e)) => { log(&e); 0 }
            Err(_) => { log("panic contained at C ABI boundary"); 0 }
        }
    }

    // C ABI: window and all pixel pointers are borrowed, the opaque handle is
    // owned by the caller and must be destroyed exactly once.
    #[no_mangle]
    pub extern "C" fn t5c_wgpu_create(hwnd: *mut c_void, instance: *mut c_void, w: u32, h: u32) -> *mut c_void {
        match catch_unwind(AssertUnwindSafe(|| Presenter::create(hwnd, instance, w, h))) {
            Ok(Ok(p)) => Box::into_raw(Box::new(p)).cast(),
            Ok(Err(e)) => { log(&e); ptr::null_mut() }
            Err(_) => { log("panic creating presenter"); ptr::null_mut() }
        }
    }

    #[no_mangle]
    pub unsafe extern "C" fn t5c_wgpu_upload(
        handle: *mut c_void, input: *const u8, len: usize, w: u32, h: u32,
        pitch: usize, bpp: u32, red: u32, green: u32, blue: u32,
    ) -> i32 {
        ffi_result(catch_unwind(AssertUnwindSafe(|| {
            if handle.is_null() || input.is_null() { return Err("null frame/handle".into()); }
            let needed = pixels::required_bytes(w, h, pitch, bpp).ok_or("invalid frame geometry")?;
            if len < needed { return Err("truncated frame".into()); }
            // SAFETY: C++ holds the DirectDraw lock for this entire synchronous call.
            let input = unsafe { std::slice::from_raw_parts(input, needed) };
            let presenter = unsafe { &mut *handle.cast::<Presenter>() };
            presenter.upload(input, w, h, pitch, PackedFormat { bits: bpp, red, green, blue })
        })))
    }

    // A replacement upload remains compatible with existing clients. The
    // additive queue ABI stages independent commands until the next present.
    // On any rejected command discard the complete staged tail; C++ replays it.
    unsafe fn stage_sprite(
        handle:*mut c_void, input:*const u8, len:usize, w:u32, h:u32, pitch:usize,
        x:i32, y:i32, left:i32, top:i32, right:i32, bottom:i32,
        keyed:u32, low:u32, high:u32, kind:u32, replace:bool,
    ) -> i32 {
        if handle.is_null() { return 0; }
        let presenter = unsafe { &mut *handle.cast::<Presenter>() };
        let result=catch_unwind(AssertUnwindSafe(|| {
            if replace { if let Some(layer)=presenter.sprites.as_mut() { layer.reset(); } }
            if input.is_null() || keyed>1 || kind>1 { return Err("invalid sprite/key/kind".into()); }
            let needed=sprite_layer::required_bytes(w,h,pitch).ok_or("invalid sprite geometry")?;
            if len<needed { return Err("truncated sprite".into()); }
            let input=unsafe { std::slice::from_raw_parts(input,needed) };
            presenter.upload_sprite(input,w,h,pitch,if keyed==0 {None} else {Some((low,high))},
                                    [x,y],[left,top,right,bottom],kind==1)
        }));
        if !matches!(&result,Ok(Ok(()))) {
            if let Some(layer)=presenter.sprites.as_mut() { layer.reset(); }
        }
        ffi_result(result)
    }

    #[no_mangle]
    pub unsafe extern "C" fn t5c_wgpu_upload_sprite(
        handle:*mut c_void,input:*const u8,len:usize,w:u32,h:u32,pitch:usize,
        x:i32,y:i32,left:i32,top:i32,right:i32,bottom:i32,keyed:u32,low:u32,high:u32,
    ) -> i32 {
        unsafe { stage_sprite(handle,input,len,w,h,pitch,x,y,left,top,right,bottom,keyed,low,high,0,true) }
    }

    #[no_mangle]
    pub unsafe extern "C" fn t5c_wgpu_queue_sprite(
        handle:*mut c_void,input:*const u8,len:usize,w:u32,h:u32,pitch:usize,
        x:i32,y:i32,left:i32,top:i32,right:i32,bottom:i32,keyed:u32,low:u32,high:u32,kind:u32,
    ) -> i32 {
        unsafe { stage_sprite(handle,input,len,w,h,pitch,x,y,left,top,right,bottom,keyed,low,high,kind,false) }
    }

    // Straight RGBA8 rows, not quantized or premultiplied. On rejection clear
    // all staged commands so the C++ owner can replay the legacy tail safely.
    #[no_mangle]
    pub unsafe extern "C" fn t5c_wgpu_queue_rgba_sprite(
        handle:*mut c_void,input:*const u8,len:usize,w:u32,h:u32,pitch:usize,
        x:i32,y:i32,left:i32,top:i32,right:i32,bottom:i32,kind:u32,
    ) -> i32 {
        if handle.is_null() { return 0; }
        let presenter=unsafe { &mut *handle.cast::<Presenter>() };
        let result=catch_unwind(AssertUnwindSafe(|| {
            if input.is_null() || kind>1 { return Err("invalid native RGBA sprite/kind".into()); }
            let needed=sprite_layer::rgba_required_bytes(w,h,pitch).ok_or("invalid RGBA sprite geometry")?;
            if len<needed { return Err("truncated RGBA sprite".into()); }
            let input=unsafe { std::slice::from_raw_parts(input,needed) };
            presenter.upload_rgba_sprite(input,w,h,pitch,[x,y],[left,top,right,bottom],kind==1)
        }));
        if !matches!(&result,Ok(Ok(()))) {
            if let Some(layer)=presenter.sprites.as_mut() { layer.reset(); }
        }
        ffi_result(result)
    }

    // Optional debug-only ABI. It never resets the ordinary sprite batch.
    #[no_mangle]
    pub unsafe extern "C" fn t5c_wgpu_debug_bitmap(
        handle:*mut c_void,input:*const u8,len:usize,w:u32,h:u32,
    )->i32 {
        if handle.is_null() {return 0;}
        let presenter=unsafe {&mut *handle.cast::<Presenter>()};
        presenter.debug_frame=[0,0];
        ffi_result(catch_unwind(AssertUnwindSafe(|| {
            if input.is_null() || w>512 || h>512 {return Err("invalid debug bitmap".into());}
            let needed=sprite_layer::rgba_required_bytes(w,h,w as usize*4).ok_or("invalid debug bitmap geometry")?;
            if len!=needed {return Err("invalid debug bitmap length".into());}
            let pixels=unsafe {std::slice::from_raw_parts(input,needed)};
            presenter.debug_bitmap(pixels,w,h)
        })))
    }

    // Only successful output.present() calls count. Timeouts/lost frames do not.
    #[no_mangle]
    pub unsafe extern "C" fn t5c_wgpu_presented_count(handle:*mut c_void)->u64 {
        if handle.is_null() {return 0;}
        unsafe {(&*handle.cast::<Presenter>()).presented_count}
    }

    // Independent offscreen world region. The caller owns all three tightly
    // packed RGB565 snapshots; this ABI never mutates the presentation frame.
    #[no_mangle]
    pub unsafe extern "C" fn t5c_wgpu_world_probe(
        handle:*mut c_void,before:*const u8,sprite:*const u8,after:*const u8,len:usize,
        w:u32,h:u32,keyed:u32,lo:u32,hi:u32,out:*mut super::world_probe::ProbeResult,
    ) -> i32 {
        ffi_result(catch_unwind(AssertUnwindSafe(|| {
            if handle.is_null() || before.is_null() || sprite.is_null() || after.is_null() ||
                out.is_null() || (out as usize)%std::mem::align_of::<super::world_probe::ProbeResult>()!=0 ||
                keyed>1 || super::world_probe::required_bytes(w,h)!=Some(len) {
                return Err("invalid world probe ABI arguments".into());
            }
            let p=unsafe {&mut *handle.cast::<Presenter>()};
            if p.failed.load(Ordering::Acquire) || p.native_pipeline.is_none() {
                return Err("world probe requires working native RGB565 device".into());
            }
            if p.world_probe.is_none() {
                p.world_probe=Some(super::world_probe::WorldProbe::new(&p.device)?);
            }
            let result=p.world_probe.as_mut().ok_or("missing world probe")?.compare(
                &p.device,&p.queue,unsafe {std::slice::from_raw_parts(before,len)},
                unsafe {std::slice::from_raw_parts(sprite,len)},unsafe {std::slice::from_raw_parts(after,len)},
                w,h,if keyed==1 {Some((lo,hi))} else {None})?;
            unsafe {out.write(result)};
            Ok(())
        })))
    }

    // Additive world batch ABI. No mutation of live presentation state.
    #[no_mangle]
    pub unsafe extern "C" fn t5c_wgpu_world_batch_probe(
        handle:*mut c_void,before:*const u8,after:*const u8,frame_len:usize,
        pixels:*const u8,pixel_len:usize,draws:*const super::world_probe::ProbeDraw,count:u32,
        w:u32,h:u32,out:*mut super::world_probe::ProbeResult,
    ) -> i32 {
        ffi_result(catch_unwind(AssertUnwindSafe(|| {
            use super::world_probe::{self, ProbeResult, ProbeDraw};
            if handle.is_null() || before.is_null() || after.is_null() || pixels.is_null() ||
                draws.is_null() || (draws as usize)%std::mem::align_of::<ProbeDraw>()!=0 ||
                out.is_null() || (out as usize)%std::mem::align_of::<ProbeResult>()!=0 ||
                count==0 || count as usize>world_probe::MAX_DRAWS ||
                pixel_len==0 || pixel_len>world_probe::MAX_SPRITE_BYTES ||
                world_probe::frame_bytes(w,h)!=Some(frame_len) {
                return Err("invalid world batch probe ABI arguments".into());
            }
            let p=unsafe {&mut *handle.cast::<Presenter>()};
            if p.failed.load(Ordering::Acquire) || p.native_pipeline.is_none() {
                return Err("world batch probe requires working native RGB565 device".into());
            }
            if p.world_probe.is_none() {
                p.world_probe=Some(world_probe::WorldProbe::new(&p.device)?);
            }
            let result=p.world_probe.as_mut().ok_or("missing world batch probe")?.compare_batch(
                &p.device,&p.queue,unsafe {std::slice::from_raw_parts(before,frame_len)},
                unsafe {std::slice::from_raw_parts(after,frame_len)},
                unsafe {std::slice::from_raw_parts(pixels,pixel_len)},
                unsafe {std::slice::from_raw_parts(draws,count as usize)},w,h)?;
            unsafe {out.write(result)};
            Ok(())
        })))
    }

    // Additive mixed world ABI. No mutation of live presentation state.
    #[no_mangle]
    pub unsafe extern "C" fn t5c_wgpu_world_mixed_probe(
        handle:*mut c_void,before:*const u8,after:*const u8,frame_len:usize,
        pixels:*const u8,pixel_len:usize,draws:*const super::world_probe::MixedProbeDraw,count:u32,
        w:u32,h:u32,out:*mut super::world_probe::ProbeResult,
    ) -> i32 {
        ffi_result(catch_unwind(AssertUnwindSafe(|| {
            use super::world_probe::{self, ProbeResult, MixedProbeDraw};
            if handle.is_null() || before.is_null() || after.is_null() || pixels.is_null() ||
                draws.is_null() || (draws as usize)%std::mem::align_of::<MixedProbeDraw>()!=0 ||
                out.is_null() || (out as usize)%std::mem::align_of::<ProbeResult>()!=0 ||
                count==0 || count as usize>world_probe::MAX_DRAWS ||
                pixel_len==0 || pixel_len>world_probe::MAX_MIXED_BYTES ||
                world_probe::frame_bytes(w,h)!=Some(frame_len) {
                return Err("invalid mixed world probe ABI arguments".into());
            }
            let p=unsafe {&mut *handle.cast::<Presenter>()};
            if p.failed.load(Ordering::Acquire) || p.native_pipeline.is_none() {
                return Err("mixed world probe requires working native RGB565 device".into());
            }
            if p.world_probe.is_none() {
                p.world_probe=Some(world_probe::WorldProbe::new(&p.device)?);
            }
            let result=p.world_probe.as_mut().ok_or("missing mixed world probe")?.compare_mixed(
                &p.device,&p.queue,unsafe {std::slice::from_raw_parts(before,frame_len)},
                unsafe {std::slice::from_raw_parts(after,frame_len)},
                unsafe {std::slice::from_raw_parts(pixels,pixel_len)},
                unsafe {std::slice::from_raw_parts(draws,count as usize)},w,h)?;
            unsafe {out.write(result)};
            Ok(())
        })))
    }

    // Additive production-test ABI. Caller owns three disjoint buffers;
    // output is copied only after the GPU patch passes exact verification.
    #[no_mangle]
    pub unsafe extern "C" fn t5c_wgpu_world_nck_patch(
        handle:*mut c_void,before:*const u8,frame_len:usize,mask:*const u8,mask_len:usize,
        output:*mut u8,output_len:usize,w:u32,h:u32,
    )->i32 {
        ffi_result(catch_unwind(AssertUnwindSafe(|| {
            use super::world_probe;
            if handle.is_null() || before.is_null() || mask.is_null() || output.is_null() ||
                world_probe::required_bytes(w,h)!=Some(frame_len) ||
                frame_len.checked_mul(2)!=Some(mask_len) || output_len!=frame_len {
                return Err("invalid live NCK patch ABI arguments".into());
            }
            let p=unsafe {&mut *handle.cast::<Presenter>()};
            if p.failed.load(Ordering::Acquire) || p.native_pipeline.is_none() {
                return Err("live NCK patch requires working native RGB565 device".into());
            }
            if p.world_probe.is_none() {p.world_probe=Some(world_probe::WorldProbe::new(&p.device)?);}
            let patch=p.world_probe.as_mut().ok_or("missing live NCK GPU pipeline")?.compose_nck_patch(
                &p.device,&p.queue,unsafe {std::slice::from_raw_parts(before,frame_len)},
                unsafe {std::slice::from_raw_parts(mask,mask_len)},w,h)?;
            if patch.len()!=output_len {return Err("unexpected live NCK output length".into());}
            unsafe {std::ptr::copy_nonoverlapping(patch.as_ptr(),output,output_len)};
            Ok(())
        })))
    }

    // Separate ABI symbol: old clients treat every nonzero return as a
    // completed patch, so never expose pending=2 through the old symbol.
    // 0=hard failure; 1=verified GPU output; 2=pending (output unchanged).
    #[no_mangle]
    pub unsafe extern "C" fn t5c_wgpu_world_nck_patch_async(
        handle:*mut c_void,before:*const u8,frame_len:usize,mask:*const u8,mask_len:usize,
        output:*mut u8,output_len:usize,w:u32,h:u32,
    )->i32 {
        match catch_unwind(AssertUnwindSafe(|| {
            use super::world_probe;
            if handle.is_null() || before.is_null() || mask.is_null() || output.is_null() ||
                world_probe::required_bytes(w,h)!=Some(frame_len) ||
                frame_len.checked_mul(2)!=Some(mask_len) || output_len!=frame_len {
                return Err("invalid async NCK patch ABI arguments".into());
            }
            let p=unsafe {&mut *handle.cast::<Presenter>()};
            if p.failed.load(Ordering::Acquire) || p.native_pipeline.is_none() {
                return Err("async NCK patch requires working native RGB565 device".into());
            }
            if p.world_probe.is_none() {p.world_probe=Some(world_probe::WorldProbe::new(&p.device)?);}
            p.world_probe.as_mut().ok_or("missing async NCK GPU pipeline")?.try_nck_patch(
                &p.device,&p.queue,unsafe {std::slice::from_raw_parts(before,frame_len)},
                unsafe {std::slice::from_raw_parts(mask,mask_len)},w,h,
                unsafe {std::slice::from_raw_parts_mut(output,output_len)})
        })) {
            Ok(Ok(status))=>status,
            Ok(Err(e))=>{log(&e);0},
            Err(_)=>{log("panic contained at async NCK ABI boundary");0}
        }
    }

    // Validate the frame's parallel draw IDs without changing the existing
    // resident mixed ABI or the original motion export.
    fn stage_motion(p:&mut Presenter,sequence:u32,world:u32,camera_x:i32,camera_y:i32,time_ms:u64,
        samples:Vec<super::world_motion::ActorSample>,keys:Vec<super::world_motion::ActorKey>)->Result<(),String> {
        use super::world_motion::Snapshot;
        p.motion_pending=None;
        if !p.resident_ready {return Err("motion requires staged resident world".into());}
        if !keys.is_empty() && p.resident.as_ref().map(|r|r.draw_count())!=Some(keys.len()) {
            return Err("motion draw keys must match the staged draw count".into());
        }
        let frame=p.frame.as_ref().ok_or("motion frame missing")?;
        let snapshot=Snapshot {sequence,world,camera:[camera_x,camera_y],time_ms,dims:[frame.width,frame.height],actors:samples};
        if !snapshot.valid() {return Err("invalid motion snapshot".into());}
        p.motion_pending=Some((snapshot,keys));
        Ok(())
    }
    // Metadata belongs to the exact staged frame, never to a gameplay update.
    #[no_mangle]
    pub unsafe extern "C" fn t5c_wgpu_world_motion(handle:*mut c_void,sequence:u32,world:u32,
        camera_x:i32,camera_y:i32,time_ms:u64,actors:*const super::world_motion::ActorSample,count:u32)->i32 {
        ffi_result(catch_unwind(AssertUnwindSafe(|| {
            use super::world_motion::{ActorSample,MAX_ACTORS};
            if handle.is_null() || count as usize>MAX_ACTORS ||
                (count!=0 && (actors.is_null() || actors as usize%std::mem::align_of::<ActorSample>()!=0)) {
                return Err("invalid world motion ABI arguments".into());
            }
            let p=unsafe {&mut *handle.cast::<Presenter>()};
            let samples=if count==0 {Vec::new()} else {unsafe {std::slice::from_raw_parts(actors,count as usize)}.to_vec()};
            stage_motion(p,sequence,world,camera_x,camera_y,time_ms,samples,Vec::new())
        })))
    }

    #[no_mangle]
    pub unsafe extern "C" fn t5c_wgpu_world_motion_tagged(handle:*mut c_void,sequence:u32,world:u32,
        camera_x:i32,camera_y:i32,time_ms:u64,actors:*const super::world_motion::ActorSample,count:u32,
        keys:*const super::world_motion::ActorKey,key_count:u32)->i32 {
        ffi_result(catch_unwind(AssertUnwindSafe(|| {
            use super::world_motion::{ActorKey,ActorSample,MAX_ACTORS};
            if handle.is_null() || count as usize>MAX_ACTORS || key_count==0 ||
                key_count as usize>super::world_resident::MAX_SPRITES ||
                (count!=0 && (actors.is_null() || actors as usize%std::mem::align_of::<ActorSample>()!=0)) ||
                keys.is_null() || keys as usize%std::mem::align_of::<ActorKey>()!=0 {
                return Err("invalid tagged world motion ABI arguments".into());
            }
            let p=unsafe {&mut *handle.cast::<Presenter>()};
            let samples=if count==0 {Vec::new()} else {unsafe {std::slice::from_raw_parts(actors,count as usize)}.to_vec()};
            let keys=unsafe {std::slice::from_raw_parts(keys,key_count as usize)}.to_vec();
            stage_motion(p,sequence,world,camera_x,camera_y,time_ms,samples,keys)
        })))
    }
    #[no_mangle]
    pub unsafe extern "C" fn t5c_wgpu_resident_world(
        handle:*mut c_void,source:*const u8,source_len:usize,light:*const u8,light_len:usize,
        reference:*const u8,reference_len:usize,w:u32,h:u32,mode:u32,mask:u32,step:u32,
    )->i32 {
        ffi_result(catch_unwind(AssertUnwindSafe(|| {
            let desc=super::world_resident::LightDesc {width:w,height:h,mode,mask,step};
            if handle.is_null() || source.is_null() || light.is_null() || reference.is_null() ||
                desc.lengths()!=Some((source_len,light_len)) || reference_len!=source_len {
                return Err("invalid resident world ABI arguments".into());
            }
            let p=unsafe {&mut *handle.cast::<Presenter>()};
            p.stage_resident(desc,unsafe {std::slice::from_raw_parts(source,source_len)},
                unsafe {std::slice::from_raw_parts(light,light_len)},
                unsafe {std::slice::from_raw_parts(reference,reference_len)},None)
        })))
    }

    // Original NCK-only ABI remains binary-compatible with the 20-byte draw record.
    #[no_mangle]
    pub unsafe extern "C" fn t5c_wgpu_resident_world_sprites(
        handle:*mut c_void,source:*const u8,source_len:usize,light:*const u8,light_len:usize,
        reference:*const u8,reference_len:usize,w:u32,h:u32,mode:u32,mask:u32,step:u32,
        owners:*const u8,owner_len:usize,draws:*const super::world_resident::LegacySpriteDraw,count:u32,
        pixels:*const u8,pixel_len:usize,owned:u32,
    )->i32 {
        ffi_result(catch_unwind(AssertUnwindSafe(|| {
            use super::world_resident::{self,SpriteInput,SpriteDraw,LegacySpriteDraw};
            let desc=world_resident::LightDesc {width:w,height:h,mode,mask,step};
            if handle.is_null() || source.is_null() || light.is_null() || reference.is_null() ||
                owners.is_null() || draws.is_null() || pixels.is_null() ||
                draws as usize%std::mem::align_of::<LegacySpriteDraw>()!=0 ||
                desc.lengths()!=Some((source_len,light_len)) || reference_len!=source_len ||
                owner_len!=source_len/2 || count==0 || count as usize>world_resident::MAX_LEGACY_SPRITES ||
                pixel_len==0 || pixel_len>world_resident::MAX_LEGACY_BYTES || pixel_len%4!=0 ||
                owned==0 || owned as usize>owner_len {
                return Err("invalid resident world sprite ABI arguments".into());
            }
            let p=unsafe {&mut *handle.cast::<Presenter>()};
            let converted:Vec<SpriteDraw>=unsafe {std::slice::from_raw_parts(draws,count as usize)}.iter().copied().map(SpriteDraw::from).collect();
            let wide:Vec<u16>=unsafe {std::slice::from_raw_parts(owners,owner_len)}.iter().map(|&v|if v==255 {65535} else {
                u16::from(v&63)|(if v&64!=0 {16384}else{0})|(if v&128!=0 {32768}else{0})
            }).collect();
            let sprites=SpriteInput {owners:&wide,
                draws:&converted,
                pixels:unsafe {std::slice::from_raw_parts(pixels,pixel_len)},owned};
            p.stage_resident(desc,unsafe {std::slice::from_raw_parts(source,source_len)},
                unsafe {std::slice::from_raw_parts(light,light_len)},
                unsafe {std::slice::from_raw_parts(reference,reference_len)},Some(&sprites))
        })))
    }

    // Additive 36-byte mixed format ABI. Never reinterpret legacy draw records.
    #[no_mangle]
    pub unsafe extern "C" fn t5c_wgpu_world_common_shadows(handle:*mut c_void,pixels:*const u8,len:usize)->i32 {
        if handle.is_null() || pixels.is_null() || len==0 || len>2048*2048*4 {return 0;}
        let result=catch_unwind(AssertUnwindSafe(|| {
            let p=unsafe {&mut *handle.cast::<Presenter>()};
            if !p.resident_ready {return false;}
            p.resident.as_mut().map_or(false,|r|r.stage_common_shadows(&p.queue,unsafe {std::slice::from_raw_parts(pixels,len)}).is_ok())
        }));
        i32::from(result.unwrap_or(false))
    }
    #[no_mangle]
    pub extern "C" fn t5c_wgpu_world_crop(handle:*mut c_void,x:u32,y:u32,w:u32,h:u32)->i32 {
        if handle.is_null() {return 0;}
        let result=catch_unwind(AssertUnwindSafe(|| {
            let p=unsafe {&mut *handle.cast::<Presenter>()};
            if !p.resident_ready {return false;}
            p.resident.as_ref().map_or(false,|r|r.set_crop(&p.queue,[x,y,w,h]).is_ok())
        }));
        i32::from(result.unwrap_or(false))
    }
    #[no_mangle]
    pub extern "C" fn t5c_wgpu_world_hd_sprite(handle:*mut c_void,index:u32,pixels:*const u8,len:usize,
        w:u32,h:u32,scale:u32,crop_x:u32,crop_y:u32,mirror:u32)->i32 {
        // Missing/bad artwork is normal, does not invalidate the presenter.
        if handle.is_null() || pixels.is_null() || w==0 || h==0 || w>2048 || h>2048 ||
            len!=w as usize*h as usize*4 {return 0;}
        let result=catch_unwind(AssertUnwindSafe(|| {
            let p=unsafe {&mut *handle.cast::<Presenter>()};
            if !p.resident_ready {return false;}
            p.resident.as_mut().map_or(false,|r|r.stage_hd(&p.queue,index as usize,
                unsafe {std::slice::from_raw_parts(pixels,len)},w,h,scale,crop_x,crop_y,mirror).is_ok())
        }));
        i32::from(result.unwrap_or(false))
    }

    // V2 receives an immutable decoder generation from the native RAII
    // lease. The old entry point stays available for old immutable clients.
    #[no_mangle]
    pub extern "C" fn t5c_wgpu_world_hd_sprite_v2(handle:*mut c_void,index:u32,pixels:*const u8,len:usize,
        w:u32,h:u32,scale:u32,crop_x:u32,crop_y:u32,mirror:u32,id:u32)->i32 {
        if handle.is_null() || pixels.is_null() || id==0 || w==0 || h==0 || w>2048 || h>2048 ||
            len!=w as usize*h as usize*4 {return 0;}
        let result=catch_unwind(AssertUnwindSafe(|| {
            let p=unsafe {&mut *handle.cast::<Presenter>()};
            if !p.resident_ready {return false;}
            p.resident.as_mut().map_or(false,|r|r.stage_hd_id(&p.queue,index as usize,
                unsafe {std::slice::from_raw_parts(pixels,len)},w,h,scale,crop_x,crop_y,mirror,id).is_ok())
        }));
        i32::from(result.unwrap_or(false))
    }

    // V11-only actor composition stage, using the existing immutable texture cache.
    #[no_mangle]
    pub extern "C" fn t5c_wgpu_world_hd_actor_v1(handle:*mut c_void,index:u32,pixels:*const u8,len:usize,
        w:u32,h:u32,scale:u32,crop_x:u32,crop_y:u32,mirror:u32,id:u32,group:u32)->i32 {
        if handle.is_null() || pixels.is_null() || id==0 || w==0 || h==0 || w>2048 || h>2048 ||
            len!=w as usize*h as usize*4 {return 0;}
        let result=catch_unwind(AssertUnwindSafe(|| {
            let p=unsafe {&mut *handle.cast::<Presenter>()};
            if !p.resident_ready {return false;}
            p.resident.as_mut().map_or(false,|r|r.stage_hd_actor(&p.queue,index as usize,
                unsafe {std::slice::from_raw_parts(pixels,len)},w,h,scale,crop_x,crop_y,mirror,id,group).is_ok())
        }));
        i32::from(result.unwrap_or(false))
    }

    #[no_mangle]
    pub unsafe extern "C" fn t5c_wgpu_resident_world_mixed(
        handle:*mut c_void,source:*const u8,source_len:usize,light:*const u8,light_len:usize,
        reference:*const u8,reference_len:usize,w:u32,h:u32,mode:u32,mask:u32,step:u32,
        owners:*const u8,owner_len:usize,draws:*const super::world_resident::SpriteDraw,count:u32,
        pixels:*const u8,pixel_len:usize,owned:u32,
    )->i32 {
        ffi_result(catch_unwind(AssertUnwindSafe(|| {
            use super::world_resident::{self,SpriteInput,SpriteDraw};
            let desc=world_resident::LightDesc {width:w,height:h,mode,mask,step};
            if handle.is_null() || source.is_null() || light.is_null() || reference.is_null() ||
                owners.is_null() || draws.is_null() || pixels.is_null() ||
                draws as usize%std::mem::align_of::<SpriteDraw>()!=0 ||
                desc.lengths()!=Some((source_len,light_len)) || reference_len!=source_len ||
                owner_len!=source_len/2 || count==0 || count>63 ||
                pixel_len==0 || pixel_len>world_resident::MAX_SPRITE_BYTES || pixel_len%4!=0 ||
                owned==0 || owned as usize>owner_len {
                return Err("invalid resident world mixed ABI arguments".into());
            }
            let p=unsafe {&mut *handle.cast::<Presenter>()};
            let wide:Vec<u16>=unsafe {std::slice::from_raw_parts(owners,owner_len)}.iter().map(|&v|if v==255 {65535} else {
                u16::from(v&63)|(if v&64!=0 {16384}else{0})|(if v&128!=0 {32768}else{0})
            }).collect();
            let sprites=SpriteInput {owners:&wide,
                draws:unsafe {std::slice::from_raw_parts(draws,count as usize)},
                pixels:unsafe {std::slice::from_raw_parts(pixels,pixel_len)},owned};
            p.stage_resident(desc,unsafe {std::slice::from_raw_parts(source,source_len)},
                unsafe {std::slice::from_raw_parts(light,light_len)},
                unsafe {std::slice::from_raw_parts(reference,reference_len)},Some(&sprites))
        })))
    }
    #[no_mangle]
    pub unsafe extern "C" fn t5c_wgpu_resident_world_mixed_v2(
        handle:*mut c_void,source:*const u8,source_len:usize,light:*const u8,light_len:usize,
        reference:*const u8,reference_len:usize,w:u32,h:u32,mode:u32,mask:u32,step:u32,
        owners:*const u16,owner_len:usize,draws:*const super::world_resident::SpriteDraw,count:u32,
        pixels:*const u8,pixel_len:usize,owned:u32,
    )->i32 {
        ffi_result(catch_unwind(AssertUnwindSafe(|| {
            use super::world_resident::{self,SpriteInput,SpriteDraw};
            let desc=world_resident::LightDesc {width:w,height:h,mode,mask,step};
            if handle.is_null() || source.is_null() || light.is_null() || reference.is_null() ||
                owners.is_null() || owners as usize%std::mem::align_of::<u16>()!=0 || draws.is_null() || pixels.is_null() ||
                draws as usize%std::mem::align_of::<SpriteDraw>()!=0 ||
                desc.lengths()!=Some((source_len,light_len)) || reference_len!=source_len ||
                owner_len!=source_len/2 || count==0 || count as usize>world_resident::MAX_SPRITES ||
                pixel_len==0 || pixel_len>world_resident::MAX_SPRITE_BYTES || pixel_len%4!=0 ||
                owned==0 || owned as usize>owner_len {
                return Err("invalid resident world mixed ABI arguments".into());
            }
            let p=unsafe {&mut *handle.cast::<Presenter>()};
            let sprites=SpriteInput {owners:unsafe {std::slice::from_raw_parts(owners,owner_len)},
                draws:unsafe {std::slice::from_raw_parts(draws,count as usize)},
                pixels:unsafe {std::slice::from_raw_parts(pixels,pixel_len)},owned};
            p.stage_resident(desc,unsafe {std::slice::from_raw_parts(source,source_len)},
                unsafe {std::slice::from_raw_parts(light,light_len)},
                unsafe {std::slice::from_raw_parts(reference,reference_len)},Some(&sprites))
        })))
    }

    #[no_mangle]
    pub unsafe extern "C" fn t5c_wgpu_present(handle: *mut c_void, w: u32, h: u32) -> i32 {
        ffi_result(catch_unwind(AssertUnwindSafe(|| {
            if handle.is_null() { return Err("null presenter".into()); }
            unsafe { &mut *handle.cast::<Presenter>() }.present(w,h,None).map(|_|())
        })))
    }

    // 0: presentation error; 1: normal present/no capture; 2: final BMP saved.
    #[no_mangle]
    pub unsafe extern "C" fn t5c_wgpu_present_capture(handle:*mut c_void,w:u32,h:u32,
        directory:*const u16,len:usize)->i32 {
        if handle.is_null() || directory.is_null() || len==0 || len>32767 {return 0;}
        match catch_unwind(AssertUnwindSafe(|| {
            let path=PathBuf::from(std::ffi::OsString::from_wide(unsafe {std::slice::from_raw_parts(directory,len)}));
            unsafe {&mut *handle.cast::<Presenter>()}.present(w,h,Some(&path))
        })) {
            Ok(Ok(true))=>2,Ok(Ok(false))=>1,
            Ok(Err(e))=>{log(&e);0},Err(_)=>{log("capture presentation panic contained");0}
        }
    }

    #[no_mangle]
    pub unsafe extern "C" fn t5c_wgpu_refresh_world(handle:*mut c_void,w:u32,h:u32,dx:i32,dy:i32)->i32 {
        if handle.is_null() {return 0;}
        match catch_unwind(AssertUnwindSafe(|| {
            unsafe {&mut *handle.cast::<Presenter>()}.refresh_world(w,h,Some([dx,dy]))
        })) {
            Ok(true)=>1,Ok(false)=>0,
            Err(_)=>{log("cached world refresh panic; resume full frames");0}
        }
    }

    // A zoomed frame, hidden/nondeferred cursor or static overlay can
    // still be presented at the independent cadence without moving a
    // sprite that has not been proven to be the cursor.
    #[no_mangle]
    pub unsafe extern "C" fn t5c_wgpu_refresh_world_static(handle:*mut c_void,w:u32,h:u32)->i32 {
        if handle.is_null() {return 0;}
        match catch_unwind(AssertUnwindSafe(|| {
            unsafe {&mut *handle.cast::<Presenter>()}.refresh_world(w,h,None)
        })) {Ok(true)=>1,Ok(false)=>0,Err(_)=>{log("static cached world refresh panic");0}}
    }

    #[no_mangle]
    pub unsafe extern "C" fn t5c_wgpu_destroy(handle: *mut c_void) {
        if !handle.is_null() {
            let _ = catch_unwind(AssertUnwindSafe(|| {
                // All frame calls are serialized by the C++ bridge.
                drop(unsafe { Box::from_raw(handle.cast::<Presenter>()) });
            }));
        }
    }

    #[cfg(test)]
    mod ffi_tests {
        use super::*;
        #[test]
        fn rejects_null_handles() {
            unsafe {
                assert_eq!(t5c_wgpu_upload(ptr::null_mut(), ptr::null(), 0, 1, 1, 2, 16, 0xf800, 0x07e0, 31), 0);
                assert_eq!(t5c_wgpu_present(ptr::null_mut(), 1, 1), 0);
                assert_eq!(t5c_wgpu_refresh_world_static(ptr::null_mut(),1,1),0);
                assert_eq!(t5c_wgpu_presented_count(ptr::null_mut()),0);
                assert_eq!(t5c_wgpu_refresh_world(ptr::null_mut(),640,480,0,0),0);
                assert_eq!(t5c_wgpu_debug_bitmap(ptr::null_mut(),ptr::null(),0,1,1),0);
                assert_eq!(t5c_wgpu_upload_sprite(ptr::null_mut(),ptr::null(),0,1,1,2,0,0,0,0,1,1,0,0,0),0);
                assert_eq!(t5c_wgpu_queue_sprite(ptr::null_mut(),ptr::null(),0,1,1,2,0,0,0,0,1,1,0,0,0,1),0);
                assert_eq!(t5c_wgpu_queue_rgba_sprite(ptr::null_mut(),ptr::null(),0,1,1,4,0,0,0,0,1,1,0),0);
                assert_eq!(t5c_wgpu_world_probe(ptr::null_mut(),ptr::null(),ptr::null(),ptr::null(),0,1,1,0,0,0,ptr::null_mut()),0);
                assert_eq!(t5c_wgpu_world_batch_probe(ptr::null_mut(),ptr::null(),ptr::null(),0,ptr::null(),0,ptr::null(),0,1,1,ptr::null_mut()),0);
                assert_eq!(t5c_wgpu_world_nck_patch(ptr::null_mut(),ptr::null(),0,ptr::null(),0,ptr::null_mut(),0,1,1),0);
                assert_eq!(t5c_wgpu_world_nck_patch_async(ptr::null_mut(),ptr::null(),0,ptr::null(),0,ptr::null_mut(),0,1,1),0);
                assert_eq!(t5c_wgpu_world_motion(ptr::null_mut(),0,0,0,0,0,ptr::null(),0),0);
                assert_eq!(t5c_wgpu_world_motion_tagged(ptr::null_mut(),0,0,0,0,0,ptr::null(),0,ptr::null(),0),0);
                assert_eq!(std::mem::size_of::<super::super::world_motion::ActorKey>(),8);
                assert_eq!(t5c_wgpu_resident_world(ptr::null_mut(),ptr::null(),0,ptr::null(),0,ptr::null(),0,2,2,0,0,0),0);
                assert_eq!(t5c_wgpu_resident_world_sprites(ptr::null_mut(),ptr::null(),0,ptr::null(),0,ptr::null(),0,2,2,0,0,0,
                    ptr::null(),0,ptr::null(),0,ptr::null(),0,0),0);
                assert_eq!(t5c_wgpu_resident_world_mixed(ptr::null_mut(),ptr::null(),0,ptr::null(),0,ptr::null(),0,2,2,0,0,0,
                    ptr::null(),0,ptr::null(),0,ptr::null(),0,0),0);
                assert_eq!(std::mem::size_of::<super::super::world_resident::LegacySpriteDraw>(),20);
                assert_eq!(std::mem::size_of::<super::super::world_resident::SpriteDraw>(),36);
                assert_eq!(std::mem::size_of::<super::super::world_probe::ProbeResult>(),12);
                t5c_wgpu_destroy(ptr::null_mut());
            }
            assert!(t5c_wgpu_create(ptr::null_mut(), ptr::null_mut(), 640, 480).is_null());
        }
    }
}

#[cfg(test)]
mod shader_tests {
    #[test]
    fn presentation_shader_is_valid_wgsl() {
        for shader in [include_str!("frame.wgsl"),include_str!("sprite.wgsl"),include_str!("packed_frame.wgsl"),include_str!("packed_sprite.wgsl"),include_str!("world_light.wgsl"),concat!(include_str!("world_composite.wgsl"),include_str!("world_hd.wgsl")),concat!(include_str!("world_motion.wgsl"),include_str!("world_hd.wgsl"))] {
            let module = naga::front::wgsl::parse_str(shader).expect("parse WGSL");
            naga::valid::Validator::new(naga::valid::ValidationFlags::all(), naga::valid::Capabilities::all())
                .validate(&module).expect("validate WGSL");
        }
    }
}
